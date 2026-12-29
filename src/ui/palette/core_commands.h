#pragma once

namespace auralis {
class Navigator;
class Notifier;
} // namespace auralis

namespace auralis::core {
class UiRegistryImpl;
}

namespace auralis::ui {

class LibraryController;
class OutputController;
class ThemeController;

/// 核心登記到指令面板的指令（畫面規格 S-23「指令」）：「輸出裝置…」（第二層是輸出面板的裝置清單）、
/// 「外觀：深色／淺色／跟隨系統」、「重新掃描音樂庫」、「開啟設定：<分區名>」（和設定頁同一份分區清單，
/// 模組之後才登記的分區也會補上）。全部呼叫既有的控制器。
/// 主程式在控制器都建好之後呼叫一次；output、library、theme 要活到不再執行指令為止，
/// notifier 用來說明切換輸出失敗的原因（面板已經關閉，看不到裝置列上的說明）。
void registerCoreCommands(core::UiRegistryImpl& registry, Navigator& navigator, Notifier& notifier,
                          OutputController& output, LibraryController& library,
                          ThemeController& theme);

} // namespace auralis::ui
