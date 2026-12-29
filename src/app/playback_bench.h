#pragma once

// 播放負載量測（AC-32-7）：只有開發建置（AURALIS_DEV_BUILD）才編進主程式。

#include <QString>

class QQuickWindow;

namespace auralis::core {
struct CoreServices;
}

namespace auralis::app {

struct GuiOptions;

/// --bench-playback <秒> --out <json> --data-dir <資料夾> <檔案>
struct PlaybackBenchOptions {
    /// 要連續播放幾秒；0 表示不量。
    int seconds = 0;
    /// 播放的檔案（完整路徑，只讀）與結果的 JSON。
    QString file;
    QString out;
    /// 量的時候開著全螢幕頁（視覺化畫面在那裡）。
    bool fullscreen = false;
};

/// 照設定檔的輸出與低干擾設定播放 options.playbackBench.file，每秒讀一次快照，播滿秒數就停止、
/// 寫 JSON、結束事件迴圈。結束碼 0；播放出錯、提早停止、視窗被關掉時 1，原因在 JSON 的 errors。
/// 設定檔沒有選輸出或那個輸出不在時不播放、結束碼 1：不能悄悄改用預設裝置。
/// 在模組啟動、輸出還原之後，進入事件迴圈之前呼叫；只能在 UI 執行緒呼叫。
void startPlaybackBench(QQuickWindow* window, core::CoreServices& services,
                        const GuiOptions& options, const QString& settingsPath);

} // namespace auralis::app
