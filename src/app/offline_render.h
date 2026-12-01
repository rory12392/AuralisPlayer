#pragma once

// 離線算圖（AC-26-2）：只有開發建置（AURALIS_DEV_BUILD）才編進主程式。

#include "audio/next_track.h"
#include "audio/playback_engine.h"

#include <auralis/result.h>

#include <QCommandLineOption>
#include <QString>

class QCommandLineParser;

namespace auralis::core {
struct CoreServices;
class ModuleManager;
class ProcessorChainImpl;
} // namespace auralis::core

namespace auralis::app {

/// 結束碼：成功 0；算圖失敗（開不了輸入、處理鏈或升頻外掛出錯、寫檔失敗）1；
/// 選項不對或輸出位置被拒 2。失敗時都不留輸出檔。
constexpr int kRenderFailed = 1;
constexpr int kRenderRejected = 2;

struct OfflineRenderRequest {
    /// 輸入檔（完整路徑，只讀）。
    QString input;
    /// --out 的值（還沒檢查位置）。
    QString output;
    /// --start：從第幾秒開始；--seconds：算幾秒（<= 0 表示到曲尾）。
    double start = 0.0;
    double seconds = 0.0;
    bool overwrite = false;
};

/// --render、--seconds、--start、--overwrite（輸出檔沿用主程式的 --out）。
class OfflineRenderOptions {
public:
    OfflineRenderOptions();
    void addTo(QCommandLineParser& parser) const;
    bool requested(const QCommandLineParser& parser) const;
    /// 讀選項；output 是 --out 的值，相對路徑以 workingDir 為準。不合法時回傳給使用者看的原因。
    Result<OfflineRenderRequest> read(const QCommandLineParser& parser, const QString& output,
                                      const QString& workingDir) const;

private:
    QCommandLineOption m_render;
    QCommandLineOption m_seconds;
    QCommandLineOption m_start;
    QCommandLineOption m_overwrite;
};

struct RenderSummary {
    core::PlaybackEngine::Status status;
    /// 寫出的樣本框數（輸出格式；DSD 是每聲道 32 位元的框）。
    qint64 frames = 0;
};

/// 讓 track 走和播放相同的處理鏈（chain 的處理器 → 轉換器 → 音量；轉換器輸出 DSD 時音量在轉換器
/// 之前），不開輸出裝置，寫成 outputPath（已檢查過的 .wav 或 .dsf）。曲尾照 drain 把濾波器的尾巴
/// 寫完。處理鏈、升頻外掛、寫檔任何一步出錯都回傳 Error，而且不留輸出檔。
/// 執行緒：一般執行緒，會等到算完才回傳。
Result<RenderSummary> renderTrack(core::EngineTrack track, core::ProcessorChainImpl& chain,
                                  int volume, const QString& outputPath);

/// 命令列的 --render：檢查輸出位置、啟動模組（讀資料夾裡的設定：ReplayGain、等化器、升頻開關與
/// 作用中的外掛）、套用記住的音量、算圖，成功時在 stdout 印一行 JSON。回傳結束碼。
/// 執行緒：UI 執行緒（模組在這裡啟動）。
int runOfflineRender(const OfflineRenderRequest& request, core::CoreServices& services,
                     core::ModuleManager& modules, const QString& dataDir,
                     const QString& settingsPath);

} // namespace auralis::app
