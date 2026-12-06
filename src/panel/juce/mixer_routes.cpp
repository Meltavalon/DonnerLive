// SPDX-License-Identifier: AGPL-3.0-only
#include "workbench.hpp"
#include <optional>

namespace studio {
std::vector<std::pair<int, int>> Workbench::mixerRoutes(const MixerStrip &selected) const {
    const auto portsInView = visiblePatchPorts();
    const bool source = selected.port.source;
    std::vector<std::pair<int, int>> routes;
    for (const auto &port : portsInView) {
        if (port.source == source) {
            continue;
        }
        for (int channel = 0; channel < 2; ++channel) {
            if ((selected.channels & (1u << channel)) == 0) {
                continue;
            }
            const int local = (selected.port.id & ~1) + channel;
            const int from = source ? local : port.id;
            const int to = source ? port.id : local;
            if (session.routes.gain[from][to] > 0 || mutedGains.count(from * r::Ports + to) != 0) {
                routes.emplace_back(from, to);
            }
        }
    }
    return routes;
}

void Workbench::mixerWires(Graphics &g, Box bounds, const MixerStrip *selected) {
    fill(g, bounds, 0x111418);
    line(g, bounds.getX(), bounds.getY(), bounds.getRight(), bounds.getY());
    const auto cablePoint = [&](dl::MixerAddress address) -> std::optional<float> {
        for (const auto &positioned : visibleMixerStrips) {
            if (positioned.strip.contains(address)) {
                const float offset = positioned.strip.channels == 3 ? (address.port % 2 ? 5.f : -5.f) : 0.f;
                return positioned.bounds.getCentreX() + offset;
            }
        }
        return {};
    };
    String title = String::fromUTF8("选择通道查看跳线");
    if (selected) {
        const auto routes = mixerRoutes(*selected);
        const auto tint = selected->port.source ? mint : amber;
        const float top = bounds.getY() + 8;
        int hidden = 0;
        for (const auto &[from, to] : routes) {
            const auto x1 = cablePoint({dl::MixerSide::source, from});
            const auto x2 = cablePoint({dl::MixerSide::destination, to});
            if (!x1 || !x2) {
                ++hidden;
                continue;
            }
            const auto colourValue = session.routes.gain[from][to] > 0 ? tint : muted;
            const float depth = jlimit(22.f, 82.f, 18.f + std::abs(*x2 - *x1) * .13f);
            Path cable;
            cable.startNewSubPath(*x1, top);
            cable.cubicTo(*x1, top + depth, *x2, top + depth, *x2, top);
            g.setColour(colour(colourValue));
            g.strokePath(cable, PathStrokeType(1.5f, PathStrokeType::curved, PathStrokeType::rounded));
            const float arrowX = (*x1 + *x2) / 2, arrowY = top + depth * .75f;
            const float direction = *x2 > *x1 ? 1.f : -1.f;
            g.drawLine(arrowX - direction * 4, arrowY - 3, arrowX, arrowY, 1.5f);
            g.drawLine(arrowX - direction * 4, arrowY + 3, arrowX, arrowY, 1.5f);
            g.fillEllipse(*x1 - 3, top - 3, 6, 6);
            g.fillEllipse(*x2 - 3, top - 3, 6, 6);
        }
        title = str(selected->port.name) + String::fromUTF8(selected->port.source ? "   出线 " : "   入线 ") +
                String((int)routes.size());
        if (hidden) {
            title += String::fromUTF8("   ·   ") + String(hidden) + String::fromUTF8(" 条延伸至屏外");
        }
        if (!routes.empty()) {
            button(g,
                   String::fromUTF8("查看跳线"),
                   {bounds.getRight() - 103, bounds.getBottom() - 30, 95, 24},
                   MixerShowRoutes);
        }
    }
    text(g, title, bounds.withY(bounds.getBottom() - 31).withHeight(24).reduced(8, 0), 11, muted);
}

void Workbench::showMixerRoutes(Box anchor) {
    const auto strips = mixerStrips(visiblePatchPorts(), mixer.settings);
    const auto selected = std::find_if(strips.begin(), strips.end(), [&](const MixerStrip &strip) {
        return strip.contains(mixerSelection);
    });
    if (selected == strips.end()) {
        return;
    }
    auto routes = mixerRoutes(*selected);
    PopupMenu menu;
    for (int i = 0; i < (int)routes.size(); ++i) {
        const auto [from, to] = routes[i];
        const auto gain = session.routes.gain[from][to];
        auto label = portLabel(true, from) + String::fromUTF8(" → ") + portLabel(false, to);
        label += gain > 0 ? "    " + number(20 * std::log10(gain)) + " dB" : String::fromUTF8("    静音");
        menu.addItem(i + 1, label);
    }
    auto safe = Component::SafePointer<Workbench>(this);
    menu.showMenuAsync(PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(anchor.toNearestInt())),
                       [safe, routes = std::move(routes)](int choice) {
                           if (safe && choice > 0 && choice <= (int)routes.size()) {
                               const auto [from, to] = routes[choice - 1];
                               safe->execute({{}, Nav, 0});
                               safe->execute({{}, SelectWire, from, to});
                           }
                       });
}
} // namespace studio
