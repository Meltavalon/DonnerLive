// SPDX-License-Identifier: AGPL-3.0-only
#include "../src/engine/mixer.hpp"
#include "../src/panel/studio/mixer_layout.hpp"
#include <iostream>

namespace {
using namespace dl;
constexpr int BlockFrames = 64;
constexpr MixerFormat Format{48000, BlockFrames};

struct Audio {
    float sources[v2::Ports][MaxFrames]{}, destinations[v2::Ports][MaxFrames]{};
};

void require(bool condition, const char *message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void requireNear(float actual, float expected, const char *message) {
    require(std::abs(actual - expected) < .001f, message);
}

void mixerShowsOnlyRequestedDawChannels() {
    using studio::Port;
    const std::vector<Port> ports{{0, 0, true},
                                  {1, 0, true},
                                  {0, 1, false},
                                  {1, 1, false},
                                  {v2::HostSource, 2, true},
                                  {v2::HostSource + 1, 2, true},
                                  {v2::HostSource + 2, 2, true},
                                  {v2::HardwareTarget, 3, false},
                                  {v2::HardwareTarget + 1, 3, false}};
    MixerSettings settings;
    auto strips = studio::mixerStrips(studio::hostUsagePorts(ports, 3, 2), settings);
    require(strips.size() == 5, "Unexpected number of visible mixer strips");
    require(strips[2].port.id == v2::HostSource + 1 && strips[2].channels == 2,
            "A right-only DAW return displayed its unused left channel");
    require(strips[3].port.row == 1 && strips[3].channels == 3,
            "A fully requested stereo pair did not share a strip");
    require(!strips[3].contains({MixerSide::source, 0}), "A destination strip matched a source port");

    std::map<int, studio::StripStyle> styles;
    styles[studio::stripKey(strips[0].address(), strips[0].linked)].group = L"Voice";
    styles[studio::stripKey(strips[3].address(), strips[3].linked)].group = L"Voice";
    studio::clusterMixerGroups(strips, styles);
    require(strips[0].port.row == 0 && strips[1].port.row == 1 && strips[2].port.id == 1,
            "Grouping did not keep members adjacent in their original order");
}

void process(Mixer &mixer, v2::Router &router, const v2::Routes &routes, Audio &audio) {
    mixer.beginBlock();
    mixer.process(MixerSide::source, audio.sources, BlockFrames);
    router.mix(audio.sources, audio.destinations, routes, BlockFrames);
    mixer.process(MixerSide::destination, audio.destinations, BlockFrames);
    router.finish(audio.sources, audio.destinations, nullptr, BlockFrames);
}

void defaultMixerMatchesRouting() {
    auto audio = std::make_unique<Audio>();
    auto reference = std::make_unique<Audio>();
    for (int port = 0; port < v2::Ports; ++port) {
        for (int frame = 0; frame < BlockFrames; ++frame) {
            audio->sources[port][frame] = reference->sources[port][frame] = (port - frame) * .1f;
        }
    }
    Mixer mixer;
    mixer.publish({});
    v2::Router router, original;
    auto routes = v2::preset();
    process(mixer, router, routes, *audio);
    original.mix(reference->sources, reference->destinations, routes, BlockFrames);
    original.finish(reference->sources, reference->destinations, nullptr, BlockFrames);
    require(std::memcmp(audio->destinations, reference->destinations, sizeof(audio->destinations)) == 0,
            "Unity mixer changed samples");
}

void fadersFollowRouting() {
    auto audio = std::make_unique<Audio>();
    MixerSettings settings;
    auto &input = settings.pair({MixerSide::source, 0});
    input.left.decibels = -6.0206f;
    auto &output = settings.pair({MixerSide::destination, v2::HardwareTarget});
    output.linked.decibels = -6.0206f;
    Mixer mixer;
    mixer.publish(settings);
    v2::Routes routes{};
    routes.gain[0][0] = routes.gain[0][v2::HardwareTarget] = routes.gain[1][v2::HardwareTarget] = 1;
    v2::Router router;
    auto run = [&] {
        std::fill_n(audio->sources[0], BlockFrames, .5f);
        std::fill_n(audio->sources[1], BlockFrames, .25f);
        process(mixer, router, routes, *audio);
    };
    run();
    run();
    requireNear(audio->destinations[0][0], .25f, "Source fader did not affect first send");
    requireNear(
        audio->destinations[v2::HardwareTarget][0], .25f, "Destination fader did not affect mixed output");

    output.linked.muted = true;
    require(mixer.canPublish(), "Mixer did not acknowledge initial faders");
    mixer.publish(settings);
    run();
    requireNear(audio->destinations[0][0], .25f, "Destination mute changed another send");
    require(audio->destinations[v2::HardwareTarget][0] > .20f, "Destination mute did not ramp");
    requireNear(
        audio->destinations[v2::HardwareTarget][BlockFrames - 1], 0, "Destination mute did not reach zero");
    input.stereo = true;
    requireNear(input.fader(0).decibels, 0, "Linked fader did not retain its bank");
    input.stereo = false;
    requireNear(input.fader(0).decibels, -6.0206f, "Mono fader did not retain its bank");
}

class AffineEffect final : public EffectProcessor {
    float gain_, bias_;

  public:
    AffineEffect(float gain, float bias) : gain_(gain), bias_(bias) {}

    void process(EffectBlock block, const EffectValues &) noexcept override {
        for (auto *channel : {block.left, block.right}) {
            if (channel) {
                for (int frame = 0; frame < block.frames; ++frame) {
                    channel[frame] = channel[frame] * gain_ + bias_;
                }
            }
        }
    }
};

void chainEditsFadeOnlyChangedChannels() {
    Mixer mixer;
    mixer.setFormat(Format);
    MixerSettings settings;
    MixerGraph graph;
    graph.format = Format;
    auto &pair = graph.sources[0];
    pair.stereo = false;
    pair.left = {{std::make_shared<AffineEffect>(2, 0), {}}, {std::make_shared<AffineEffect>(1, .1f), {}}};
    pair.right = {{std::make_shared<AffineEffect>(3, 0), {}}};
    graph.destinations[0].left = {{std::make_shared<AffineEffect>(2, 0), {}}};
    mixer.publish(settings, graph);
    require(mixer.graphReady(), "Prepared graph was not available to the engine");

    auto audio = std::make_unique<Audio>();
    v2::Router router;
    v2::Routes routes{};
    routes.gain[0][0] = routes.gain[1][0] = routes.gain[0][2] = 1;
    auto run = [&] {
        std::fill_n(audio->sources[0], BlockFrames, .1f);
        std::fill_n(audio->sources[1], BlockFrames, .2f);
        process(mixer, router, routes, *audio);
    };
    run();
    run();
    requireNear(audio->destinations[0][0], 1.8f, "Destination effect did not run after summing the sources");
    requireNear(audio->destinations[2][0], .3f, "Source effect did not reach the second send");

    require(mixer.canPublish(), "Mixer did not acknowledge initial chain");
    std::swap(pair.left[0], pair.left[1]);
    mixer.publish(settings, graph);
    run();
    requireNear(audio->sources[0][BlockFrames - 1], .1f, "Old chain did not fade to dry");
    requireNear(audio->sources[1][0], .6f, "Editing left chain affected right channel");
    require(!mixer.canPublish(), "Old chain was acknowledged before the swap");
    run();
    requireNear(audio->sources[0][BlockFrames - 1], .4f, "New chain did not fade in using the new order");
    require(mixer.canPublish(), "New chain was not acknowledged");
}

void builtInEffectsRespondToSignal() {
    auto eq = createBuiltInEffect(EffectKind::equalizer, 48000);
    auto values = defaultEffectValues(EffectKind::equalizer);
    float left[BlockFrames], right[BlockFrames];
    values[0] = 150;
    for (int i = 0; i < 100; ++i) {
        std::fill_n(left, BlockFrames, .5f);
        eq->process({left, nullptr, BlockFrames}, values);
    }
    requireNear(left[BlockFrames - 1], 0, "High-pass filter passed DC");

    auto compressor = createBuiltInEffect(EffectKind::compressor, 48000);
    values = defaultEffectValues(EffectKind::compressor);
    for (int i = 0; i < 100; ++i) {
        std::fill_n(left, BlockFrames, .8f);
        std::fill_n(right, BlockFrames, .08f);
        compressor->process({left, right, BlockFrames}, values);
    }
    require(compressor->gainReduction() > 6, "Compressor did not reduce gain");
    requireNear(left[0] / right[0], 10, "Compressor did not link stereo gain");

    auto gate = createBuiltInEffect(EffectKind::gate, 48000);
    values = defaultEffectValues(EffectKind::gate);
    for (int i = 0; i < 1000; ++i) {
        std::fill_n(left, BlockFrames, .0001f);
        gate->process({left, nullptr, BlockFrames}, values);
    }
    require(left[0] < .00001f && left[0] > 0, "Gate did not apply bounded attenuation");
}
} // namespace

int main() {
    try {
        mixerShowsOnlyRequestedDawChannels();
        defaultMixerMatchesRouting();
        fadersFollowRouting();
        chainEditsFadeOnlyChangedChannels();
        builtInEffectsRespondToSignal();
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
