// SPDX-License-Identifier: AGPL-3.0-only
#include "mixer_controls.hpp"
#include <set>

namespace studio {
namespace {
constexpr const char *BankNames[] = {"stereo", "left", "right"};

void readChain(const juce::XmlElement &bank,
               dl::EffectChainSettings &chain,
               std::set<std::string> &ids,
               bool recoverVst) {
    chain.bypassed = bank.getBoolAttribute("bypassed");
    chain.slots.clear();
    for (auto *node : bank.getChildWithTagNameIterator("effect")) {
        if (chain.slots.size() >= MixerControls::MaxEffectsPerChain) {
            break;
        }
        const int kind = node->getIntAttribute("kind", -1);
        if (kind < 0 || kind > (int)dl::EffectKind::vst3) {
            continue;
        }
        dl::EffectSlot slot;
        slot.id = node->getStringAttribute("id").toStdString();
        if (slot.id.empty() || !ids.insert(slot.id).second) {
            slot.id = juce::Uuid().toString().toStdString();
            ids.insert(slot.id);
        }
        slot.kind = (dl::EffectKind)kind;
        slot.bypassed = node->getBoolAttribute("bypassed");
        if (slot.kind == dl::EffectKind::vst3) {
            slot.recoveryRequired = recoverVst || node->getBoolAttribute("recover");
            slot.pluginState = node->getStringAttribute("state").toStdString();
            if (auto *description = node->getChildByName("PLUGIN")) {
                slot.pluginName = description->getStringAttribute("name").toStdString();
                slot.pluginDescription = description->toString().toStdString();
            }
        }
        slot.values = dl::defaultEffectValues(slot.kind);
        const auto &parameters = dl::effectParameters(slot.kind);
        for (size_t i = 0; i < parameters.size(); ++i) {
            const float value = (float)node->getDoubleAttribute("p" + juce::String(i), slot.values[i]);
            if (std::isfinite(value)) {
                slot.values[i] = std::clamp(value, parameters[i].minimum, parameters[i].maximum);
            }
        }
        chain.slots.push_back(std::move(slot));
    }
}

void writeChain(juce::XmlElement &bank, const dl::EffectChainSettings &chain) {
    bank.setAttribute("bypassed", chain.bypassed);
    for (const auto &slot : chain.slots) {
        auto *node = bank.createNewChildElement("effect");
        node->setAttribute("id", juce::String(slot.id));
        node->setAttribute("kind", (int)slot.kind);
        node->setAttribute("bypassed", slot.bypassed);
        if (slot.kind == dl::EffectKind::vst3) {
            node->setAttribute("recover", slot.recoveryRequired);
            node->setAttribute("state", juce::String(slot.pluginState));
            if (auto description = juce::parseXML(juce::String(slot.pluginDescription))) {
                node->addChildElement(description.release());
            }
        }
        const auto &parameters = dl::effectParameters(slot.kind);
        for (size_t i = 0; i < parameters.size(); ++i) {
            node->setAttribute("p" + juce::String(i), slot.values[i]);
        }
    }
}

std::array<dl::FaderSettings *, 3> faders(dl::MixerPair &pair) {
    return {&pair.linked, &pair.left, &pair.right};
}

void readPair(const juce::XmlElement &node,
              dl::MixerSettings &settings,
              std::set<std::string> &ids,
              bool recoverVst) {
    const int port = node.getIntAttribute("port", -1);
    if (port < 0 || port >= dl::v2::Ports || port % 2 != 0) {
        return;
    }
    auto side = node.getBoolAttribute("source") ? dl::MixerSide::source : dl::MixerSide::destination;
    auto &pair = settings.pair({side, port});
    pair.stereo = node.getBoolAttribute("linked", pair.stereo);
    const auto banks = faders(pair);
    for (int i = 0; i < (int)banks.size(); ++i) {
        if (auto *bank = node.getChildByName(BankNames[i])) {
            const auto decibels = (float)bank->getDoubleAttribute("dB");
            if (std::isfinite(decibels)) {
                banks[i]->decibels = std::clamp(decibels, dl::MinimumFaderDb, dl::MaximumFaderDb);
            }
            banks[i]->muted = bank->getBoolAttribute("muted");
            readChain(*bank, banks[i]->effects, ids, recoverVst);
        }
    }
}

void writePairs(juce::XmlElement &root, dl::MixerSettings &settings, dl::MixerSide side) {
    for (int port = 0; port < dl::v2::Ports; port += 2) {
        auto &pair = settings.pair({side, port});
        auto *node = root.createNewChildElement("pair");
        node->setAttribute("source", side == dl::MixerSide::source);
        node->setAttribute("port", port);
        node->setAttribute("linked", pair.stereo);
        const auto banks = faders(pair);
        for (int i = 0; i < (int)banks.size(); ++i) {
            auto *bank = node->createNewChildElement(BankNames[i]);
            bank->setAttribute("dB", banks[i]->decibels);
            bank->setAttribute("muted", banks[i]->muted);
            writeChain(*bank, banks[i]->effects);
        }
    }
}

bool unfinishedVstSession(const juce::File &file) {
    if (!file.existsAsFile()) {
        return false;
    }
    const auto pid = (DWORD)file.loadFileAsString().getLargeIntValue();
    const auto process = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    if (!process) {
        return !pid || GetLastError() != ERROR_ACCESS_DENIED;
    }
    const bool exited = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
    CloseHandle(process);
    return exited;
}
} // namespace

MixerControls::MixerControls(const std::filesystem::path &routingPath) {
    auto path = std::filesystem::absolute(routingPath);
    path += L".effects.xml";
    file_ = juce::File(juce::String(path.c_str()));
    vstSession_ = file_.getSiblingFile(file_.getFileName() + ".vst3-session");
    catalog_ = std::make_unique<VstCatalog>(file_.getSiblingFile(file_.getFileName() + ".vst3-catalog.xml"));
    if (file_.existsAsFile()) {
        auto root = juce::parseXML(file_);
        if (root && root->hasTagName("DonnerLiveEffects") && root->getIntAttribute("version") == 1) {
            std::set<std::string> ids;
            const bool recoverVst = unfinishedVstSession(vstSession_);
            for (auto *node : root->getChildWithTagNameIterator("pair")) {
                readPair(*node, settings, ids, recoverVst);
            }
            for (auto *node : root->getChildWithTagNameIterator("strip")) {
                const int key = node->getIntAttribute("key", -1);
                const int dock = node->getIntAttribute("dock", (int)MixerDock::centre);
                const int tint = node->getIntAttribute("tint");
                if (key >= 0 && key < 4 * dl::v2::Ports && dock >= 0 && dock <= (int)MixerDock::right &&
                    tint >= 0 && tint <= 0xffffff) {
                    stripStyles[key] = {(MixerDock)dock,
                                        node->getStringAttribute("group").toWideCharPointer(),
                                        (unsigned)tint};
                }
            }
        } else {
            loadError = juce::String::fromUTF8("无法读取效果配置。请修复或移走文件后重启。");
        }
    }
    service(true);
}

void MixerControls::changed(bool save) {
    if (loadError.isNotEmpty()) {
        throw std::runtime_error(loadError.toStdString());
    }
    pending_ = true;
    if (save) {
        saveSettings();
    }
    service();
}

void MixerControls::saveSettings() {
    juce::XmlElement root("DonnerLiveEffects");
    root.setAttribute("version", 1);
    writePairs(root, settings, dl::MixerSide::source);
    writePairs(root, settings, dl::MixerSide::destination);
    for (const auto &[key, style] : stripStyles) {
        auto *node = root.createNewChildElement("strip");
        node->setAttribute("key", key);
        node->setAttribute("dock", (int)style.dock);
        node->setAttribute("group", juce::String(style.group.c_str()));
        node->setAttribute("tint", (int)style.tint);
    }
    if (file_.getParentDirectory().createDirectory().failed() || !root.writeTo(file_)) {
        throw std::runtime_error("Could not save mixer settings");
    }
    saveError.clear();
}

void MixerControls::saveStripLayout() {
    if (loadError.isNotEmpty()) {
        throw std::runtime_error(loadError.toStdString());
    }
    saveSettings();
}

void MixerControls::service(bool stopped) {
    catalog_->service();
    if (editor_ && !editor_->isVisible()) {
        closePluginEditor();
    }
    saveReadyPlugins();
    if (stopped) {
        mixer_.settle();
        mixer_.canPublish();
    }
    const auto actualFormat = mixer_.format();
    if (!(format_ == actualFormat)) {
        closePluginEditor();
        format_ = actualFormat;
        effects_.clear();
        pluginErrors_.clear();
        pending_ = true;
    }
    if (pending_ && mixer_.canPublish()) {
        dl::MixerGraph graph;
        graph.format = format_;
        if (format_.sampleRate > 0) {
            fillGraph(graph.sources, dl::MixerSide::source);
            fillGraph(graph.destinations, dl::MixerSide::destination);
        }
        mixer_.publish(settings, std::move(graph));
        pending_ = false;
    }
    if (stopped) {
        mixer_.settle();
        mixer_.canPublish();
    }
}

void MixerControls::fillGraph(dl::MixerGraph::Pairs &pairs, dl::MixerSide side) {
    for (int i = 0; i < dl::MixerPairs; ++i) {
        auto &pair = settings.pair({side, i * 2});
        auto &active = pairs[i];
        active.stereo = pair.stereo;
        if (pair.stereo) {
            fillChain(active.left, pair.linked.effects, 2);
        } else {
            fillChain(active.left, pair.left.effects, 1);
            fillChain(active.right, pair.right.effects, 1);
        }
    }
}

void MixerControls::fillChain(dl::MixerGraph::Chain &active,
                              const dl::EffectChainSettings &chain,
                              int channels) {
    if (chain.bypassed) {
        return;
    }
    for (const auto &slot : chain.slots) {
        if (slot.bypassed || slot.recoveryRequired) {
            continue;
        }
        if (!processor(slot.id)) {
            if (slot.kind == dl::EffectKind::vst3) {
                loadPlugin(slot, channels);
            } else {
                effects_[slot.id] = dl::createBuiltInEffect(slot.kind, format_.sampleRate);
            }
        }
        const auto found = effects_.find(slot.id);
        if (found != effects_.end()) {
            active.push_back({found->second, slot.values});
        }
    }
}

dl::EffectChainSettings &MixerControls::chain(dl::MixerAddress address) {
    return settings.pair(address).fader(address.port).effects;
}

dl::EffectProcessor *MixerControls::processor(const std::string &id) const {
    const auto entry = effects_.find(id);
    return entry == effects_.end() ? nullptr : entry->second.get();
}

uint64_t MixerControls::chainLatency(const dl::EffectChainSettings &chain) const {
    uint64_t total = 0;
    if (chain.bypassed) {
        return total;
    }
    for (const auto &slot : chain.slots) {
        if (!slot.bypassed && slot.kind == dl::EffectKind::vst3) {
            if (const auto *effect = processor(slot.id)) {
                total += std::max(0, effect->latencySamples());
            }
        }
    }
    return total;
}

void MixerControls::removeProcessor(const std::string &id) {
    if (editor_ && editor_->slotId == id) {
        editor_.reset();
    }
    effects_.erase(id);
    pluginErrors_.erase(id);
    saveRequests_.erase(id);
}

VstCatalog &MixerControls::catalog() {
    return *catalog_;
}

juce::String MixerControls::pluginError(const dl::EffectSlot &slot) const {
    if (slot.recoveryRequired) {
        return juce::String::fromUTF8("异常退出后已暂停此插件");
    }
    if (auto *plugin = dynamic_cast<VstEffect *>(processor(slot.id)); plugin && plugin->failed()) {
        return juce::String::fromUTF8("插件处理失败，已旁路");
    }
    const auto error = pluginErrors_.find(slot.id);
    return error == pluginErrors_.end() ? juce::String{} : error->second;
}

std::shared_ptr<VstEffect> MixerControls::loadPlugin(const dl::EffectSlot &slot, int channels) {
    if (const auto found = effects_.find(slot.id); found != effects_.end()) {
        return std::dynamic_pointer_cast<VstEffect>(found->second);
    }
    if (format_.sampleRate == 0 || slot.recoveryRequired || pluginErrors_.count(slot.id)) {
        return {};
    }
    juce::PluginDescription description;
    if (!parsePluginDescription(slot.pluginDescription, description) ||
        !juce::File(description.fileOrIdentifier).exists()) {
        pluginErrors_[slot.id] = juce::String::fromUTF8("找不到原 VST3 模块");
        return {};
    }
    if (!ownsVstSession_) {
        ownsVstSession_ = vstSession_.replaceWithText(juce::String((juce::int64)GetCurrentProcessId()));
        if (!ownsVstSession_) {
            pluginErrors_[slot.id] = juce::String::fromUTF8("无法写入插件恢复记录");
            return {};
        }
    }
    juce::String error;
    try {
        if (auto effect = host_.load(description, slot.pluginState, format_, channels, error)) {
            effects_[slot.id] = effect;
            return effect;
        }
    } catch (const std::exception &exception) {
        error = juce::String::fromUTF8(exception.what());
    }
    pluginErrors_[slot.id] = error.isEmpty() ? juce::String::fromUTF8("无法加载插件") : error;
    return {};
}

void MixerControls::recoverPlugin(dl::EffectSlot &slot) {
    removeProcessor(slot.id);
    slot.recoveryRequired = false;
    slot.bypassed = false;
    changed();
}

void MixerControls::showPluginEditor(const dl::EffectSlot &slot, int channels) {
    if (editor_ && editor_->slotId == slot.id) {
        editor_->setVisible(true);
        editor_->toFront(true);
        return;
    }
    closePluginEditor();
    if (auto effect = loadPlugin(slot, channels)) {
        juce::PluginDescription description;
        parsePluginDescription(slot.pluginDescription, description);
        editor_ = std::make_unique<VstEditorWindow>(description.name, slot.id, std::move(effect));
    }
}

void MixerControls::closePluginEditor() {
    if (editor_) {
        const auto id = editor_->slotId;
        editor_.reset();
        savePlugin(id);
    }
}

void MixerControls::savePlugin(const std::string &id) {
    if (auto *effect = dynamic_cast<VstEffect *>(processor(id)); effect && !effect->failed()) {
        effect->pause(true);
        saveRequests_.insert(id);
        saveReadyPlugins();
    }
}

dl::EffectSlot *MixerControls::findSlot(const std::string &id) {
    for (auto *pairs : {&settings.sources, &settings.destinations}) {
        for (auto &pair : *pairs) {
            for (auto *bank : faders(pair)) {
                for (auto &slot : bank->effects.slots) {
                    if (slot.id == id) {
                        return &slot;
                    }
                }
            }
        }
    }
    return nullptr;
}

bool MixerControls::capturePlugin(const std::string &id, VstEffect &effect) {
    auto *slot = findSlot(id);
    if (!slot || effect.failed()) {
        return false;
    }
    try {
        slot->pluginState = effect.state();
        return true;
    } catch (const std::exception &exception) {
        saveError = juce::String::fromUTF8(exception.what());
        return false;
    }
}

void MixerControls::saveReadyPlugins() {
    bool changed = false;
    for (auto it = saveRequests_.begin(); it != saveRequests_.end();) {
        auto *effect = dynamic_cast<VstEffect *>(processor(*it));
        if (effect && !effect->idle()) {
            ++it;
            continue;
        }
        if (effect) {
            changed |= capturePlugin(*it, *effect);
            effect->pause(false);
        }
        it = saveRequests_.erase(it);
    }
    if (changed) {
        try {
            saveSettings();
        } catch (const std::exception &exception) {
            saveError = juce::String::fromUTF8(exception.what());
        }
    }
}

void MixerControls::captureStopped() {
    closePluginEditor();
    if (!ownsVstSession_) {
        return;
    }
    for (const auto &[id, effect] : effects_) {
        if (auto *plugin = dynamic_cast<VstEffect *>(effect.get())) {
            capturePlugin(id, *plugin);
        }
    }
    saveRequests_.clear();
    try {
        saveSettings();
        service(true);
        ownsVstSession_ = !vstSession_.deleteFile();
    } catch (const std::exception &exception) {
        saveError = juce::String::fromUTF8(exception.what());
    }
}
} // namespace studio
