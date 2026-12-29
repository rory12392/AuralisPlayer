#include "visualizer_view.h"

#include <auralis/module_settings.h>
#include <auralis/output_monitor.h>
#include <auralis/playback_service.h>

#include <QJSEngine>

namespace auralis::mod::lyr {

namespace {

VisualizerView* g_instance = nullptr;

const QString kModeKey = QStringLiteral("visualizer");
const QString kOff = QStringLiteral("off");
const QString kSpectrum = QStringLiteral("spectrum");
const QString kWaveform = QStringLiteral("waveform");

QString validMode(const QString& mode) {
    return (mode == kSpectrum || mode == kWaveform) ? mode : kOff;
}

template <typename Array> QList<qreal> toList(const Array& values) {
    QList<qreal> list;
    list.reserve(static_cast<qsizetype>(values.size()));
    for (const float v : values) {
        list.append(v);
    }
    return list;
}

} // namespace

VisualizerView::VisualizerView(OutputMonitor& monitor, PlaybackService& playback,
                               ModuleSettings* settings, QObject* parent)
    : QObject(parent), m_monitor(&monitor), m_playback(playback), m_settings(settings) {
    if (m_settings) {
        m_mode = validMode(m_settings->value(kModeKey, kOff).toString());
    }
}

VisualizerView::~VisualizerView() {
    shutdown();
    if (g_instance == this) {
        g_instance = nullptr;
    }
}

QList<qreal> VisualizerView::spectrumLevels() const {
    return toList(m_analyzer.levels());
}

QList<qreal> VisualizerView::waveformPoints() const {
    return toList(m_analyzer.waveform());
}

void VisualizerView::setMode(const QString& mode) {
    const QString value = validMode(mode);
    if (m_settings) {
        m_settings->setValue(kModeKey, value);
    }
    if (value == m_mode) {
        return;
    }
    m_mode = value;
    // 換模式時舊模式的資料不留（頻譜和波形是不同的畫面）
    clear();
    updateReading();
    emit modeChanged();
}

void VisualizerView::setActive(bool active) {
    if (active == m_active) {
        return;
    }
    m_active = active;
    updateReading();
}

void VisualizerView::shutdown() {
    m_active = false;
    updateReading();
    m_monitor = nullptr;
}

void VisualizerView::updateReading() {
    const bool reading = m_monitor != nullptr && m_active && m_mode != kOff;
    if (reading == m_reading) {
        return;
    }
    m_reading = reading;
    if (reading) {
        // 播放中才登記時，要等約一個環形緩衝送完才有第一段資料（預設約 0.7 秒，解碼超前調到最大時
        // 最久約 3 秒），這段時間是空的畫面
        m_monitor->addReader();
    } else {
        if (m_monitor) {
            m_monitor->removeReader();
        }
        clear();
        setState(QStringLiteral("stopped"));
    }
}

void VisualizerView::update() {
    if (!m_reading) {
        return;
    }
    const bool spectrum = m_mode == kSpectrum;
    const qint64 want = spectrum ? SpectrumAnalyzer::spectrumFrames(m_sampleRate)
                                 : SpectrumAnalyzer::waveformFrames(m_sampleRate);
    const OutputMonitorBlock block = m_monitor->read(want, m_samples);
    using State = OutputMonitorBlock::State;
    switch (block.state) {
    case State::Ok:
    case State::Unavailable:
        // 世代改變（開始播放、跳轉、換格式、停止）：之前的資料不再接續，不混進新的畫面
        if (!m_hasGeneration || block.generation != m_generation) {
            m_hasGeneration = true;
            m_generation = block.generation;
            clear();
        }
        if (block.state == State::Ok && block.frames > 0) {
            m_sampleRate = block.sampleRate;
            if (spectrum) {
                const double elapsed = m_clock.isValid() ? m_clock.restart() : 0.0;
                m_analyzer.analyzeSpectrum(m_samples.data(), block.frames, block.channels,
                                           block.sampleRate, elapsed);
                if (!m_clock.isValid()) {
                    m_clock.start();
                }
            } else {
                m_analyzer.analyzeWaveform(m_samples.data(), block.frames, block.channels,
                                           block.sampleRate);
            }
            m_empty = false;
            emit frameChanged();
        }
        // 讀不到（剛開始、剛跳轉、讀太慢）只少一格，畫面維持
        setState(QStringLiteral("active"));
        break;
    case State::DsdPassthrough:
    case State::ConverterDsd:
        clear();
        setState(QStringLiteral("dsd"));
        break;
    case State::Stopped:
        // 暫停也會關裝置：依播放狀態決定停住最後一格還是清空（AC-23-2）
        if (m_playback.state() == PlaybackService::State::Paused) {
            m_clock.invalidate();
            setState(QStringLiteral("paused"));
        } else {
            clear();
            setState(QStringLiteral("stopped"));
        }
        break;
    }
}

void VisualizerView::setState(const QString& state) {
    if (state == m_state) {
        return;
    }
    m_state = state;
    emit stateChanged();
}

void VisualizerView::clear() {
    m_clock.invalidate();
    if (m_empty) {
        return;
    }
    m_empty = true;
    m_analyzer.reset();
    emit frameChanged();
}

void VisualizerView::setInstance(VisualizerView* instance) {
    g_instance = instance;
}

VisualizerView* VisualizerView::create(QQmlEngine*, QJSEngine*) {
    Q_ASSERT_X(g_instance, "VisualizerView", "模組要在載入全螢幕頁前呼叫 setInstance");
    // 物件由模組擁有：不交給 QML 引擎（否則引擎結束時刪掉，模組再刪一次，T-164）
    QJSEngine::setObjectOwnership(g_instance, QJSEngine::CppOwnership);
    return g_instance;
}

} // namespace auralis::mod::lyr
