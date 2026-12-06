// SPDX-License-Identifier: AGPL-3.0-only
#include "vst_catalog.hpp"

namespace studio {
namespace {
constexpr uint64_t ScanTimeoutMs = 15000;

std::vector<juce::PluginDescription> readPlugins(const juce::XmlElement &root) {
    std::vector<juce::PluginDescription> plugins;
    for (auto *element : root.getChildIterator()) {
        juce::PluginDescription plugin;
        if (plugin.loadFromXml(*element) && plugin.pluginFormatName == "VST3" && !plugin.isInstrument) {
            plugins.push_back(std::move(plugin));
        }
    }
    return plugins;
}

float processProbeBlock(VstEffect &effect, int channels) {
    float left[64], right[64];
    std::fill_n(left, 64, .25f);
    std::fill_n(right, 64, .125f);
    effect.process({left, channels == 2 ? right : nullptr, 64}, {});
    return left[63];
}

bool verifyPlugin(VstHost &host,
                  const juce::PluginDescription &description,
                  VstEffect &effect,
                  int channels,
                  juce::XmlElement &report) {
    const float before = processProbeBlock(effect, channels);
    if (effect.failed()) {
        return false;
    }
    const auto savedState = effect.state();
    juce::String error;
    auto restored = host.load(description, savedState, {48000, 64}, channels, error);
    if (!restored) {
        return false;
    }
    const float after = processProbeBlock(*restored, channels);
    if (restored->failed()) {
        return false;
    }
    const std::unique_ptr<juce::AudioProcessorEditor> editor(restored->createEditor());
    report.setAttribute("initialSample", before);
    report.setAttribute("restoredSample", after);
    report.setAttribute("latencySamples", restored->latencySamples());
    report.setAttribute("editor", editor != nullptr);
    return editor != nullptr;
}
} // namespace

VstCatalog::VstCatalog(juce::File cache) : cache_(std::move(cache)) {
    auto root = juce::parseXML(cache_);
    if (!root || !root->hasTagName("DonnerLiveVST3") || root->getIntAttribute("version") != 1) {
        return;
    }
    customPaths_ = juce::FileSearchPath(root->getStringAttribute("paths"));
    for (auto *element : root->getChildWithTagNameIterator("module")) {
        const auto path = element->getStringAttribute("path");
        if (path.isNotEmpty()) {
            modules_[path] = {element->getStringAttribute("modified").getLargeIntValue(),
                              element->getStringAttribute("error"),
                              readPlugins(*element)};
        }
    }
}

VstCatalog::~VstCatalog() {
    if (child_) {
        child_->kill();
    }
}

bool VstCatalog::save() {
    juce::XmlElement root("DonnerLiveVST3");
    root.setAttribute("version", 1);
    root.setAttribute("paths", customPaths_.toString());
    for (const auto &[path, module] : modules_) {
        auto *element = root.createNewChildElement("module");
        element->setAttribute("path", path);
        element->setAttribute("modified", juce::String(module.modified));
        element->setAttribute("error", module.error);
        for (const auto &plugin : module.plugins) {
            element->addChildElement(plugin.createXml().release());
        }
    }
    return cache_.getParentDirectory().createDirectory().wasOk() && root.writeTo(cache_);
}

void VstCatalog::addDirectory(const juce::File &directory) {
    if (directory.isDirectory() && !scanning()) {
        customPaths_.addIfNotAlreadyThere(directory);
        scan(false);
        if (!save()) {
            error_ = juce::String::fromUTF8("无法保存 VST3 缓存");
        }
    }
}

void VstCatalog::scan(bool retryFailures) {
    if (scanning()) {
        return;
    }
    error_.clear();
    juce::VST3PluginFormat format;
    auto paths = format.getDefaultLocationsToSearch();
    paths.addPath(customPaths_);
    for (const auto &path : format.searchPathsForPlugins(paths, true, false)) {
        const auto existing = modules_.find(path);
        const auto modified = juce::File(path).getLastModificationTime().toMilliseconds();
        if (existing == modules_.end() || existing->second.modified != modified ||
            (retryFailures && existing->second.error.isNotEmpty())) {
            queue_.addIfNotAlreadyThere(path);
        }
    }
    startNext();
}

void VstCatalog::startNext() {
    if (queue_.isEmpty()) {
        return;
    }
    current_ = queue_[0];
    queue_.remove(0);
    result_ = std::make_unique<juce::TemporaryFile>(juce::String(".xml"));
    child_ = std::make_unique<juce::ChildProcess>();
    const auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    const juce::StringArray arguments{
        exe.getFullPathName(), "--scan-vst3-module", current_, result_->getFile().getFullPathName()};
    startedAt_ = GetTickCount64();
    if (!child_->start(arguments, 0)) {
        finish(juce::String::fromUTF8("无法启动扫描进程"));
    }
}

void VstCatalog::finish(juce::String error) {
    Module module;
    module.modified = juce::File(current_).getLastModificationTime().toMilliseconds();
    module.error = std::move(error);
    if (module.error.isEmpty()) {
        const auto root = juce::parseXML(result_->getFile());
        if (root && root->hasTagName("VST3Probe")) {
            module.plugins = readPlugins(*root);
            module.error = root->getStringAttribute("error");
        } else {
            module.error = juce::String::fromUTF8("扫描结果无法读取");
        }
    }
    modules_[current_] = std::move(module);
    child_.reset();
    result_.reset();
    current_.clear();
    if (!save()) {
        error_ = juce::String::fromUTF8("无法保存 VST3 缓存");
    }
}

void VstCatalog::service() {
    if (!child_) {
        startNext();
    } else if (!child_->isRunning()) {
        finish(child_->getExitCode() == 0 ? juce::String{} : juce::String::fromUTF8("扫描进程异常退出"));
    } else if (GetTickCount64() - startedAt_ >= ScanTimeoutMs) {
        child_->kill();
        finish(juce::String::fromUTF8("扫描超时"));
    }
}

bool VstCatalog::scanning() const {
    return child_ || !queue_.isEmpty();
}

std::vector<juce::PluginDescription> VstCatalog::plugins() const {
    std::vector<juce::PluginDescription> plugins;
    for (const auto &[path, module] : modules_) {
        if (module.error.isEmpty() && juce::File(path).exists()) {
            plugins.insert(plugins.end(), module.plugins.begin(), module.plugins.end());
        }
    }
    return plugins;
}

juce::String VstCatalog::status() const {
    if (scanning()) {
        return juce::String::fromUTF8("扫描中 · ") + juce::File(current_).getFileName();
    }
    if (error_.isNotEmpty()) {
        return error_;
    }
    const auto failed = std::count_if(
        modules_.begin(), modules_.end(), [](const auto &entry) { return entry.second.error.isNotEmpty(); });
    return juce::String((int)plugins().size()) + juce::String::fromUTF8(" 个 VST3 效果 · ") +
           juce::String((int)failed) + juce::String::fromUTF8(" 项失败");
}

juce::String VstCatalog::failureDetails() const {
    juce::StringArray failures;
    for (const auto &[path, module] : modules_) {
        if (module.error.isNotEmpty()) {
            failures.add(path + "  " + module.error);
        }
    }
    return failures.joinIntoString("\n");
}

int VstCatalog::probe(const juce::File &module, const juce::File &output, bool verify) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> candidates;
    format.findAllTypesForFile(candidates, module.getFullPathName());
    juce::XmlElement root("VST3Probe");
    VstHost host;
    juce::String error;
    for (const auto *plugin : candidates) {
        if (plugin->isInstrument) {
            continue;
        }
        int channels = 2;
        auto instance = host.load(*plugin, {}, {48000, 64}, channels, error);
        if (!instance) {
            channels = 1;
            instance = host.load(*plugin, {}, {48000, 64}, channels, error);
        }
        if (instance) {
            auto description = plugin->createXml();
            if (!verify || verifyPlugin(host, *plugin, *instance, channels, *description)) {
                root.addChildElement(description.release());
            } else {
                error = "VST3 process, state, or editor verification failed";
            }
        }
    }
    if (root.getNumChildElements() == 0 && (candidates.isEmpty() || error.isNotEmpty())) {
        root.setAttribute("error", error.isEmpty() ? juce::String::fromUTF8("未能识别 VST3 模块") : error);
    }
    return root.writeTo(output) && (!verify || root.getNumChildElements() > 0) ? 0 : 1;
}
} // namespace studio
