// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "../../engine/mixer.hpp"
#include "../studio/mixer_layout.hpp"
#include "vst_catalog.hpp"
#include <juce_core/juce_core.h>
#include <map>
#include <set>

namespace studio {
class MixerControls {
    juce::File file_;
    juce::File vstSession_;
    std::unique_ptr<VstCatalog> catalog_;
    VstHost host_;
    dl::Mixer mixer_;
    std::unique_ptr<VstEditorWindow> editor_;
    bool ownsVstSession_ = false;
    bool pending_ = true;
    dl::MixerFormat format_;
    std::map<std::string, std::shared_ptr<dl::EffectProcessor>> effects_;
    std::map<std::string, juce::String> pluginErrors_;
    std::set<std::string> saveRequests_;

    void fillGraph(dl::MixerGraph::Pairs &pairs, dl::MixerSide side);
    void fillChain(dl::MixerGraph::Chain &active, const dl::EffectChainSettings &chain, int channels);
    std::shared_ptr<VstEffect> loadPlugin(const dl::EffectSlot &slot, int channels);
    dl::EffectSlot *findSlot(const std::string &id);
    void saveSettings();
    void saveReadyPlugins();
    bool capturePlugin(const std::string &id, VstEffect &effect);

  public:
    static constexpr int MaxEffectsPerChain = 16;
    dl::MixerSettings settings;
    std::map<int, StripStyle> stripStyles;
    juce::String loadError;
    juce::String saveError;

    explicit MixerControls(const std::filesystem::path &routingPath);

    dl::Mixer &audio() {
        return mixer_;
    }

    void changed(bool save = true);
    void saveStripLayout();
    void service(bool stopped = false);
    dl::EffectChainSettings &chain(dl::MixerAddress address);
    dl::EffectProcessor *processor(const std::string &id) const;
    uint64_t chainLatency(const dl::EffectChainSettings &chain) const;
    void removeProcessor(const std::string &id);
    VstCatalog &catalog();
    juce::String pluginError(const dl::EffectSlot &slot) const;
    void recoverPlugin(dl::EffectSlot &slot);
    void showPluginEditor(const dl::EffectSlot &slot, int channels);
    void closePluginEditor();
    void savePlugin(const std::string &id);
    void captureStopped();
};
} // namespace studio
