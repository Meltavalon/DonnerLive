// SPDX-License-Identifier: AGPL-3.0-only
#include "vst_host.hpp"

namespace studio {
namespace {
bool configureLayout(juce::AudioPluginInstance &plugin, int channels) {
    auto layout = plugin.getBusesLayout();
    if (layout.inputBuses.isEmpty() || layout.outputBuses.isEmpty()) {
        return false;
    }
    const auto main = juce::AudioChannelSet::canonicalChannelSet(channels);
    auto configure = [&](auto &buses) {
        buses.set(0, main);
        for (int i = 1; i < buses.size(); ++i) {
            buses.set(i, juce::AudioChannelSet::disabled());
        }
    };
    configure(layout.inputBuses);
    configure(layout.outputBuses);
    return plugin.setBusesLayout(layout) && plugin.getTotalNumInputChannels() == channels &&
           plugin.getTotalNumOutputChannels() == channels;
}
} // namespace

VstEffect::VstEffect(std::unique_ptr<juce::AudioPluginInstance> plugin) : plugin_(std::move(plugin)) {
    midi_.ensureSize(4096);
}

VstEffect::~VstEffect() {
    plugin_->releaseResources();
}

void VstEffect::processPlugin(dl::EffectBlock block) {
    float *audio[] = {block.left, block.right};
    float *scratch[] = {samples_[0], samples_[1]};
    const int channels = block.right ? 2 : 1;
    for (int channel = 0; channel < channels; ++channel) {
        std::copy_n(audio[channel], block.frames, scratch[channel]);
    }
    buffer_.setDataToReferTo(scratch, channels, block.frames);
    midi_.clear();
    plugin_->processBlock(buffer_, midi_);
    for (int channel = 0; channel < channels; ++channel) {
        for (int frame = 0; frame < block.frames; ++frame) {
            if (std::isfinite(scratch[channel][frame])) {
                audio[channel][frame] = scratch[channel][frame];
            }
        }
    }
}

void VstEffect::process(dl::EffectBlock block, const dl::EffectValues &) noexcept {
    // Announce entry before checking the pause so a state reader can wait for quiescence.
    processing_.store(true);
    if (!pauseRequested_.load() && !failed_.load()) {
        try {
            processPlugin(block);
        } catch (...) {
            failed_.store(true);
        }
    }
    processing_.store(false);
}

int VstEffect::latencySamples() const {
    return failed() ? 0 : plugin_->getLatencySamples();
}

bool VstEffect::failed() const {
    return failed_.load();
}

void VstEffect::pause(bool pause) {
    pauseRequested_.store(pause);
}

bool VstEffect::idle() const {
    return !processing_.load();
}

std::string VstEffect::state() const {
    juce::MemoryBlock state;
    plugin_->getStateInformation(state);
    return state.toBase64Encoding().toStdString();
}

juce::AudioProcessorEditor *VstEffect::createEditor() {
    if (auto *editor = plugin_->createEditorAndMakeActive()) {
        return editor;
    }
    return new juce::GenericAudioProcessorEditor(*plugin_);
}

VstHost::VstHost() {
    manager_.addFormat(std::make_unique<juce::VST3PluginFormat>());
}

std::shared_ptr<VstEffect> VstHost::load(const juce::PluginDescription &description,
                                         const std::string &state,
                                         dl::MixerFormat format,
                                         int channels,
                                         juce::String &error) const {
    if (description.isInstrument || description.pluginFormatName != "VST3" ||
        !juce::File(description.fileOrIdentifier).exists()) {
        error = juce::String::fromUTF8("插件缺失或不是 VST3 音频效果器");
        return {};
    }
    auto plugin = manager_.createPluginInstance(description, format.sampleRate, format.frames, error);
    if (!plugin) {
        return {};
    }
    juce::MemoryBlock bytes;
    if (!state.empty() && bytes.fromBase64Encoding(juce::String(state))) {
        plugin->setStateInformation(bytes.getData(), (int)bytes.getSize());
    }
    if (!configureLayout(*plugin, channels)) {
        error = juce::String::fromUTF8("插件不支持当前单声道或立体声布局");
        return {};
    }
    plugin->setRateAndBufferSizeDetails(format.sampleRate, format.frames);
    plugin->prepareToPlay(format.sampleRate, format.frames);
    return std::make_shared<VstEffect>(std::move(plugin));
}

VstEditorWindow::VstEditorWindow(juce::String name, std::string id, std::shared_ptr<VstEffect> effect)
    : DocumentWindow(name, juce::Colour(0xff1c2026), closeButton), effect_(std::move(effect)),
      slotId(std::move(id)) {
    setUsingNativeTitleBar(true);
    auto *editor = effect_->createEditor();
    setResizable(editor->isResizable(), false);
    setContentOwned(editor, true);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
}

VstEditorWindow::~VstEditorWindow() {
    clearContentComponent();
}

void VstEditorWindow::closeButtonPressed() {
    setVisible(false);
}

bool parsePluginDescription(const std::string &xml, juce::PluginDescription &description) {
    auto document = juce::parseXML(juce::String(xml));
    return document && description.loadFromXml(*document) && description.pluginFormatName == "VST3";
}
} // namespace studio
