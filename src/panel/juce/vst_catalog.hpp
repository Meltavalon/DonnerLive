// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "vst_host.hpp"
#include <map>

namespace studio {
class VstCatalog {
    struct Module {
        juce::int64 modified = 0;
        juce::String error;
        std::vector<juce::PluginDescription> plugins;
    };

    juce::File cache_;
    juce::FileSearchPath customPaths_;
    std::map<juce::String, Module> modules_;
    juce::StringArray queue_;
    std::unique_ptr<juce::ChildProcess> child_;
    std::unique_ptr<juce::TemporaryFile> result_;
    juce::String current_;
    uint64_t startedAt_ = 0;
    juce::String error_;

    bool save();
    void startNext();
    void finish(juce::String error);

  public:
    explicit VstCatalog(juce::File cache);
    ~VstCatalog();
    void addDirectory(const juce::File &directory);
    void scan(bool retryFailures);
    void service();
    bool scanning() const;
    juce::String status() const;
    std::vector<juce::PluginDescription> plugins() const;
    juce::String failureDetails() const;

    static int probe(const juce::File &module, const juce::File &output, bool verify = false);
};
} // namespace studio
