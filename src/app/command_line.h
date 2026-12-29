#pragma once

#include "gui.h"
#ifdef AURALIS_DEV_BUILD
#include "offline_render.h"
#endif

#include <auralis/result.h>

#include <QString>
#include <QStringList>

#include <optional>

namespace auralis::app {

/// 檢查過的命令列。
struct CommandLine {
    /// --data-dir 的值（沒有時為空）。
    QString dataDir;
    bool selfCheck = false;
    /// 以下四個都要搭配 --self-check；soakSeconds 是 0 表示沒有 --soak。
    bool probeOutput = false;
    int soakSeconds = 0;
    bool soakDsd = false;
    bool soakFullscreen = false;
    /// 主視窗的選項與要播放的路徑；執行時才有的指標（執行個體、結果的位置）由呼叫端填。
    GuiOptions gui;
#ifdef AURALIS_DEV_BUILD
    std::optional<OfflineRenderRequest> render;
#endif

    /// 一次性的測試模式（自我檢查、截圖、離線算圖、播放負載量測）：做完就結束，不參與單一執行個體，
    /// 也不能跳出要人按的訊息框。
    bool oneShot() const;
    /// 播放時套用低干擾的各項設定：一般啟動與播放負載量測（量的就是這些設定有沒有用）。
    bool followsPlayback() const;
};

/// 解析並檢查命令列。arguments 的第一個是程式本身；相對路徑以 workingDir 為準。
/// 選項的組合或值不對時回傳給使用者看的原因（結束碼 2）；--help、--version 與不認得的選項由
/// QCommandLineParser 直接處理並結束程式。
Result<CommandLine> parseCommandLine(const QStringList& arguments, const QString& workingDir);

} // namespace auralis::app
