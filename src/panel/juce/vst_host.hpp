// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "../../engine/mixer.hpp"
#include <juce_audio_processors/juce_audio_processors.h>

namespace studio {
class VstEffect final : public dl::EffectProcessor {
    std::unique_ptr<juce::AudioPluginInstance> plugin_;
    juce::AudioBuffer<float> buffer_;
    juce::MidiBuffer midi_;
    std::atomic<bool> pauseRequested_{false}, processing_{false}, failed_{false};
    float samples_[2][dl::MaxFrames]{};

    void processPlugin(dl::EffectBlock block);

  public:
    explicit VstEffect(std::unique_ptr<juce::AudioPluginInstance> plugin);
    ~VstEffect() override;
    void process(dl::EffectBlock block, const dl::EffectValues &) noexcept override;
    int latencySamples() const override;
    bool failed() const;
    void pause(bool pause);
    bool idle() const;
    std::string state() const;
    juce::AudioProcessorEditor *createEditor();
};

class VstHost {
    juce::AudioPluginFormatManager manager_;

  public:
    VstHost();
    std::shared_ptr<VstEffect> load(const juce::PluginDescription &description,
                                    const std::string &state,
                                    dl::MixerFormat format,
                                    int channels,
                                    juce::String &error) const;
};

class VstEditorWindow final : public juce::DocumentWindow {
    std::shared_ptr<VstEffect> effect_;

  public:
    const std::string slotId;
    VstEditorWindow(juce::String name, std::string id, std::shared_ptr<VstEffect> effect);
    ~VstEditorWindow() override;
    void closeButtonPressed() override;
};

bool parsePluginDescription(const std::string &xml, juce::PluginDescription &description);
} // namespace studio
