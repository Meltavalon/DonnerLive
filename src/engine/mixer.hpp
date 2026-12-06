// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "routing_v2.hpp"
#include "effects.hpp"
#include <array>
#include <memory>

namespace dl {
enum class MixerSide { source, destination };

constexpr int MixerPairs = v2::Ports / 2;
constexpr float MinimumFaderDb = -60.f, MaximumFaderDb = 6.f;

struct MixerAddress {
    MixerSide side = MixerSide::source;
    int port = 0;
};

struct FaderSettings {
    float decibels = 0;
    bool muted = false;
    EffectChainSettings effects;
};

struct MixerPair {
    bool stereo = true;
    FaderSettings linked, left, right;

    FaderSettings &fader(int port) {
        return stereo ? linked : port % 2 == 0 ? left : right;
    }
};

struct MixerSettings {
    std::array<MixerPair, MixerPairs> sources{}, destinations{};

    MixerSettings() {
        sources.front().stereo = false;
    }

    MixerPair &pair(MixerAddress address) {
        auto &pairs = address.side == MixerSide::source ? sources : destinations;
        return pairs.at(address.port / 2);
    }
};

struct MixerFormat {
    int sampleRate = 0, frames = 0;

    bool operator==(MixerFormat other) const {
        return sampleRate == other.sampleRate && frames == other.frames;
    }
};

struct ActiveEffect {
    std::shared_ptr<EffectProcessor> processor;
    EffectValues values;
};

struct MixerGraph {
    using Chain = std::vector<ActiveEffect>;

    struct Pair {
        bool stereo = true;
        Chain left, right;

        bool empty() const {
            return left.empty() && right.empty();
        }
    };

    using Pairs = std::array<Pair, MixerPairs>;
    Pairs sources, destinations;
    MixerFormat format;
};

class Mixer {
    using Gains = std::array<float, v2::Ports>;
    using ChangedPairs = std::array<unsigned char, MixerPairs>;

    struct Snapshot {
        Gains sources, destinations;
        MixerGraph graph;
        Snapshot(const MixerSettings &settings, MixerGraph effects);
    };

    std::unique_ptr<Snapshot> current_, next_;
    std::atomic<Snapshot *> pending_{nullptr}, applied_{nullptr};
    std::atomic<uint64_t> format_{0};
    std::atomic<uint64_t> preparedFormat_{0};
    const Snapshot *playing_ = nullptr;
    Gains sourceGain_{}, destinationGain_{};
    ChangedPairs sourceChanges_{}, destinationChanges_{};
    enum class Fade { none, toDry, fromDry } fade_ = Fade::none;
    float dry_[2][MaxFrames]{};

    static void apply(const Gains &target, Gains &previous, float (*channels)[MaxFrames], int frames);
    void applyEffects(const MixerGraph::Pairs &pairs,
                      const ChangedPairs &changes,
                      float (*channels)[MaxFrames],
                      int frames);
    void adopt(Snapshot *next);

  public:
    bool canPublish();
    void publish(const MixerSettings &settings, MixerGraph graph = {});
    void settle();
    void setFormat(MixerFormat format);
    MixerFormat format() const;
    bool graphReady() const;
    void beginBlock();
    void process(MixerSide side, float (*channels)[MaxFrames], int frames);
};
} // namespace dl
