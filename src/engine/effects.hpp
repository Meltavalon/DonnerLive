// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <memory>
#include <string>
#include <vector>

namespace dl {
enum class EffectKind { equalizer, compressor, gate, vst3 };

struct EffectParameter {
    const char *name;
    const char *unit;
    float minimum, maximum, initial;
};

using EffectValues = std::array<float, 10>;

const char *effectName(EffectKind kind);
const std::vector<EffectParameter> &effectParameters(EffectKind kind);
EffectValues defaultEffectValues(EffectKind kind);

struct EffectSlot {
    std::string id;
    EffectKind kind = EffectKind::equalizer;
    EffectValues values{};
    bool bypassed = false;
    bool recoveryRequired = false;
    std::string pluginName, pluginDescription, pluginState;
};

struct EffectChainSettings {
    std::vector<EffectSlot> slots;
    bool bypassed = false;
};

struct EffectBlock {
    float *left, *right;
    int frames;
};

class EffectProcessor {
  public:
    virtual ~EffectProcessor() = default;
    virtual void process(EffectBlock block, const EffectValues &values) noexcept = 0;

    virtual float gainReduction() const {
        return 0;
    }

    virtual int latencySamples() const {
        return 0;
    }
};

std::shared_ptr<EffectProcessor> createBuiltInEffect(EffectKind kind, double sampleRate);
} // namespace dl
