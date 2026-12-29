#pragma once

#include "settings/low_interference_settings.h"
#include "shell/low_interference_status.h"

#include <auralis/ui_command.h>

#include <QObject>
#include <QPointer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <chrono>
#include <functional>
#include <optional>
#include <utility>

class QQmlEngine;
class QJSEngine;

namespace auralis {
class JobRunner;
class PlaybackService;
} // namespace auralis

namespace auralis::core {
class PlaybackActivity;
class PlaybackSystemGuard;
} // namespace auralis::core

namespace auralis::ui {

class SignalStatusController;

/// 低干擾播放（US-32）的設定、實際狀態與顯示文字：QML 以單例 LowInterference 取用，設定頁、輸出面板
/// 與狀態列共用同一份。設定值由 core::LowInterferenceSettings 讀寫，這裡不碰檔案。
/// 主程式用 attach() 接上設定、播放與系統層；沒有接時設定都是預設值，改了不做事。
/// 系統層與緩衝沒有「改變」的訊號，跟著 SignalStatus 更新：有畫面呼叫 SignalStatus.addViewer()
/// 時才定時讀，沒有人看時不輪詢。執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class LowInterferenceController : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(LowInterference)
    QML_SINGLETON
    /// 正被暫緩的背景工作數。
    Q_PROPERTY(int deferredCount READ deferredCount NOTIFY deferredCountChanged)
    /// 音訊視覺化與全螢幕動畫每秒最多更新幾次；0 是不限制。
    Q_PROPERTY(int frameRateLimit READ frameRateLimit NOTIFY frameRateLimitChanged)

    /// 總開關。開著時下面五項都生效；各項自己的設定不變。
    Q_PROPERTY(bool mode READ mode WRITE setMode NOTIFY settingsChanged)
    // 各項自己的設定（不看總開關）
    Q_PROPERTY(
        bool memoryPlayback READ memoryPlayback WRITE setMemoryPlayback NOTIFY settingsChanged)
    Q_PROPERTY(
        bool deferBackground READ deferBackground WRITE setDeferBackground NOTIFY settingsChanged)
    Q_PROPERTY(bool powerThrottlingOff READ powerThrottlingOff WRITE setPowerThrottlingOff NOTIFY
                   settingsChanged)
    Q_PROPERTY(bool preventSleep READ preventSleep WRITE setPreventSleep NOTIFY settingsChanged)
    Q_PROPERTY(bool raisePriority READ raisePriority WRITE setRaisePriority NOTIFY settingsChanged)
    /// 記憶體播放的單檔上限（MiB）：512／1024／2048／4096／8192。
    Q_PROPERTY(int memoryPlaybackLimitMiB READ memoryPlaybackLimitMiB WRITE
                   setMemoryPlaybackLimitMiB NOTIFY settingsChanged)
    /// 解碼超前（500／1000／2000 毫秒）與裝置緩衝（0 是裝置預設；20／50／100 毫秒）。
    Q_PROPERTY(int decodeAheadMs READ decodeAheadMs WRITE setDecodeAheadMs NOTIFY settingsChanged)
    Q_PROPERTY(
        int deviceBufferMs READ deviceBufferMs WRITE setDeviceBufferMs NOTIFY settingsChanged)

    // 顯示的文字（LowInterferenceTexts）
    Q_PROPERTY(QVariantList statusRows READ statusRows NOTIFY textsChanged)
    Q_PROPERTY(QString bufferText READ bufferText NOTIFY textsChanged)
    Q_PROPERTY(QString deviceBufferText READ deviceBufferText NOTIFY textsChanged)
    Q_PROPERTY(QString underrunsText READ underrunsText NOTIFY textsChanged)
    Q_PROPERTY(bool hasUnderruns READ hasUnderruns NOTIFY textsChanged)
    Q_PROPERTY(QString activeText READ activeText NOTIFY textsChanged)
    Q_PROPERTY(QString memoryFallbackText READ memoryFallbackText NOTIFY textsChanged)
    Q_PROPERTY(QString fallbackText READ fallbackText NOTIFY textsChanged)
    /// 狀態列的「播放中，已暫緩 n 項背景工作」；沒有被暫緩的工作時是空的。
    Q_PROPERTY(QString deferredText READ deferredText NOTIFY deferredTextChanged)

public:
    /// 暫緩期間的更新率上限。
    static constexpr int kDeferringFrameRate = 30;
    /// 離開播放多久後恢復背景工作；給 Sources::background 用。
    static constexpr std::chrono::milliseconds kReleaseDelay{10000};

    /// attach() 接上的東西，都可以是 nullptr；比控制器先解構時自動當成沒有。
    struct Sources {
        core::LowInterferenceSettings* settings = nullptr;
        PlaybackService* playback = nullptr;
        SignalStatusController* signalStatus = nullptr;
        /// 系統層與它跟著的播放活動；沒有跟著播放套用時（自我檢查、截圖）不給，狀態就是不知道。
        const core::PlaybackSystemGuard* guard = nullptr;
        const core::PlaybackActivity* system = nullptr;
        /// 暫緩背景工作跟著的播放活動（kReleaseDelay）；不給就不暫緩。
        const core::PlaybackActivity* background = nullptr;
        /// 把記憶體播放是否生效與單檔上限（位元組）交給播放服務：attach() 時一次，之後兩者有變才再
        /// 呼叫。不給就不接（自我檢查、截圖）。控制器還在時都可能呼叫，要用的東西得活得比設定久。
        std::function<void(bool on, qint64 limitBytes)> setMemoryPlayback = {};
    };

    explicit LowInterferenceController(JobRunner& runner, QObject* parent = nullptr);

    /// 只呼叫一次。設定改變時系統層要先套用好，這裡才讀得到新的狀態：先呼叫
    /// PlaybackSystemGuard::follow()。
    void attach(const Sources& sources);

    /// 開始或結束暫緩：JobRunner 與 frameRateLimit 一起改。接了 background 之後由設定與播放決定。
    void setDeferring(bool on);
    bool deferring() const { return m_frameRateLimit > 0; }

    /// 填快照的低干擾各項（PlaybackServiceImpl::setLowInterferenceSource）。
    void fillStatus(LowInterferenceStatus& status) const;

    /// 指令面板的「低干擾模式」：右邊是目前的值，執行就切換。控制器要活得比登記處的使用久。
    UiCommand modeCommand();

    int deferredCount() const { return m_deferredCount; }
    int frameRateLimit() const { return m_frameRateLimit; }

    bool mode() const { return m_sources.settings && m_sources.settings->mode(); }
    void setMode(bool on);
    bool memoryPlayback() const { return setting(Item::MemoryPlayback); }
    void setMemoryPlayback(bool on) { setSetting(Item::MemoryPlayback, on); }
    int memoryPlaybackLimitMiB() const;
    void setMemoryPlaybackLimitMiB(int value);
    bool deferBackground() const { return setting(Item::DeferBackground); }
    void setDeferBackground(bool on) { setSetting(Item::DeferBackground, on); }
    bool powerThrottlingOff() const { return setting(Item::PowerThrottlingOff); }
    void setPowerThrottlingOff(bool on) { setSetting(Item::PowerThrottlingOff, on); }
    bool preventSleep() const { return setting(Item::PreventSleep); }
    void setPreventSleep(bool on) { setSetting(Item::PreventSleep, on); }
    bool raisePriority() const { return setting(Item::RaisePriority); }
    void setRaisePriority(bool on) { setSetting(Item::RaisePriority, on); }
    int decodeAheadMs() const;
    void setDecodeAheadMs(int value);
    int deviceBufferMs() const;
    void setDeviceBufferMs(int value);

    QVariantList statusRows() const { return m_texts.rows; }
    QString bufferText() const { return m_texts.buffer; }
    QString deviceBufferText() const { return m_texts.deviceBuffer; }
    QString underrunsText() const { return m_texts.underruns; }
    bool hasUnderruns() const { return m_texts.hasUnderruns; }
    QString activeText() const { return m_texts.active; }
    QString memoryFallbackText() const { return m_texts.memoryFallback; }
    QString fallbackText() const { return m_texts.fallback; }
    QString deferredText() const { return m_deferredText; }

    static LowInterferenceController* create(QQmlEngine*, QJSEngine*);

signals:
    void deferredCountChanged();
    void frameRateLimitChanged();
    void settingsChanged();
    void textsChanged();
    void deferredTextChanged();

private:
    using Item = core::LowInterferenceSettings::Item;

    /// Sources 的弱參考。
    struct Attached {
        QPointer<core::LowInterferenceSettings> settings;
        QPointer<PlaybackService> playback;
        QPointer<SignalStatusController> signalStatus;
        QPointer<const core::PlaybackSystemGuard> guard;
        QPointer<const core::PlaybackActivity> system;
        QPointer<const core::PlaybackActivity> background;
    };

    bool setting(Item item) const;
    void setSetting(Item item, bool on);
    bool effective(Item item) const;
    void applyMemoryPlayback();
    void updateDeferring();
    void updateTexts();
    void updateDeferredText();

    JobRunner& m_runner;
    Attached m_sources;
    std::function<void(bool, qint64)> m_setMemoryPlayback;
    /// 上次交給播放服務的（是否生效、上限的位元組數）。
    std::optional<std::pair<bool, qint64>> m_appliedMemory;
    /// 這首開始播放時的上限：播放中改上限不影響正在播的，說明裡要寫當時的。
    int m_trackLimitMiB = 0;
    int m_deferredCount = 0;
    int m_frameRateLimit = 0;
    LowInterferenceTexts m_texts;
    QString m_deferredText;
};

} // namespace auralis::ui
