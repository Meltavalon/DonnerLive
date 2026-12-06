// SPDX-License-Identifier: AGPL-3.0-only
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>

namespace {
class Fixture final : public juce::AudioProcessor {
    static constexpr int Delay = 16;
    std::array<std::array<float, Delay>, 2> buffer_{};
    int position_ = 0;
    float gain_ = .5f;

  public:
    Fixture()
        : AudioProcessor(BusesProperties()
                             .withInput("Input", juce::AudioChannelSet::stereo(), true)
                             .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
        setLatencySamples(Delay);
    }

    const juce::String getName() const override {
        return "DonnerLive Test Effect";
    }

    bool acceptsMidi() const override {
        return false;
    }

    bool producesMidi() const override {
        return false;
    }

    double getTailLengthSeconds() const override {
        return 0;
    }

    int getNumPrograms() override {
        return 1;
    }

    int getCurrentProgram() override {
        return 0;
    }

    void setCurrentProgram(int) override {}

    const juce::String getProgramName(int) override {
        return {};
    }

    void changeProgramName(int, const juce::String &) override {}

    bool hasEditor() const override {
        return false;
    }

    juce::AudioProcessorEditor *createEditor() override {
        return nullptr;
    }

    void releaseResources() override {}

    bool isBusesLayoutSupported(const BusesLayout &layout) const override {
        const auto channels = layout.getMainInputChannelSet();
        return channels == layout.getMainOutputChannelSet() && (channels.size() == 1 || channels.size() == 2);
    }

    void prepareToPlay(double, int) override {
        buffer_ = {};
        position_ = 0;
    }

    void processBlock(juce::AudioBuffer<float> &audio, juce::MidiBuffer &) override {
        for (int frame = 0; frame < audio.getNumSamples(); ++frame) {
            for (int channel = 0; channel < audio.getNumChannels(); ++channel) {
                auto &delayed = buffer_[channel][position_];
                const auto input = audio.getSample(channel, frame);
                audio.setSample(channel, frame, delayed * gain_);
                delayed = input;
            }
            position_ = (position_ + 1) % Delay;
        }
        gain_ = .25f;
    }

    void getStateInformation(juce::MemoryBlock &state) override {
        state.replaceAll(&gain_, sizeof(gain_));
    }

    void setStateInformation(const void *state, int size) override {
        if (size == sizeof(gain_)) {
            std::memcpy(&gain_, state, sizeof(gain_));
        }
    }
};
} // namespace

juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter() {
    return new Fixture;
}
