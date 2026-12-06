// SPDX-License-Identifier: AGPL-3.0-only
#include "workbench.hpp"

namespace studio {
namespace {
constexpr int VisibleEffects = 4;

String effectTitle(const dl::EffectSlot &slot) {
    if (slot.kind == dl::EffectKind::vst3 && !slot.pluginName.empty()) {
        return String(slot.pluginName);
    }
    return String::fromUTF8(dl::effectName(slot.kind));
}

float parseEffectValue(const String &text, dl::EffectParameter parameter) {
    const auto input = text.toStdString();
    size_t used = 0;
    const float value = std::stof(input, &used);
    if (used != input.size() || !std::isfinite(value) || value < parameter.minimum ||
        value > parameter.maximum) {
        throw std::runtime_error("Effect parameter outside its supported range");
    }
    return value;
}
} // namespace

void Workbench::effectSidebar(Graphics &g, float x, bool enabled) {
    auto &chain = mixer.chain(mixerSelection);
    const int count = (int)chain.slots.size();
    selectedEffect = jlimit(0, jmax(0, count - 1), selectedEffect);
    effectOffset = jlimit(0, jmax(0, count - VisibleEffects), effectOffset);
    text(g, String::fromUTF8("插入效果链"), {x, 320, 122, 29}, 13, ink, true);
    button(g,
           String::fromUTF8("整链旁路"),
           {x + 124, 320, 86, 29},
           ChainBypass,
           0,
           0,
           chain.bypassed,
           enabled && count > 0);
    button(g,
           String::fromUTF8("添加"),
           {x + 217, 320, 81, 29},
           EffectAdd,
           0,
           0,
           false,
           enabled && count < MixerControls::MaxEffectsPerChain,
           2);
    if (count == 0) {
        text(g, String::fromUTF8("点击添加，为此通道插入效果。"), {x, 363, 298, 28}, 12, muted);
        return;
    }
    for (int index = effectOffset; index < jmin(count, effectOffset + VisibleEffects); ++index) {
        const float y = 357 + (index - effectOffset) * 30.f;
        const auto &slot = chain.slots[index];
        button(g,
               String(index + 1) + "  " + effectTitle(slot),
               {x, y, 218, 26},
               EffectSelect,
               index,
               0,
               index == selectedEffect);
        button(g,
               String::fromUTF8("旁路"),
               {x + 224, y, 74, 26},
               EffectBypass,
               index,
               0,
               slot.bypassed,
               enabled);
    }
    button(g, "", {x, 481, 30, 26}, EffectPageStep, -1, 0, false, effectOffset > 0, 4);
    button(
        g, "", {x + 34, 481, 30, 26}, EffectPageStep, 1, 0, false, effectOffset + VisibleEffects < count, 3);
    button(g,
           String::fromUTF8("上移"),
           {x + 92, 481, 61, 26},
           EffectMove,
           -1,
           0,
           false,
           enabled && selectedEffect > 0);
    button(g,
           String::fromUTF8("下移"),
           {x + 158, 481, 61, 26},
           EffectMove,
           1,
           0,
           false,
           enabled && selectedEffect + 1 < count);
    button(g, String::fromUTF8("移除"), {x + 224, 481, 74, 26}, EffectRemove, 0, 0, false, enabled);
    effectParameters(g, x, chain.slots[selectedEffect], enabled);
}

void Workbench::effectParameters(Graphics &g, float x, const dl::EffectSlot &slot, bool enabled) {
    if (slot.kind == dl::EffectKind::vst3) {
        vstDetails(g, x, slot, enabled);
        return;
    }
    const auto &parameters = dl::effectParameters(slot.kind);
    text(g, effectTitle(slot), {x, 516, 150, 24}, 14, ink, true);
    const auto *processor = mixer.processor(slot.id);
    if (processor && slot.kind == dl::EffectKind::compressor) {
        text(g,
             String::fromUTF8("衰减 ") + number(processor->gainReduction()) + " dB",
             {x + 158, 516, 140, 24},
             12,
             mint,
             false,
             Justification::centredRight);
    }
    for (int i = 0; i < (int)parameters.size(); ++i) {
        const auto &parameter = parameters[i];
        const float left = x + (i % 2) * 152.f;
        const float y = 548 + (i / 2) * 41.f;
        text(g, String::fromUTF8(parameter.name), {left, y, 146, 16}, 11, muted);
        button(g,
               number(slot.values[i], 2) + " " + parameter.unit,
               {left, y + 16, 146, 22},
               EffectEditValue,
               i,
               0,
               false,
               enabled);
    }
}

void Workbench::editEffectValue(Hit hit) {
    const auto address = mixerSelection;
    const auto &slot = mixer.chain(address).slots.at(selectedEffect);
    const auto parameter = dl::effectParameters(slot.kind).at(hit.a);
    edit(number(slot.values[hit.a], 2),
         hit.box,
         [this, address, id = slot.id, parameter, index = hit.a](String value) {
             const float parsed = parseEffectValue(value, parameter);
             for (auto &effect : mixer.chain(address).slots) {
                 if (effect.id == id) {
                     effect.values[index] = parsed;
                     mixer.changed();
                     break;
                 }
             }
         });
}

void Workbench::executeEffect(Hit h) {
    auto &chain = mixer.chain(mixerSelection);
    auto &slots = chain.slots;
    switch (h.action) {
    case EffectAdd:
        openEffectMenu(h.box);
        return;
    case EffectSelect:
        selectedEffect = h.a;
        return;
    case EffectPageStep:
        effectOffset += h.a;
        return;
    case EffectEditValue:
        editEffectValue(h);
        return;
    case EffectInsert: {
        dl::EffectSlot slot;
        slot.kind = (dl::EffectKind)h.a;
        slot.values = dl::defaultEffectValues(slot.kind);
        addEffect(std::move(slot));
        return;
    }
    case EffectMove: {
        const int destination = selectedEffect + h.a;
        std::swap(slots.at(selectedEffect), slots.at(destination));
        selectedEffect = destination;
        effectOffset = jlimit(jmax(0, destination - VisibleEffects + 1), destination, effectOffset);
        break;
    }
    case EffectRemove:
        mixer.removeProcessor(slots.at(selectedEffect).id);
        slots.erase(slots.begin() + selectedEffect);
        break;
    case EffectBypass:
        slots.at(h.a).bypassed = !slots.at(h.a).bypassed;
        break;
    case ChainBypass:
        chain.bypassed = !chain.bypassed;
        break;
    default:
        return;
    }
    mixer.changed();
}

void Workbench::addEffect(dl::EffectSlot slot) {
    auto &slots = mixer.chain(mixerSelection).slots;
    if (slots.size() >= MixerControls::MaxEffectsPerChain || !mixerEditable()) {
        return;
    }
    slot.id = Uuid().toString().toStdString();
    slots.push_back(std::move(slot));
    selectedEffect = (int)slots.size() - 1;
    effectOffset = jmax(0, selectedEffect - VisibleEffects + 1);
    mixer.changed();
    repaint();
}
} // namespace studio
