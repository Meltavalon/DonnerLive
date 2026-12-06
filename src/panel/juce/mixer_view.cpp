// SPDX-License-Identifier: AGPL-3.0-only
#include "workbench.hpp"

namespace studio {
namespace {
constexpr float StripWidth = 91.f, InspectorWidth = 330.f;

dl::MixerAddress channelAddress(int key) {
    return {key < r::Ports ? dl::MixerSide::source : dl::MixerSide::destination, key % r::Ports};
}

float faderPosition(float decibels) {
    return (decibels - dl::MinimumFaderDb) / (dl::MaximumFaderDb - dl::MinimumFaderDb);
}

String stripName(const MixerStrip &strip) {
    return str(strip.port.name) + (strip.channels == 3 ? String::fromUTF8(" · 立体声") : String{});
}

String stripRole(const MixerStrip &strip) {
    const int row = strip.port.row;
    if (row == 1 || row == 2) {
        const int channel = strip.port.id - (row == 2 ? r::HostSource : 0) + 1;
        auto role = String::fromUTF8(row == 1 ? "送入 DAW " : "DAW 返回 ") + String(channel);
        if (strip.channels == 3) {
            role += "/" + String(channel + 1);
        }
        return role;
    }
    return str(strip.port.group);
}

String insertName(const dl::EffectSlot &slot) {
    return slot.pluginName.empty() ? String::fromUTF8(dl::effectName(slot.kind)) : String(slot.pluginName);
}

struct StripColour {
    const char *name;
    unsigned value;
};

constexpr StripColour StripColours[] = {{"默认颜色", 0},
                                        {"薄荷绿", mint},
                                        {"浅蓝", blue},
                                        {"琥珀", amber},
                                        {"珊瑚红", 0xefa396},
                                        {"薰衣草", 0xc6aff3},
                                        {"青绿", 0x82d8de}};
} // namespace

const StripStyle &Workbench::stripStyle(const MixerStrip &strip) const {
    static const StripStyle defaults;
    const auto style = mixer.stripStyles.find(stripKey(strip.address(), strip.linked));
    return style == mixer.stripStyles.end() ? defaults : style->second;
}

bool Workbench::mixerEditable() const {
    const auto state = engineState ? engineState() : dl::EngineService::State::stopped;
    return state != dl::EngineService::State::starting && state != dl::EngineService::State::stopping &&
           (!session.online || session.enginePid == GetCurrentProcessId()) && mixer.loadError.isEmpty();
}

void Workbench::selectMixerStrip(dl::MixerAddress address, bool extend) {
    const auto key = stripKey(address, mixer.settings.pair(address).stereo);
    if (!extend) {
        selectedMixerStrips.clear();
    } else if (selectedMixerStrips.erase(key) != 0) {
        if (mixerSelection.side == address.side && mixerSelection.port >= 0 &&
            stripKey(mixerSelection, mixer.settings.pair(mixerSelection).stereo) == key) {
            mixerSelection.port = -1;
            for (const auto &strip : mixerStrips(visiblePatchPorts(), mixer.settings)) {
                if (selectedMixerStrips.count(stripKey(strip.address(), strip.linked))) {
                    mixerSelection = strip.address();
                    selectedEffect = effectOffset = 0;
                    break;
                }
            }
        }
        return;
    }
    selectedMixerStrips.insert(key);
    if (mixerSelection.side != address.side || mixerSelection.port != address.port) {
        selectedEffect = effectOffset = 0;
        editor.reset();
        mixerSelection = address;
    }
}

void Workbench::executeMixer(Hit hit) {
    switch (hit.action) {
    case OpenMixer:
        page = 4;
        wireAnchor = -1;
        focusedHit = -1;
        selectMixerStrip({hit.b ? dl::MixerSide::source : dl::MixerSide::destination, hit.a});
        revealMixerSelection = true;
        return;
    case MixerPageStep:
        mixerOffset = jmax(0, mixerOffset + hit.a);
        return;
    case MixerOrganize:
        showMixerOrganization(hit.box, mixerSelection);
        return;
    case MixerShowRoutes:
        showMixerRoutes(hit.box);
        return;
    case MixerCloseEffects:
        mixerInspector = false;
        editor.reset();
        revealMixerSelection = true;
        return;
    default:
        break;
    }
    const auto address = channelAddress(hit.a);
    selectMixerStrip(address);
    auto &pair = mixer.settings.pair(address);
    if (hit.action == MixerOpenEffects) {
        mixerInspector = true;
        revealMixerSelection = true;
        if (hit.b >= 0) {
            selectedEffect = effectOffset = hit.b;
        }
    } else if (hit.action == MixerLink) {
        pair.stereo = !pair.stereo;
        selectMixerStrip(address);
        selectedEffect = effectOffset = 0;
        revealMixerSelection = true;
        mixer.changed();
    } else if (hit.action == MixerMute) {
        auto &fader = pair.fader(address.port);
        fader.muted = !fader.muted;
        mixer.changed();
    } else if (hit.action == MixerFader) {
        edit(
            number(pair.fader(address.port).decibels), hit.box.withHeight(28), [this, address](String value) {
                const auto input = value.toStdString();
                size_t used = 0;
                const auto db = std::stof(input, &used);
                if (used != input.size() || !std::isfinite(db) || db < dl::MinimumFaderDb ||
                    db > dl::MaximumFaderDb) {
                    throw std::runtime_error("Enter a fader level between -60 and +6 dB");
                }
                mixer.settings.pair(address).fader(address.port).decibels = db;
                mixer.changed();
            });
    }
}

void Workbench::dragMixerFader(float y) {
    const auto address = channelAddress(draggedFader);
    selectMixerStrip(address);
    const float position =
        jlimit(0.f, 1.f, (draggedFaderTrack.getBottom() - y) / draggedFaderTrack.getHeight());
    const float db = dl::MinimumFaderDb + position * (dl::MaximumFaderDb - dl::MinimumFaderDb);
    mixer.settings.pair(address).fader(address.port).decibels =
        std::abs(db) < .5f ? 0.f : std::round(db * 10) / 10;
    guard([&] { mixer.changed(false); });
    repaint();
}

void Workbench::showMixerOrganization(Box anchor, dl::MixerAddress address) {
    if (address.port < 0 || !mixerEditable()) {
        return;
    }
    const int key = stripKey(address, mixer.settings.pair(address).stereo);
    if (selectedMixerStrips.count(key) == 0) {
        selectMixerStrip(address);
        repaint();
    }
    const auto keys = selectedMixerStrips;
    const auto style = mixer.stripStyles.find(key);
    const auto currentDock = style == mixer.stripStyles.end() ? MixerDock::centre : style->second.dock;
    static constexpr int NewGroup = 4, ClearGroup = 5, FirstColour = 10, FirstGroup = 100;
    PopupMenu menu, colours, groups;
    menu.addItem(1, String::fromUTF8("固定到左侧"), true, currentDock == MixerDock::left);
    menu.addItem(2, String::fromUTF8("放回中间"), true, currentDock == MixerDock::centre);
    menu.addItem(3, String::fromUTF8("固定到右侧"), true, currentDock == MixerDock::right);
    for (int i = 0; i < (int)std::size(StripColours); ++i) {
        const auto entry = StripColours[i];
        colours.addItem(PopupMenu::Item(String::fromUTF8(entry.name))
                            .setID(FirstColour + i)
                            .setColour(colour(entry.value ? entry.value : ink)));
    }
    menu.addSubMenu(String::fromUTF8("颜色"), colours);
    groups.addItem(NewGroup, String::fromUTF8("新建分组…"));
    groups.addItem(ClearGroup, String::fromUTF8("移出分组"));
    std::set<std::wstring> names;
    for (const auto &[unused, saved] : mixer.stripStyles) {
        if (!saved.group.empty()) {
            names.insert(saved.group);
        }
    }
    std::vector<std::wstring> groupNames(names.begin(), names.end());
    for (int i = 0; i < (int)groupNames.size(); ++i) {
        groups.addItem(FirstGroup + i, str(groupNames[i]));
    }
    menu.addSubMenu(String::fromUTF8("分组"), groups);
    auto safe = Component::SafePointer<Workbench>(this);
    menu.showMenuAsync(
        PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(anchor.toNearestInt())),
        [safe, keys, groupNames = std::move(groupNames), anchor](int choice) {
            if (!safe || !safe->mixerEditable() || choice == 0) {
                return;
            }
            auto apply = [safe, keys](const auto &update) {
                if (safe && safe->mixerEditable()) {
                    safe->guard([&] {
                        for (const int selected : keys) {
                            update(safe->mixer.stripStyles[selected]);
                        }
                        safe->revealMixerSelection = true;
                        safe->mixer.saveStripLayout();
                    });
                    safe->repaint();
                }
            };
            if (choice == NewGroup) {
                safe->edit({}, {anchor.getX(), anchor.getBottom() + 4, 180, 30}, [apply](String name) {
                    const auto group = name.trim().substring(0, 32);
                    if (group.isNotEmpty()) {
                        apply([&](StripStyle &style) { style.group = group.toWideCharPointer(); });
                    }
                });
            } else if (choice >= FirstGroup) {
                apply([&](StripStyle &style) { style.group = groupNames.at(choice - FirstGroup); });
            } else if (choice >= FirstColour) {
                apply([&](StripStyle &style) { style.tint = StripColours[choice - FirstColour].value; });
            } else if (choice == ClearGroup) {
                apply([](StripStyle &style) { style.group.clear(); });
            } else {
                apply([&](StripStyle &style) { style.dock = (MixerDock)(choice - 1); });
            }
        });
}

void Workbench::layoutMixerStrips(Graphics &g, const std::vector<MixerStrip> &strips, Box bounds) {
    std::array<std::vector<MixerStrip>, 3> docks;
    for (const auto &strip : strips) {
        docks[(int)stripStyle(strip).dock].push_back(strip);
    }
    for (auto &dock : docks) {
        clusterMixerGroups(dock, mixer.stripStyles);
    }
    auto &[left, middle, right] = docks;
    const int capacity = (int)(bounds.getWidth() / StripWidth);
    int leftCount = (int)left.size(), rightCount = (int)right.size();
    if ((int)strips.size() > capacity) {
        leftCount = jmin(leftCount, (capacity - 1) / 2);
        rightCount = jmin(rightCount, capacity - 1 - leftCount);
        leftCount = jmin((int)left.size(), capacity - 1 - rightCount);
    }
    middle.insert(middle.begin(), left.begin() + leftCount, left.end());
    middle.insert(middle.end(), right.begin() + rightCount, right.end());
    const int middleCapacity = capacity - leftCount - rightCount;
    const int lastOffset = jmax(0, (int)middle.size() - middleCapacity);
    if (revealMixerSelection) {
        const auto selected = std::find_if(middle.begin(), middle.end(), [&](const MixerStrip &strip) {
            return strip.contains(mixerSelection);
        });
        if (selected != middle.end()) {
            const int index = (int)std::distance(middle.begin(), selected);
            mixerOffset = jlimit(index - middleCapacity + 1, index, mixerOffset);
        }
        revealMixerSelection = false;
    }
    mixerOffset = jlimit(0, lastOffset, mixerOffset);
    visibleMixerStrips.clear();
    const auto add = [&](const MixerStrip &strip, float x) {
        visibleMixerStrips.push_back({strip, {x, bounds.getY(), StripWidth - 3, bounds.getHeight()}});
    };
    for (int i = 0; i < leftCount; ++i) {
        add(left[i], bounds.getX() + i * StripWidth);
    }
    for (int i = 0; i < jmin(middleCapacity, (int)middle.size() - mixerOffset); ++i) {
        add(middle[mixerOffset + i], bounds.getX() + (leftCount + i) * StripWidth);
    }
    for (int i = 0; i < rightCount; ++i) {
        add(right[i], bounds.getRight() - (rightCount - i) * StripWidth);
    }
    const auto y = bounds.getY() - 34;
    button(g, "", {441, y, 29, 26}, MixerPageStep, -middleCapacity, 0, false, mixerOffset > 0, 4);
    button(g, "", {475, y, 29, 26}, MixerPageStep, middleCapacity, 0, false, mixerOffset < lastOffset, 3);
}

void Workbench::mixerStrip(Graphics &g, const PositionedStrip &positioned, bool enabled) {
    const auto &strip = positioned.strip;
    const auto bounds = positioned.bounds;
    const auto address = strip.address();
    const int key = stripKey(address, false);
    const auto &style = stripStyle(strip);
    const auto accent = style.tint ? style.tint : strip.port.tint;
    const bool selected = strip.contains(mixerSelection);
    const bool marked = selectedMixerStrips.count(stripKey(address, strip.linked)) != 0;
    const auto &fader = mixer.settings.pair(address).fader(address.port);
    const float x = bounds.getX(), y = bounds.getY(), bottom = bounds.getBottom();
    fill(g, bounds, selected || marked ? card : surface, 3);
    hit(bounds, MixerStripSelect, key, 0, true, stripName(strip));
    fill(g, bounds.withHeight(4), accent, 2);
    if (selected || marked) {
        outline(g, bounds, selected ? accent : muted, 3);
    }
    button(g, str(strip.port.name), {x + 4, y + 8, 80, 26}, MixerStripSelect, key, 0, selected);
    const auto subtitle = style.group.empty() ? stripRole(strip) : str(style.group);
    text(g, subtitle, {x + 6, y + 36, 76, 17}, 10, accent, false, Justification::centred);

    const auto &slots = fader.effects.slots;
    for (int index = 0; index < 3; ++index) {
        const Box slot{x + 6, y + 58 + index * 22, 76, 19};
        const bool populated = index < (int)slots.size();
        fill(g, slot, populated ? 0x343b44 : bg, 3);
        if (populated) {
            text(g,
                 insertName(slots[index]),
                 slot.reduced(4, 0),
                 10,
                 slots[index].bypassed || fader.effects.bypassed ? muted : ink);
        } else {
            line(g, slot.getX() + 6, slot.getCentreY(), slot.getX() + 13, slot.getCentreY(), border);
        }
        hit(slot,
            MixerOpenEffects,
            key,
            populated ? index : -1,
            true,
            populated ? insertName(slots[index]) : String::fromUTF8("打开效果链"));
    }
    const int count = (int)slots.size();
    button(g,
           count > 3 ? "FX +" + String(count - 3) : "FX",
           {x + 6, y + 127, 76, 24},
           MixerOpenEffects,
           key,
           -1,
           selected && mixerInspector);

    const Box body{x + 8, y + 169, 72, bottom - y - 233};
    const float travel = body.getHeight();
    auto positionY = [&](float db) { return body.getBottom() - travel * faderPosition(db); };
    const float zero = positionY(0);
    const float handle = positionY(fader.decibels);
    line(g, x + 20, body.getY(), x + 20, body.getBottom(), bg, 5);
    for (const int db : {6, 0, -12, -24, -36, -48, -60}) {
        const float tick = positionY((float)db);
        line(g, x + 35, tick, x + 41, tick, db == 0 ? ink : border);
        text(g, String(db), {x + 43, tick - 7, 20, 14}, 9, db == 0 ? ink : muted);
    }
    const auto *meter = strip.port.source ? sources : targets;
    int lane = 0;
    for (int channel = 0; channel < 2; ++channel) {
        if ((strip.channels & (1u << channel)) == 0) {
            continue;
        }
        const Box bar{x + 65 + lane++ * 8.f, body.getY(), 6, travel};
        const auto &level = meter[(address.port & ~1) + channel];
        fill(g, bar, bg, 2);
        fill(g, bar.withTop(positionY(jlimit(dl::MinimumFaderDb, dl::MaximumFaderDb, level.db))), accent, 2);
    }
    line(g, x + 10, zero, x + 30, zero, border);
    fill(g, {x + 8, handle - 9, 24, 18}, enabled ? ink : muted, 3);
    line(g, x + 11, handle, x + 29, handle, bg);
    hit({x + 4, body.getY(), 32, travel}, MixerFader, key, 0, enabled, String::fromUTF8("拖动通道推子"));
    text(g,
         number(fader.decibels) + " dB",
         {x + 6, bottom - 53, 76, 19},
         11,
         ink,
         false,
         Justification::centred);
    button(
        g, String::fromUTF8("静音"), {x + 6, bottom - 30, 76, 23}, MixerMute, key, 0, fader.muted, enabled);
}

void Workbench::mixerEffectInspector(Graphics &g, float x, const MixerStrip &strip, bool editable) {
    fill(g, {x, 184, InspectorWidth, (float)getHeight() - 228}, surface, 5);
    const auto address = strip.address();
    text(g, stripName(strip), {x + 16, 203, 216, 32}, 16, ink, true);
    button(g, String::fromUTF8("收起"), {x + 246, 204, 68, 28}, MixerCloseEffects);
    text(g, stripRole(strip), {x + 16, 244, 130, 30}, 12, muted);
    button(g,
           String::fromUTF8(strip.linked ? "拆分为单声道" : "合为立体声"),
           {x + 166, 244, 148, 30},
           MixerLink,
           stripKey(address, false),
           0,
           false,
           editable);
    if (!editable) {
        const bool externalEngine = session.online && session.enginePid != GetCurrentProcessId();
        const auto reason = mixer.loadError.isNotEmpty() ? mixer.loadError
                            : externalEngine             ? String::fromUTF8("外部引擎运行中 · 显示本地配置")
                                                         : String::fromUTF8("等待引擎完成启动或停止");
        text(g, reason, {x + 16, 282, 298, 28}, 12, amber);
    }
    effectSidebar(g, x + 16, editable);
}

void Workbench::effectsPage(Graphics &g) {
    const float width = (float)getWidth(), height = (float)getHeight();
    const bool editable = mixerEditable();
    const auto strips = mixerStrips(visiblePatchPorts(), mixer.settings);
    const auto selected = std::find_if(strips.begin(), strips.end(), [&](const MixerStrip &strip) {
        return strip.contains(mixerSelection);
    });
    const bool hasSelection = selected != strips.end();
    if (!hasSelection) {
        mixerSelection.port = -1;
        mixerInspector = false;
        selectedMixerStrips.clear();
    }
    const auto inspectorX = width - InspectorWidth - 24;
    const auto stripRight = mixerInspector ? inspectorX - 12 : width - 24;
    const auto stripBottom = height - 163;
    const Box stripsArea{24, 181, stripRight - 24, stripBottom - 181};
    text(g, String::fromUTF8("调音台"), {24, 84, 125, 34}, 23, ink, true);
    int dawInputs = 0, dawReturns = 0;
    for (const auto &strip : strips) {
        const int channels = strip.channels == 3 ? 2 : 1;
        dawInputs += strip.port.row == 1 ? channels : 0;
        dawReturns += strip.port.row == 2 ? channels : 0;
    }
    const auto count = "DAW " + String(dawInputs) + String::fromUTF8(" 入 / ") + String(dawReturns) +
                       String::fromUTF8(" 返回");
    text(g, count, {152, 89, 240, 26}, 12, muted);
    vstToolbar(g, inspectorX);
    button(g,
           String::fromUTF8("整理通道"),
           {24, 137, 100, 30},
           MixerOrganize,
           0,
           0,
           false,
           hasSelection && editable);
    text(g, String::fromUTF8("右键整理 · Ctrl 多选 · 滚轮横移"), {138, 139, 302, 26}, 11, muted);
    layoutMixerStrips(g, strips, stripsArea);
    for (const auto &strip : visibleMixerStrips) {
        mixerStrip(g, strip, editable);
    }
    mixerWires(g,
               {24, stripBottom, stripRight - 24, height - 38 - stripBottom},
               hasSelection ? &*selected : nullptr);
    if (mixerInspector) {
        mixerEffectInspector(g, inspectorX, *selected, editable);
    }
}
} // namespace studio
