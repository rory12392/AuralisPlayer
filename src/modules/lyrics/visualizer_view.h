#pragma once

#include "spectrum_analyzer.h"

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QString>
#include <QtQml/qqmlregistration.h>

#include <vector>

class QQmlEngine;
class QJSEngine;

namespace auralis {
class ModuleSettings;
class OutputMonitor;
class PlaybackService;
} // namespace auralis

namespace auralis::mod::lyr {

/// 全螢幕視覺化（US-23）給 QML 的資料：單例 Visualizer。畫面（全螢幕頁）在看得到時
/// setActive(true)，每格畫面呼叫一次 update()；模式不是 off 而且 active 時才向輸出監看登記讀者，
/// 其他時候核心不複製資料（AC-23-3）。
/// 執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class VisualizerView : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Visualizer)
    QML_SINGLETON
    /// "off"（預設）、"spectrum"、"waveform"；存 LYR/visualizer，無效值當 off（AC-23-1）。
    Q_PROPERTY(QString mode READ mode NOTIFY modeChanged)
    /// "active"（在播 PCM）、"paused"（停住最後一格）、"stopped"（清空）、"dsd"（DSD 直通或
    /// 轉換器輸出 DSD：沒有資料，AC-23-4）。沒在讀（關閉或畫面看不到）時是 "stopped"。
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    /// 64 條，0–1（−72～0 dBFS）；沒有資料時全 0。
    Q_PROPERTY(QList<qreal> spectrumLevels READ spectrumLevels NOTIFY frameChanged)
    /// 256 點，−1～1（最近約 50 毫秒）；沒有資料時全 0。
    Q_PROPERTY(QList<qreal> waveformPoints READ waveformPoints NOTIFY frameChanged)

public:
    /// settings 可以是 nullptr（測試）：模式從 off 開始，寫入不做事。
    VisualizerView(OutputMonitor& monitor, PlaybackService& playback, ModuleSettings* settings,
                   QObject* parent = nullptr);
    ~VisualizerView() override;

    QString mode() const { return m_mode; }
    QString state() const { return m_state; }
    QList<qreal> spectrumLevels() const;
    QList<qreal> waveformPoints() const;

    /// 改模式並寫進設定，同值不通知；無效值存成 off。
    Q_INVOKABLE void setMode(const QString& mode);
    /// 畫面看得到（全螢幕頁開著）時 true；false 時取消讀者並清空。
    Q_INVOKABLE void setActive(bool active);
    /// 每格畫面一次：讀輸出監看最近一段、更新狀態與資料。
    Q_INVOKABLE void update();
    /// 模組 stop()：取消讀者，之後不再碰輸出監看。
    void shutdown();

    static void setInstance(VisualizerView* instance);
    static VisualizerView* create(QQmlEngine*, QJSEngine*);

signals:
    void modeChanged();
    void stateChanged();
    void frameChanged();

private:
    void updateReading();
    void setState(const QString& state);
    void clear();

    OutputMonitor* m_monitor;
    PlaybackService& m_playback;
    ModuleSettings* m_settings;
    SpectrumAnalyzer m_analyzer;
    std::vector<float> m_samples;
    QElapsedTimer m_clock;
    QString m_mode = QStringLiteral("off");
    QString m_state = QStringLiteral("stopped");
    bool m_active = false;
    bool m_reading = false;
    /// 資料已經全 0：停止中每格都會清，不重複通知畫面。
    bool m_empty = true;
    bool m_hasGeneration = false;
    quint64 m_generation = 0;
    /// 上一次讀到的取樣率：決定這一格要讀幾框（格式變了的第一格用舊的，世代也會變）。
    quint32 m_sampleRate = 48000;
};

} // namespace auralis::mod::lyr
