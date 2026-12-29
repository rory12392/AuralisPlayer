#include "playback_bench.h"

#include "gui.h"
#include "modules/core_services.h"
#include "settings/low_interference_settings.h"
#include "settings/output_settings.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQuickWindow>
#include <QSaveFile>
#include <QSettings>
#include <QTimer>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <memory>
#include <optional>
#include <thread>

#include <windows.h>

namespace auralis::app {

namespace {

constexpr int kSampleMs = 1000;

using Item = core::LowInterferenceSettings::Item;
constexpr std::array<std::pair<Item, const char*>, 5> kItems{
    {{Item::MemoryPlayback, "memoryPlayback"},
     {Item::DeferBackground, "deferBackground"},
     {Item::PowerThrottlingOff, "powerThrottlingOff"},
     {Item::PreventSleep, "preventSleep"},
     {Item::RaisePriority, "raisePriority"}}};

LowInterferenceStatus::Item statusOf(const LowInterferenceStatus& status, Item item) {
    switch (item) {
    case Item::MemoryPlayback:
        return status.memoryPlayback;
    case Item::DeferBackground:
        return status.deferBackground;
    case Item::PowerThrottlingOff:
        return status.powerThrottlingOff;
    case Item::PreventSleep:
        return status.sleepPrevented;
    case Item::RaisePriority:
        return status.priorityRaised;
    }
    return LowInterferenceStatus::Item::Unknown;
}

QString fallbackName(MemoryFallback fallback) {
    switch (fallback) {
    case MemoryFallback::None:
        break;
    case MemoryFallback::TooLarge:
        return QStringLiteral("tooLarge");
    case MemoryFallback::LowMemory:
        return QStringLiteral("lowMemory");
    case MemoryFallback::Unsupported:
        return QStringLiteral("unsupported");
    case MemoryFallback::ReadFailed:
        return QStringLiteral("readFailed");
    case MemoryFallback::NotReady:
        return QStringLiteral("notReady");
    case MemoryFallback::NextTrack:
        return QStringLiteral("nextTrack");
    }
    return {};
}

QJsonObject formatJson(const AudioFormat& format) {
    return {{QStringLiteral("rate"), static_cast<qint64>(format.rate)},
            {QStringLiteral("bits"), format.bits},
            {QStringLiteral("container"), format.container},
            {QStringLiteral("channels"), format.channels},
            {QStringLiteral("dsdRate"), static_cast<qint64>(format.dsdRate)}};
}

/// DSD 怎麼送到裝置：native、dop、pcm（轉成 PCM，不算 DSD 的結果）；不是 DSD 曲目時空字串。
QString dsdRoute(const OutputStatus& output, const PlaybackSnapshot& snapshot) {
    if (output.sourceFormat.dsdRate == 0) {
        return {};
    }
    if (output.deviceFormat.dsdRate > 0) {
        return QStringLiteral("native");
    }
    return snapshot.path[PlaybackSnapshot::Decode].bypassed ? QStringLiteral("dop")
                                                            : QStringLiteral("pcm");
}

/// 這個行程到現在用掉的 CPU 時間（毫秒，所有執行緒加起來）。
double processCpuMs() {
    FILETIME unused{};
    FILETIME kernel{};
    FILETIME user{};
    GetProcessTimes(GetCurrentProcess(), &unused, &unused, &kernel, &user);
    const auto ticks = [](const FILETIME& time) {
        return static_cast<double>((static_cast<quint64>(time.dwHighDateTime) << 32) |
                                   time.dwLowDateTime);
    };
    return (ticks(kernel) + ticks(user)) / 1e4;
}

class PlaybackBench final : public QObject {
public:
    PlaybackBench(QQuickWindow* window, core::CoreServices& services,
                  const PlaybackBenchOptions& options,
                  const core::LowInterferenceSettings& settings, const QString& settingsPath)
        : QObject(window), m_services(services), m_options(options), m_settings(settings),
          m_wanted(core::savedOutput(settingsPath)) {
        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.setInterval(kSampleMs);
        connect(&m_timer, &QTimer::timeout, this, &PlaybackBench::sample);
        connect(window, &QQuickWindow::closing, this,
                [this] { finish(QStringLiteral("視窗在量完之前被關掉")); });
        // 在畫圖的執行緒發出，所以直接連、只碰原子變數
        connect(
            window, &QQuickWindow::frameSwapped, this,
            [frames = m_frames] { frames->fetch_add(1, std::memory_order_relaxed); },
            Qt::DirectConnection);
        const auto* playback = &services.playback;
        connect(playback, &PlaybackService::trackSkipped, this,
                [this](const TrackRef&, const QString& reason) {
                    finish(QStringLiteral("播不了這個檔案：%1").arg(reason));
                });
        connect(playback, &PlaybackService::outputStatusChanged, this,
                [this](const OutputStatus& status) {
                    if (!status.error.isEmpty()) {
                        finish(QStringLiteral("輸出裝置出錯：%1").arg(status.error));
                    }
                });
        connect(playback, &PlaybackService::stateChanged, this, &PlaybackBench::onState);
    }

    void start() {
        const auto chosen = m_services.playback.outputChoice();
        if (m_wanted.backend.isEmpty() || chosen.backend != m_wanted.backend ||
            chosen.deviceId != m_wanted.deviceId) {
            finish(m_wanted.backend.isEmpty() ? QStringLiteral("設定檔沒有選輸出裝置，沒有播放")
                                              : QStringLiteral("設定檔的輸出不在，沒有播放：%1 %2")
                                                    .arg(m_wanted.backend, m_wanted.deviceId));
            return;
        }
        if (m_options.fullscreen && !m_services.navigator.enterFullscreen()) {
            finish(QStringLiteral("沒有全螢幕頁（歌詞模組停用？）"));
            return;
        }
        m_requested.start();
        m_services.playback.playFrom({TrackRef{m_options.file, 0}}, 0);
    }

private:
    void onState(PlaybackService::State state) {
        if (state == PlaybackService::State::Playing && !m_measured.isValid()) {
            m_startMs = m_requested.elapsed();
            m_startCpuMs = processCpuMs();
            m_frames->store(0, std::memory_order_relaxed);
            m_measured.start();
            m_tick.start();
            m_timer.start();
        } else if (state != PlaybackService::State::Playing && m_measured.isValid()) {
            // 停止時快照全部是不知道，用上一秒的；裝置出錯的原因這之後才發，晚一點再收尾
            m_timer.stop();
            QTimer::singleShot(0, this, [this] { finish(QStringLiteral("還沒播滿時間就停止了")); });
        }
    }

    void sample() {
        const PlaybackSnapshot snapshot = m_services.playback.snapshot();
        const OutputStatus output = m_services.playback.outputStatus();
        const qint64 elapsedMs = std::max<qint64>(1, m_tick.restart());
        const int frames = m_frames->exchange(0, std::memory_order_relaxed);
        m_frameTotal += frames;
        m_framesMax = std::max(m_framesMax, frames * 1000.0 / static_cast<double>(elapsedMs));
        ++m_samples;
        for (std::size_t i = 0; i < kItems.size(); ++i) {
            if (statusOf(snapshot.lowInterference, kItems[i].first) ==
                LowInterferenceStatus::Item::On) {
                ++m_onSamples[i];
                m_onMs[i] += elapsedMs;
            }
        }
        if (snapshot.lowInterference.memoryFallback != MemoryFallback::None) {
            m_memoryFallback = fallbackName(snapshot.lowInterference.memoryFallback);
        }
        m_snapshot = snapshot;
        m_output = output;
        if (snapshot.playedMs >= qint64{m_options.seconds} * 1000) {
            finish({});
        }
    }

    /// error 是空的表示播滿了。只有第一次有作用。
    void finish(const QString& error) {
        if (m_done) {
            return;
        }
        m_done = true;
        m_timer.stop();
        const double measuredMs =
            m_measured.isValid() ? static_cast<double>(m_measured.elapsed()) : 0.0;
        const double cpuMs = m_measured.isValid() ? processCpuMs() - m_startCpuMs : 0.0;
        if (m_services.playback.state() != PlaybackService::State::Stopped) {
            m_services.playback.stop();
        }
        QStringList errors;
        if (!error.isEmpty()) {
            errors << error;
        }
        const bool written = write(report(measuredMs, cpuMs, errors));
        for (const QString& line : errors) {
            const QByteArray bytes = line.toUtf8() + '\n';
            std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stderr);
        }
        QCoreApplication::exit(written && errors.isEmpty() ? 0 : 1);
    }

    QJsonObject report(double measuredMs, double cpuMs, const QStringList& errors) const {
        const int processors = static_cast<int>(std::max(1U, std::thread::hardware_concurrency()));
        const double seconds = measuredMs / 1000.0;
        QJsonObject settings{{QStringLiteral("mode"), m_settings.mode()}};
        QJsonObject active;
        for (std::size_t i = 0; i < kItems.size(); ++i) {
            const QString name = QLatin1String(kItems[i].second);
            settings.insert(name, m_settings.effective(kItems[i].first));
            active.insert(name, QJsonObject{{QStringLiteral("samples"), m_onSamples[i]},
                                            {QStringLiteral("seconds"),
                                             static_cast<double>(m_onMs[i]) / 1000.0}});
        }
        settings.insert(QStringLiteral("memoryPlaybackLimitMiB"),
                        m_settings.memoryPlaybackLimitMiB());
        settings.insert(QStringLiteral("decodeAheadMs"), m_settings.decodeAheadMs());
        settings.insert(QStringLiteral("deviceBufferMs"), m_settings.deviceBufferMs());
        QJsonArray history;
        for (const double lowest : m_snapshot.bufferHistoryMs) {
            history.append(lowest);
        }
        const QSettings cpu(QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\"
                                           "CentralProcessor\\0"),
                            QSettings::NativeFormat);
#ifdef NDEBUG
        const QString build = QStringLiteral("最佳化");
#else
        const QString build = QStringLiteral("Debug");
#endif
        return {{QStringLiteral("time"), QDateTime::currentDateTime().toString(Qt::ISODate)},
                {QStringLiteral("version"), QStringLiteral(AURALIS_VERSION)},
                {QStringLiteral("build"), build},
                {QStringLiteral("cpu"),
                 cpu.value(QStringLiteral("ProcessorNameString")).toString().trimmed()},
                {QStringLiteral("logicalProcessors"), processors},
                {QStringLiteral("platform"), QGuiApplication::platformName()},
                {QStringLiteral("file"), m_options.file},
                {QStringLiteral("requestedSeconds"), m_options.seconds},
                {QStringLiteral("output"),
                 QJsonObject{
                     {QStringLiteral("backend"), m_output.backend},
                     {QStringLiteral("deviceId"), m_wanted.deviceId},
                     {QStringLiteral("deviceName"), m_wanted.deviceName},
                     {QStringLiteral("source"), formatJson(m_output.sourceFormat)},
                     {QStringLiteral("device"), formatJson(m_output.deviceFormat)},
                     {QStringLiteral("dsdRoute"), dsdRoute(m_output, m_snapshot)},
                     {QStringLiteral("bitPerfect"), m_output.bitPerfect},
                     {QStringLiteral("reasons"), QJsonArray::fromStringList(m_output.reasons)}}},
                {QStringLiteral("lowInterference"), settings},
                {QStringLiteral("samples"), m_samples},
                {QStringLiteral("active"), active},
                {QStringLiteral("memoryFallback"), m_memoryFallback},
                {QStringLiteral("startMs"), m_startMs},
                {QStringLiteral("underruns"), m_snapshot.underruns},
                {QStringLiteral("bufferLowestMs"), m_snapshot.bufferLowestMs},
                {QStringLiteral("bufferFullMs"), m_snapshot.bufferFullMs},
                {QStringLiteral("bufferHistoryMs"), history},
                {QStringLiteral("deviceBufferMs"), m_snapshot.deviceBufferMs},
                {QStringLiteral("playedMs"), m_snapshot.playedMs},
                {QStringLiteral("cpuPercent"),
                 measuredMs > 0 ? 100.0 * cpuMs / measuredMs / processors : 0.0},
                {QStringLiteral("framesPerSecond"),
                 QJsonObject{{QStringLiteral("average"),
                              seconds > 0 ? static_cast<double>(m_frameTotal) / seconds : 0.0},
                             {QStringLiteral("highest"), m_framesMax},
                             {QStringLiteral("fullscreen"), m_options.fullscreen}}},
                {QStringLiteral("errors"), QJsonArray::fromStringList(errors)}};
    }

    bool write(const QJsonObject& json) const {
        QSaveFile file(m_options.out);
        if (file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(json).toJson()) >= 0 &&
            file.commit()) {
            return true;
        }
        const QByteArray bytes = QStringLiteral("寫不出結果：%1（%2）\n")
                                     .arg(m_options.out, file.errorString())
                                     .toUtf8();
        std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stderr);
        return false;
    }

    core::CoreServices& m_services;
    PlaybackBenchOptions m_options;
    const core::LowInterferenceSettings& m_settings;
    core::PlaybackServiceImpl::OutputChoice m_wanted;
    QTimer m_timer;
    QElapsedTimer m_requested;
    QElapsedTimer m_measured;
    QElapsedTimer m_tick;
    qint64 m_startMs = -1;
    double m_startCpuMs = 0;
    std::shared_ptr<std::atomic<int>> m_frames = std::make_shared<std::atomic<int>>(0);
    qint64 m_frameTotal = 0;
    double m_framesMax = 0;
    int m_samples = 0;
    std::array<int, kItems.size()> m_onSamples{};
    std::array<qint64, kItems.size()> m_onMs{};
    QString m_memoryFallback;
    PlaybackSnapshot m_snapshot;
    OutputStatus m_output;
    bool m_done = false;
};

} // namespace

void startPlaybackBench(QQuickWindow* window, core::CoreServices& services,
                        const GuiOptions& options, const QString& settingsPath) {
    // 掛在主視窗底下，跟著它拆
    auto* bench = new PlaybackBench(window, services, options.playbackBench,
                                    *options.lowInterference, settingsPath);
    // 進入事件迴圈後才開始
    QTimer::singleShot(0, bench, [bench] { bench->start(); });
}

} // namespace auralis::app
