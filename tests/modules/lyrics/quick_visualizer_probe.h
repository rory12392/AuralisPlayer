#pragma once

// 全螢幕視覺化的 Quick Test（T-164）用：假的輸出監看與給 QML 的探針。
// 假的輸出監看每次 read() 往後推 1/60 秒，回傳結尾在「現在」的一段 1 kHz、−6 dBFS 的正弦
// （雙聲道相同，48 kHz）；狀態由 QML 經 visualizerProbe.setSignal 指定。
// 探針另外讀模組設定（LYR/visualizer）與「重新啟動後」的模式
// （用同一份設定新建一個 VisualizerView）。
#include "shell/core_bindings.h"
#include "shell/low_interference_controller.h"
#include "visualizer_view.h"

#include <auralis/module_settings.h>
#include <auralis/output_monitor.h>
#include <auralis/playback_service.h>

#include <QObject>
#include <QString>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace auralis::test {

class QuickMonitor final : public OutputMonitor {
public:
    void addReader() noexcept override { ++readers; }
    void removeReader() noexcept override { --readers; }
    OutputMonitorBlock read(qint64 frames, std::vector<float>& samples) override {
        OutputMonitorBlock block;
        ++reads;
        block.state = state;
        block.generation = generation;
        samples.clear();
        if (state != OutputMonitorBlock::State::Ok) {
            return block;
        }
        now += kRate / 60;
        frames = std::min(frames, now);
        block.frame = now - frames;
        block.frames = frames;
        block.sampleRate = kRate;
        block.channels = 2;
        samples.resize(static_cast<size_t>(frames * 2));
        for (qint64 i = 0; i < frames; ++i) {
            const auto v = static_cast<float>(
                0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * double(block.frame + i) / kRate));
            samples[static_cast<size_t>(i * 2)] = v;
            samples[static_cast<size_t>(i * 2 + 1)] = v;
        }
        return block;
    }

    static constexpr qint64 kRate = 48000;
    int readers = 0;
    int reads = 0;
    OutputMonitorBlock::State state = OutputMonitorBlock::State::Stopped;
    quint64 generation = 1;
    qint64 now = 0;
};

class VisualizerProbe : public QObject {
    Q_OBJECT

public:
    VisualizerProbe(QuickMonitor& monitor, PlaybackService& playback, ModuleSettings& settings)
        : m_monitor(monitor), m_playback(playback), m_settings(settings) {}

    /// "ok"（在播 PCM）、"dsd"（DSD 直通）、"converterDsd"（轉換器輸出 DSD）、"unavailable"、
    /// "stopped"（停止）、"paused"（暫停：輸出監看停住、播放服務是暫停）。
    Q_INVOKABLE void setSignal(const QString& kind) {
        using State = OutputMonitorBlock::State;
        if (kind == QStringLiteral("ok")) {
            if (m_monitor.state != State::Ok) {
                ++m_monitor.generation; // 開始播放（或暫停後繼續）換世代
            }
            m_monitor.state = State::Ok;
            m_playback.play();
        } else if (kind == QStringLiteral("dsd")) {
            m_monitor.state = State::DsdPassthrough;
        } else if (kind == QStringLiteral("converterDsd")) {
            m_monitor.state = State::ConverterDsd;
        } else if (kind == QStringLiteral("unavailable")) {
            m_monitor.state = State::Unavailable;
        } else if (kind == QStringLiteral("paused")) {
            m_monitor.state = State::Stopped;
            m_playback.pause();
        } else {
            m_monitor.state = State::Stopped;
            m_playback.stop();
        }
    }
    Q_INVOKABLE int readers() const { return m_monitor.readers; }
    /// 到現在讀了幾次輸出監看；登記期間每次 Visualizer.update() 剛好讀一次（T-226）。
    Q_INVOKABLE int reads() const { return m_monitor.reads; }
    /// 開始或結束暫緩，和主程式用同一個入口（T-226）。
    Q_INVOKABLE void setDeferring(bool on) { ui::detail::lowInterference()->setDeferring(on); }
    Q_INVOKABLE QVariant storedMode() const {
        return m_settings.value(QStringLiteral("visualizer"), {});
    }
    /// 重新啟動後的模式：同一份設定新建一個（不登記成單例）。
    Q_INVOKABLE QString reloadedMode() const {
        const mod::lyr::VisualizerView fresh(m_monitor, m_playback, &m_settings);
        return fresh.mode();
    }

private:
    QuickMonitor& m_monitor;
    PlaybackService& m_playback;
    ModuleSettings& m_settings;
};

} // namespace auralis::test
