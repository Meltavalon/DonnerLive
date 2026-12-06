// SPDX-License-Identifier: AGPL-3.0-only
#include "mixer.hpp"

namespace dl {
namespace {
uint64_t encodeFormat(MixerFormat format) {
    return (uint64_t)format.sampleRate << 32 | (uint32_t)format.frames;
}

float linearGain(const FaderSettings &fader) {
    return fader.muted ? 0.f : std::pow(10.f, fader.decibels / 20.f);
}

void fillGains(std::array<float, v2::Ports> &gains, const std::array<MixerPair, MixerPairs> &pairs) {
    for (int pairIndex = 0; pairIndex < MixerPairs; ++pairIndex) {
        const auto &pair = pairs[pairIndex];
        gains[pairIndex * 2] = linearGain(pair.stereo ? pair.linked : pair.left);
        gains[pairIndex * 2 + 1] = linearGain(pair.stereo ? pair.linked : pair.right);
    }
}

bool sameChain(const MixerGraph::Chain &before, const MixerGraph::Chain &after) {
    return std::equal(
        before.begin(),
        before.end(),
        after.begin(),
        after.end(),
        [](const ActiveEffect &a, const ActiveEffect &b) { return a.processor.get() == b.processor.get(); });
}

bool markChanges(const MixerGraph::Pairs &before,
                 const MixerGraph::Pairs &after,
                 std::array<unsigned char, MixerPairs> &changes) {
    bool wetBefore = false;
    for (int i = 0; i < MixerPairs; ++i) {
        const auto &a = before[i];
        const auto &b = after[i];
        const bool leftChanged = !sameChain(a.left, b.left);
        const bool rightChanged = !sameChain(a.right, b.right);
        if (a.stereo || b.stereo) {
            const bool groupingChanged = a.stereo != b.stereo && (!a.empty() || !b.empty());
            changes[i] = leftChanged || rightChanged || groupingChanged ? 3 : 0;
        } else {
            changes[i] = (leftChanged ? 1 : 0) | (rightChanged ? 2 : 0);
        }
        wetBefore |= ((changes[i] & 1) && !a.left.empty()) || ((changes[i] & 2) && !a.right.empty());
    }
    return wetBefore;
}

void processChain(const MixerGraph::Chain &chain, EffectBlock block) {
    if (chain.empty()) {
        return;
    }
    for (auto *channel : {block.left, block.right}) {
        if (channel) {
            for (int frame = 0; frame < block.frames; ++frame) {
                if (!std::isfinite(channel[frame])) {
                    channel[frame] = 0;
                }
            }
        }
    }
    for (const auto &slot : chain) {
        slot.processor->process(block, slot.values);
    }
}
} // namespace

Mixer::Snapshot::Snapshot(const MixerSettings &settings, MixerGraph effects) : graph(std::move(effects)) {
    fillGains(sources, settings.sources);
    fillGains(destinations, settings.destinations);
}

bool Mixer::canPublish() {
    if (next_) {
        if (applied_.load(std::memory_order_acquire) != next_.get()) {
            return false;
        }
        // The audio thread has acknowledged that it no longer uses current_.
        current_ = std::move(next_);
    }
    return true;
}

void Mixer::publish(const MixerSettings &settings, MixerGraph graph) {
    const auto preparedFormat = encodeFormat(graph.format);
    next_ = std::make_unique<Snapshot>(settings, std::move(graph));
    pending_.store(next_.get(), std::memory_order_release);
    preparedFormat_.store(preparedFormat, std::memory_order_release);
}

void Mixer::adopt(Snapshot *next) {
    if (!playing_) {
        sourceGain_ = next->sources;
        destinationGain_ = next->destinations;
    }
    pending_.store(nullptr, std::memory_order_relaxed);
    playing_ = next;
    applied_.store(next, std::memory_order_release);
}

void Mixer::settle() {
    // Only the control thread calls this, after the driver has stopped its callbacks.
    if (auto *next = pending_.load(std::memory_order_acquire)) {
        adopt(next);
        sourceGain_ = next->sources;
        destinationGain_ = next->destinations;
    }
    fade_ = Fade::none;
}

void Mixer::setFormat(MixerFormat format) {
    preparedFormat_.store(0, std::memory_order_relaxed);
    format_.store(encodeFormat(format), std::memory_order_release);
}

MixerFormat Mixer::format() const {
    const auto value = format_.load(std::memory_order_acquire);
    return {(int)(value >> 32), (int)(value & 0xffffffff)};
}

bool Mixer::graphReady() const {
    return preparedFormat_.load(std::memory_order_acquire) == format_.load(std::memory_order_acquire);
}

void Mixer::beginBlock() {
    auto *next = pending_.load(std::memory_order_acquire);
    if (!next) {
        fade_ = Fade::none;
        return;
    }
    static const MixerGraph::Pairs empty{};
    const auto activeFormat = format();
    const auto *before = playing_ && playing_->graph.format == activeFormat ? &playing_->graph : nullptr;
    const auto *after = next->graph.format == activeFormat ? &next->graph : nullptr;
    const bool sourceWet =
        markChanges(before ? before->sources : empty, after ? after->sources : empty, sourceChanges_);
    const bool destinationWet = markChanges(
        before ? before->destinations : empty, after ? after->destinations : empty, destinationChanges_);
    if (fade_ != Fade::toDry && (sourceWet || destinationWet)) {
        fade_ = Fade::toDry;
        return;
    }
    fade_ = Fade::fromDry;
    adopt(next);
}

void Mixer::applyEffects(const MixerGraph::Pairs &pairs,
                         const ChangedPairs &changes,
                         float (*channels)[MaxFrames],
                         int frames) {
    for (int i = 0; i < MixerPairs; ++i) {
        const auto &pair = pairs[i];
        if (pair.empty()) {
            continue;
        }
        float *audio[] = {channels[i * 2], channels[i * 2 + 1]};
        const auto fading = fade_ == Fade::none ? 0 : changes[i];
        for (int channel = 0; channel < 2; ++channel) {
            if (fading & (1 << channel)) {
                std::copy_n(audio[channel], frames, dry_[channel]);
            }
        }
        processChain(pair.left, {audio[0], pair.stereo ? audio[1] : nullptr, frames});
        processChain(pair.right, {audio[1], nullptr, frames});
        for (int channel = 0; channel < 2; ++channel) {
            if (!(fading & (1 << channel))) {
                continue;
            }
            for (int frame = 0; frame < frames; ++frame) {
                const float progress = (frame + 1.f) / frames;
                const float wet = fade_ == Fade::toDry ? 1 - progress : progress;
                const float dry = dry_[channel][frame];
                audio[channel][frame] =
                    std::isfinite(dry) ? dry + (audio[channel][frame] - dry) * wet : audio[channel][frame];
            }
        }
    }
}

void Mixer::apply(const Gains &target, Gains &previous, float (*channels)[MaxFrames], int frames) {
    for (int port = 0; port < v2::Ports; ++port) {
        const float start = previous[port];
        const float end = target[port];
        if (start == end && end == 1.f) {
            continue;
        }
        const float step = (end - start) / frames;
        for (int frame = 0; frame < frames; ++frame) {
            channels[port][frame] *= start + step * (frame + 1);
        }
        previous[port] = end;
    }
}

void Mixer::process(MixerSide side, float (*channels)[MaxFrames], int frames) {
    if (playing_) {
        const bool source = side == MixerSide::source;
        if (playing_->graph.format == format()) {
            applyEffects(source ? playing_->graph.sources : playing_->graph.destinations,
                         source ? sourceChanges_ : destinationChanges_,
                         channels,
                         frames);
        }
        if (side == MixerSide::source) {
            apply(playing_->sources, sourceGain_, channels, frames);
        } else {
            apply(playing_->destinations, destinationGain_, channels, frames);
        }
    }
}
} // namespace dl
