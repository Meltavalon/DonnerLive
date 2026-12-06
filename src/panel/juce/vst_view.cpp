// SPDX-License-Identifier: AGPL-3.0-only
#include "workbench.hpp"

namespace studio {
void Workbench::vstToolbar(Graphics &g, float sidebar) {
    auto &catalog = mixer.catalog();
    const bool ready = !catalog.scanning();
    const bool hasFailures = ready && catalog.failureDetails().isNotEmpty();
    text(g, catalog.status(), {sidebar, 89, 330, 26}, 12, muted);
    button(g, String::fromUTF8("扫描 VST3"), {sidebar, 137, 102, 32}, ScanVst, 0, 0, false, ready);
    button(
        g, String::fromUTF8("添加目录"), {sidebar + 110, 137, 100, 32}, AddVstDirectory, 0, 0, false, ready);
    button(g,
           String::fromUTF8("扫描详情"),
           {sidebar + 218, 137, 112, 32},
           VstScanDetails,
           0,
           0,
           false,
           hasFailures);
}

void Workbench::openEffectMenu(Box anchor) {
    static constexpr int FirstPlugin = 100;
    auto plugins = mixer.catalog().plugins();
    PopupMenu effects, vst;
    for (auto kind : {dl::EffectKind::equalizer, dl::EffectKind::compressor, dl::EffectKind::gate}) {
        effects.addItem(1 + (int)kind, String::fromUTF8(dl::effectName(kind)));
    }
    for (int i = 0; i < (int)plugins.size(); ++i) {
        const auto &plugin = plugins[i];
        const auto label = plugin.manufacturerName.isEmpty()
                               ? plugin.name
                               : plugin.name + String::fromUTF8(" · ") + plugin.manufacturerName;
        vst.addItem(FirstPlugin + i, label);
    }
    effects.addSeparator();
    effects.addSubMenu("VST3", vst, !plugins.empty());
    const auto address = mixerSelection;
    auto safe = Component::SafePointer<Workbench>(this);
    effects.showMenuAsync(PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(anchor.toNearestInt())),
                          [safe, address, plugins = std::move(plugins)](int choice) {
                              if (!safe || choice == 0 || safe->page != 4 ||
                                  safe->mixerSelection.side != address.side ||
                                  safe->mixerSelection.port != address.port) {
                                  return;
                              }
                              if (choice < FirstPlugin) {
                                  safe->execute({{}, EffectInsert, choice - 1});
                                  return;
                              }
                              safe->guard([&] {
                                  const auto &plugin = plugins.at(choice - FirstPlugin);
                                  dl::EffectSlot slot;
                                  slot.kind = dl::EffectKind::vst3;
                                  slot.pluginName = plugin.name.toStdString();
                                  slot.pluginDescription = plugin.createXml()->toString().toStdString();
                                  safe->addEffect(std::move(slot));
                              });
                          });
}

void Workbench::vstDetails(Graphics &g, float x, const dl::EffectSlot &slot, bool enabled) {
    auto &chain = mixer.chain(mixerSelection);
    auto *processor = mixer.processor(slot.id);
    const auto error = mixer.pluginError(slot);
    const int sampleRate = mixer.audio().format().sampleRate;
    const int samples = processor && !slot.bypassed && !chain.bypassed ? processor->latencySamples() : 0;
    text(g, slot.pluginName.empty() ? "VST3" : String(slot.pluginName), {x, 516, 298, 24}, 14, ink, true);
    if (error.isNotEmpty()) {
        text(g, error, {x, 548, 298, 24}, 12, amber);
        button(g, String::fromUTF8("重试此插件"), {x, 579, 145, 31}, VstRecover, 0, 0, false, enabled);
    } else {
        auto latency =
            sampleRate > 0 ? number(1000.f * samples / sampleRate, 2) + " ms" : String::fromUTF8("—");
        text(g,
             String::fromUTF8("额外延迟 ") + latency + "  /  " + String(samples) + String::fromUTF8(" 采样"),
             {x, 548, 298, 24},
             12,
             muted);
        button(g,
               String::fromUTF8("打开插件窗口"),
               {x, 579, 145, 31},
               VstEditor,
               0,
               0,
               false,
               enabled && sampleRate > 0);
        button(g,
               String::fromUTF8("保存插件状态"),
               {x + 153, 579, 145, 31},
               VstSave,
               0,
               0,
               false,
               enabled && processor);
    }
    if (mixer.saveError.isNotEmpty()) {
        text(g, mixer.saveError, {x, 623, 298, 24}, 12, amber);
    }
}

void Workbench::executeVst(Hit hit) {
    auto &catalog = mixer.catalog();
    if (hit.action == ScanVst) {
        catalog.scan(hit.a != 0);
        return;
    }
    if (hit.action == AddVstDirectory) {
        vstDirectoryChooser = std::make_unique<FileChooser>(String::fromUTF8("选择 VST3 插件目录"));
        auto safe = Component::SafePointer<Workbench>(this);
        vstDirectoryChooser->launchAsync(FileBrowserComponent::openMode |
                                             FileBrowserComponent::canSelectDirectories,
                                         [safe](const FileChooser &chooser) {
                                             if (safe) {
                                                 safe->mixer.catalog().addDirectory(chooser.getResult());
                                                 safe->repaint();
                                             }
                                         });
        return;
    }
    if (hit.action == VstScanDetails) {
        auto safe = Component::SafePointer<Workbench>(this);
        AlertWindow::showOkCancelBox(MessageBoxIconType::WarningIcon,
                                     String::fromUTF8("VST3 扫描详情"),
                                     catalog.failureDetails(),
                                     String::fromUTF8("重试失败项"),
                                     String::fromUTF8("关闭"),
                                     this,
                                     ModalCallbackFunction::create([safe](int choice) {
                                         if (choice && safe) {
                                             safe->execute({{}, ScanVst, 1});
                                         }
                                     }));
        return;
    }
    auto &slot = mixer.chain(mixerSelection).slots.at(selectedEffect);
    if (hit.action == VstEditor) {
        mixer.showPluginEditor(slot, mixer.settings.pair(mixerSelection).stereo ? 2 : 1);
    } else if (hit.action == VstSave) {
        mixer.savePlugin(slot.id);
    } else if (hit.action == VstRecover) {
        mixer.recoverPlugin(slot);
    }
}
} // namespace studio
