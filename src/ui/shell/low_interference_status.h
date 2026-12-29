#pragma once

#include <auralis/playback_snapshot.h>

#include <QString>
#include <QVariantList>

namespace auralis::ui {

/// 組出低干擾各項文字要用的值。設定的五項是實際生效的值（總開關或該項自己的設定）。
struct LowInterferenceInput {
    PlaybackSnapshot::State state = PlaybackSnapshot::State::Stopped;
    /// 各項實際的狀態；停止時不看。
    LowInterferenceStatus status;
    /// 這首沒有從記憶體播放的原因，寫法同 SignalStatus.memoryFallback；沒有退回時是空的。
    QString memoryFallback;
    /// 判斷這首時用的單檔上限（MiB）。
    int memoryLimitMiB = 0;

    bool mode = false;
    bool memoryPlayback = false;
    bool deferBackground = false;
    bool powerThrottlingOff = false;
    bool preventSleep = false;
    bool raisePriority = false;
    /// 設定的裝置緩衝（毫秒），0 是裝置預設。
    int requestedDeviceBufferMs = 0;

    // 沒有值時 -1；停止時不看
    double bufferFullMs = -1;
    double deviceBufferMs = -1;
    bool deviceBufferFellBack = false;
    qint64 underruns = -1;
};

/// 低干擾各項顯示的文字：設定頁「現在的狀態」、輸出面板與訊號頁共用。
struct LowInterferenceTexts {
    /// 「現在的狀態」各列，給 StatusList 用：[{ name, value, tone }]。
    /// 第 0 列是低干擾模式，第 1–5 列是它涵蓋的五項，再來是解碼超前與裝置緩衝。
    QVariantList rows;
    /// 輸出面板的讀數，例：「緩衝 683 毫秒」「裝置 10 毫秒」「欠載 0 次」；沒有值時數字寫「—」。
    QString buffer;
    QString deviceBuffer;
    QString underruns;
    bool hasUnderruns = false;
    /// 「生效中：…」；停止時是空的。
    QString active;
    /// 記憶體播放開著但這首從檔案播放時的說明；沒有退回時是空的。
    QString memoryFallback;
    /// 裝置不接受設定的緩衝長度時的說明；沒有退回時是空的。
    QString fallback;

    friend bool operator==(const LowInterferenceTexts&, const LowInterferenceTexts&) = default;
};

LowInterferenceTexts lowInterferenceTexts(const LowInterferenceInput& input);

} // namespace auralis::ui
