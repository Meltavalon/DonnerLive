// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "model.hpp"
#include "../../engine/mixer.hpp"
#include <map>

namespace studio {
enum class MixerDock { left, centre, right };

struct StripStyle {
    MixerDock dock = MixerDock::centre;
    std::wstring group;
    unsigned tint = 0;
};

struct MixerStrip {
    Port port;
    unsigned channels = 0;
    bool linked = false;

    dl::MixerAddress address() const {
        return {port.source ? dl::MixerSide::source : dl::MixerSide::destination, port.id};
    }

    bool contains(dl::MixerAddress channel) const {
        return channel.port >= 0 && address().side == channel.side && port.id / 2 == channel.port / 2 &&
               (channels & (1u << (channel.port % 2))) != 0;
    }
};

inline int stripKey(dl::MixerAddress address, bool linked) {
    const int port = linked ? address.port & ~1 : address.port;
    return port + (address.side == dl::MixerSide::source ? 0 : dl::v2::Ports) +
           (linked ? 2 * dl::v2::Ports : 0);
}

inline std::vector<MixerStrip> mixerStrips(const std::vector<Port> &ports, dl::MixerSettings &settings) {
    std::vector<MixerStrip> strips;
    for (const int row : {0, 2, 1, 3}) {
        for (const auto &port : ports) {
            if (port.row != row) {
                continue;
            }
            MixerStrip strip{port, 1u << (port.id % 2)};
            strip.linked = settings.pair(strip.address()).stereo;
            if (strip.linked && !strips.empty() && strips.back().port.row == row &&
                strips.back().port.id / 2 == port.id / 2) {
                strips.back().channels |= strip.channels;
            } else {
                strips.push_back(std::move(strip));
            }
        }
    }
    return strips;
}

inline void clusterMixerGroups(std::vector<MixerStrip> &strips, const std::map<int, StripStyle> &styles) {
    if (styles.empty()) {
        return;
    }
    auto groupOf = [&](const MixerStrip &strip) -> std::wstring {
        const auto style = styles.find(stripKey(strip.address(), strip.linked));
        return style == styles.end() ? std::wstring{} : style->second.group;
    };
    std::map<std::wstring, int> groups;
    std::map<int, int> order;
    for (int i = 0; i < (int)strips.size(); ++i) {
        const auto group = groupOf(strips[i]);
        order[stripKey(strips[i].address(), strips[i].linked)] =
            group.empty() ? i : groups.try_emplace(group, i).first->second;
    }
    std::stable_sort(strips.begin(), strips.end(), [&](const MixerStrip &a, const MixerStrip &b) {
        return order.at(stripKey(a.address(), a.linked)) < order.at(stripKey(b.address(), b.linked));
    });
}
} // namespace studio
