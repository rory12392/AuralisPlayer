#pragma once

#include <auralis/playback_snapshot.h>

#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <functional>
#include <utility>

class QQmlEngine;
class QJSEngine;

namespace auralis {
class PlaybackService;
}

namespace auralis::ui {

/// 播放引擎的狀態快照（US-37 AC-37-4、US-32 AC-32-6）：QML 以單例 SignalStatus 取用，
/// 訊號頁、輸出面板、設定頁共用。只交原始數值，文字由各畫面格式化；-1 是不知道（顯示「—」）。
/// 畫面顯示時呼叫 addViewer()、離開或隱藏時 removeViewer()：有人看才每秒更新 4 次，
/// 沒有人看時計時器不跑、數值停在最後一次。最低水位與最近 30 分鐘的紀錄由播放服務自己收集，
/// 和有沒有人看無關。執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class SignalStatusController : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(SignalStatus)
    QML_SINGLETON
    Q_PROPERTY(State state READ state NOTIFY changed)
    /// 固定六段（用 Stage 取），每段是
    /// { bypassed, detail, valid, rate, bits, channels, isFloat, dsdRate }：
    /// 格式是這一段之後的；valid 為 false 時沒有格式（停止）。
    Q_PROPERTY(QVariantList path READ path NOTIFY changed)
    Q_PROPERTY(QStringList processors READ processors NOTIFY changed)
    Q_PROPERTY(bool bitPerfect READ bitPerfect NOTIFY changed)
    Q_PROPERTY(QStringList reasons READ reasons NOTIFY changed)
    Q_PROPERTY(double bufferMs READ bufferMs NOTIFY changed)
    Q_PROPERTY(double bufferFullMs READ bufferFullMs NOTIFY changed)
    Q_PROPERTY(double bufferLowestMs READ bufferLowestMs NOTIFY changed)
    Q_PROPERTY(QList<double> bufferHistoryMs READ bufferHistoryMs NOTIFY changed)
    Q_PROPERTY(qint64 underruns READ underruns NOTIFY changed)
    Q_PROPERTY(qint64 playedMs READ playedMs NOTIFY changed)
    Q_PROPERTY(double deviceBufferMs READ deviceBufferMs NOTIFY changed)
    /// 裝置不接受設定的緩衝長度，這次用的是裝置預設。
    Q_PROPERTY(bool deviceBufferFellBack READ deviceBufferFellBack NOTIFY changed)
    /// 低干擾各項：{ memoryPlayback, deferBackground, powerThrottlingOff, sleepPrevented,
    /// priorityRaised } 是 -1 不知道、0 沒有、1 有；deferredJobs 是項數（-1 不知道）。
    Q_PROPERTY(QVariantMap lowInterference READ lowInterference NOTIFY changed)
    /// 記憶體播放開著但這首照一般方式讀檔的原因："tooLarge"、"lowMemory"、"unsupported"、
    /// "readFailed"、"notReady"、"nextTrack"；其他時候（含設定關閉、停止）是空字串。
    Q_PROPERTY(QString memoryFallback READ memoryFallback NOTIFY changed)
    /// 正在用的升頻外掛名稱；空字串是升頻關閉。停止時也有值。
    Q_PROPERTY(QString upsampler READ upsampler NOTIFY changed)
    /// 升頻開著但這首不升頻的原因："notHigher"、"dsd"、"unsupported"；其他時候是空字串。
    Q_PROPERTY(QString upsampleSkipped READ upsampleSkipped NOTIFY changed)

public:
    enum class State { Stopped, Playing, Paused };
    Q_ENUM(State)
    /// path 的索引。
    enum class Stage { Source, Decode, Dsp, RateConversion, Modulation, Output };
    Q_ENUM(Stage)

    static constexpr int kUpdateMs = 250;

    explicit SignalStatusController(PlaybackService& playback, QObject* parent = nullptr);

    /// 有畫面要看：立刻更新一次並開始計時。每個呼叫者之後都要呼叫一次 removeViewer()。
    Q_INVOKABLE void addViewer();
    Q_INVOKABLE void removeViewer();
    /// 計時器在跑（有人看）。
    bool isUpdating() const { return m_timer.isActive(); }

    State state() const { return static_cast<State>(m_snapshot.state); }
    QVariantList path() const;
    QStringList processors() const { return m_snapshot.processors; }
    bool bitPerfect() const { return m_snapshot.bitPerfect; }
    QStringList reasons() const { return m_snapshot.reasons; }
    double bufferMs() const { return m_snapshot.bufferMs; }
    double bufferFullMs() const { return m_snapshot.bufferFullMs; }
    double bufferLowestMs() const { return m_snapshot.bufferLowestMs; }
    QList<double> bufferHistoryMs() const { return m_snapshot.bufferHistoryMs; }
    qint64 underruns() const { return m_snapshot.underruns; }
    qint64 playedMs() const { return m_snapshot.playedMs; }
    double deviceBufferMs() const { return m_snapshot.deviceBufferMs; }
    bool deviceBufferFellBack() const { return m_snapshot.deviceBufferFellBack; }
    QVariantMap lowInterference() const;
    QString memoryFallback() const;
    QString upsampler() const { return m_upsampler; }
    QString upsampleSkipped() const { return m_upsampleSkipped; }

    /// 升頻外掛名稱的來源（主程式接處理器鏈的取樣率轉換器，關閉時回傳空字串）；
    /// 和快照一起定時讀，沒有設定時一律當成關閉。
    void setUpsamplerSource(std::function<QString()> source) {
        m_upsamplerSource = std::move(source);
    }

    /// QML 測試換成接假服務的那一份（建立 QML 引擎前呼叫）；沒有設定時用 bindCoreServices 建的。
    static void setInstance(SignalStatusController* instance);
    static SignalStatusController* create(QQmlEngine*, QJSEngine*);

signals:
    void changed();

private:
    void refresh();
    /// 換首或重開的開檔途中，快照的路徑是引擎停下當時的，原因是上一次輪詢的，兩者可能差一項
    /// （P-182）。以路徑為準改原因，畫面才不會同時寫「等化器」和「位元完美」。
    void reconcile(PlaybackSnapshot& snapshot);

    PlaybackService& m_playback;
    PlaybackSnapshot m_snapshot;
    /// 路徑和原因最近一次一致時的處理器：原因裡多出來的項目靠它認出是已經關掉的處理器。
    QStringList m_settledProcessors;
    std::function<QString()> m_upsamplerSource;
    QString m_upsampler;
    QString m_upsampleSkipped;
    QTimer m_timer;
    int m_viewers = 0;
};

} // namespace auralis::ui
