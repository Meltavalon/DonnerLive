// SPDX-License-Identifier: AGPL-3.0-only
#include "effects.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>

namespace dl {
namespace {
constexpr float Pi = 3.14159265358979323846f;

float gainFromDb(float db) {
    return std::pow(10.f, db / 20.f);
}

float timeCoefficient(float milliseconds, float sampleRate) {
    return std::exp(-1000.f / (milliseconds * sampleRate));
}

struct Coefficients {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

    void approach(const Coefficients &target, float amount) {
        b0 += amount * (target.b0 - b0);
        b1 += amount * (target.b1 - b1);
        b2 += amount * (target.b2 - b2);
        a1 += amount * (target.a1 - a1);
        a2 += amount * (target.a2 - a2);
    }
};

struct FilterState {
    float z1 = 0, z2 = 0;

    float process(float input, const Coefficients &c) {
        const float output = input * c.b0 + z1;
        z1 = input * c.b1 - output * c.a1 + z2;
        z2 = input * c.b2 - output * c.a2;
        return output;
    }
};

Coefficients highPass(float frequency, float rate) {
    if (frequency <= 0) {
        return {};
    }
    const float angle = 2 * Pi * std::min(frequency / rate, .45f);
    const float cosine = std::cos(angle);
    const float b0 = (1 + cosine) / 2;
    const float alpha = std::sin(angle) * .70710678f;
    const float scale = 1 / (1 + alpha);
    return {b0 * scale, -2 * b0 * scale, b0 * scale, -2 * cosine * scale, (1 - alpha) * scale};
}

Coefficients bell(float frequency, float db, float q, float rate) {
    if (db == 0) {
        return {};
    }
    const float angle = 2 * Pi * std::min(frequency / rate, .45f);
    const float alpha = std::sin(angle) / (2 * q);
    const float amplitude = gainFromDb(db / 2);
    const float scale = 1 / (1 + alpha / amplitude);
    const float middle = -2 * std::cos(angle) * scale;
    return {(1 + alpha * amplitude) * scale,
            middle,
            (1 - alpha * amplitude) * scale,
            middle,
            (1 - alpha / amplitude) * scale};
}

class Equalizer final : public EffectProcessor {
    float rate_;
    EffectValues previous_{};
    bool initialized_ = false;
    std::array<Coefficients, 4> filters_{}, target_{};
    FilterState left_[4], right_[4];

    void update(const EffectValues &values) {
        target_[0] = highPass(values[0], rate_);
        for (int band = 0; band < 3; ++band) {
            const int index = 1 + band * 3;
            target_[band + 1] = bell(values[index], values[index + 1], values[index + 2], rate_);
        }
        if (!initialized_) {
            filters_ = target_;
            initialized_ = true;
        }
        previous_ = values;
    }

  public:
    explicit Equalizer(float rate) : rate_(rate) {}

    void process(EffectBlock block, const EffectValues &values) noexcept override {
        const bool interpolate = initialized_ && values != previous_;
        if (!initialized_ || interpolate) {
            update(values);
        }
        for (int frame = 0; frame < block.frames; ++frame) {
            const float amount = interpolate ? 1.f / (block.frames - frame) : 0;
            for (size_t band = 0; band < filters_.size(); ++band) {
                if (interpolate) {
                    filters_[band].approach(target_[band], amount);
                }
                block.left[frame] = left_[band].process(block.left[frame], filters_[band]);
                if (block.right) {
                    block.right[frame] = right_[band].process(block.right[frame], filters_[band]);
                }
            }
        }
    }
};

class Dynamics final : public EffectProcessor {
    const float rate_;
    const bool gate_;
    float gain_ = 1;
    float makeup_ = 1;
    int holdRemaining_ = 0;
    std::atomic<float> reduction_{0};

    float gateGain(float level, float threshold, float slope, float floor, int holdSamples) {
        if (level >= threshold) {
            holdRemaining_ = holdSamples;
            return 1;
        }
        if (holdRemaining_ > 0) {
            --holdRemaining_;
            return 1;
        }
        return std::max(floor, std::pow(level / threshold, slope));
    }

  public:
    Dynamics(float rate, bool gate) : rate_(rate), gate_(gate) {}

    void process(EffectBlock block, const EffectValues &values) noexcept override {
        const float threshold = gainFromDb(values[0]);
        const float slope = gate_ ? values[1] - 1 : 1 - 1 / values[1];
        const float floor = gate_ ? gainFromDb(-values[2]) : 0;
        const float attack = timeCoefficient(values[gate_ ? 3 : 2], rate_);
        const float release = timeCoefficient(values[gate_ ? 5 : 3], rate_);
        const float makeup = gate_ ? 1 : gainFromDb(values[4]);
        const float makeupStep = (makeup - makeup_) / block.frames;
        const int holdSamples = gate_ ? (int)(values[4] * rate_ / 1000) : 0;
        for (int frame = 0; frame < block.frames; ++frame) {
            float peak = std::abs(block.left[frame]);
            if (block.right) {
                peak = std::max(peak, std::abs(block.right[frame]));
            }
            const float target = gate_              ? gateGain(peak, threshold, slope, floor, holdSamples)
                                 : peak > threshold ? std::pow(threshold / peak, slope)
                                                    : 1;
            const float coefficient = (gate_ ? target > gain_ : target < gain_) ? attack : release;
            gain_ = target + coefficient * (gain_ - target);
            makeup_ += makeupStep;
            block.left[frame] *= gain_ * makeup_;
            if (block.right) {
                block.right[frame] *= gain_ * makeup_;
            }
        }
        makeup_ = makeup;
        reduction_.store(-20 * std::log10(std::max(gain_, 1e-6f)), std::memory_order_relaxed);
    }

    float gainReduction() const override {
        return reduction_.load(std::memory_order_relaxed);
    }
};
} // namespace

const char *effectName(EffectKind kind) {
    switch (kind) {
    case EffectKind::equalizer:
        return "参数 EQ";
    case EffectKind::compressor:
        return "压缩器";
    case EffectKind::gate:
        return "扩展门";
    case EffectKind::vst3:
        return "VST3";
    }
    return "";
}

const std::vector<EffectParameter> &effectParameters(EffectKind kind) {
    static const std::vector<EffectParameter> equalizer{{"高通（0 关闭）", "Hz", 0, 500, 0},
                                                        {"低段频率", "Hz", 20, 20000, 120},
                                                        {"低段增益", "dB", -18, 18, 0},
                                                        {"低段 Q", "", .1f, 12, .7f},
                                                        {"中段频率", "Hz", 20, 20000, 1000},
                                                        {"中段增益", "dB", -18, 18, 0},
                                                        {"中段 Q", "", .1f, 12, 1},
                                                        {"高段频率", "Hz", 20, 20000, 6500},
                                                        {"高段增益", "dB", -18, 18, 0},
                                                        {"高段 Q", "", .1f, 12, .7f}};
    static const std::vector<EffectParameter> compressor{{"阈值", "dBFS", -60, 0, -18},
                                                         {"比率", ": 1", 1, 20, 3},
                                                         {"启动", "ms", .1f, 200, 10},
                                                         {"释放", "ms", 5, 2000, 120},
                                                         {"补偿增益", "dB", 0, 24, 0}};
    static const std::vector<EffectParameter> gate{{"阈值", "dBFS", -90, 0, -50},
                                                   {"扩展比率", ": 1", 1.1f, 20, 3},
                                                   {"最大衰减", "dB", 0, 96, 30},
                                                   {"启动", "ms", .1f, 200, 5},
                                                   {"保持", "ms", 0, 2000, 60},
                                                   {"释放", "ms", 5, 2000, 160}};
    static const std::vector<EffectParameter> none;
    switch (kind) {
    case EffectKind::equalizer:
        return equalizer;
    case EffectKind::compressor:
        return compressor;
    case EffectKind::gate:
        return gate;
    case EffectKind::vst3:
        return none;
    }
    return none;
}

EffectValues defaultEffectValues(EffectKind kind) {
    EffectValues values{};
    const auto &parameters = effectParameters(kind);
    for (size_t index = 0; index < parameters.size(); ++index) {
        values[index] = parameters[index].initial;
    }
    return values;
}

std::shared_ptr<EffectProcessor> createBuiltInEffect(EffectKind kind, double sampleRate) {
    if (kind == EffectKind::equalizer) {
        return std::make_shared<Equalizer>((float)sampleRate);
    }
    return std::make_shared<Dynamics>((float)sampleRate, kind == EffectKind::gate);
}
} // namespace dl
