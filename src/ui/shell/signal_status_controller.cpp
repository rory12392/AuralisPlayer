#include "shell/signal_status_controller.h"

#include "shell/core_bindings.h"

#include <auralis/dsd.h>
#include <auralis/playback_service.h>

#include <QCoreApplication>
#include <QJSEngine>

#include <utility>

namespace auralis::ui {

namespace {

SignalStatusController* g_instance = nullptr;

QString skippedReason(RateConversionStatus::State state) {
    switch (state) {
    case RateConversionStatus::State::NotHigher:
        return QStringLiteral("notHigher");
    case RateConversionStatus::State::Dsd:
        return QStringLiteral("dsd");
    case RateConversionStatus::State::Unsupported:
        return QStringLiteral("unsupported");
    default:
        return {};
    }
}

/// 重新調變的原因，和播放引擎寫進 reasons 的同一句（同一個翻譯）。
QString remodulatedReason(const std::array<SignalStage, PlaybackSnapshot::StageCount>& path) {
    return QCoreApplication::translate("PlaybackEngine", "DSD%1 → PCM %2 kHz → %3（重新調變）")
        .arg(DsdFormat::from(path[PlaybackSnapshot::Source].format).multiplier())
        .arg(QString::number(path[PlaybackSnapshot::Decode].format.rate / 1000.0, 'g', 6),
             path[PlaybackSnapshot::Modulation].detail);
}

} // namespace

SignalStatusController::SignalStatusController(PlaybackService& playback, QObject* parent)
    : QObject(parent), m_playback(playback) {
    m_timer.setInterval(kUpdateMs);
    connect(&m_timer, &QTimer::timeout, this, &SignalStatusController::refresh);
}

void SignalStatusController::addViewer() {
    ++m_viewers;
    if (m_viewers == 1) {
        refresh();
        m_timer.start();
    }
}

void SignalStatusController::removeViewer() {
    if (m_viewers == 0) {
        return;
    }
    --m_viewers;
    if (m_viewers == 0) {
        m_timer.stop();
    }
}

void SignalStatusController::refresh() {
    PlaybackSnapshot snapshot = m_playback.snapshot();
    reconcile(snapshot);
    QString upsampler = m_upsamplerSource ? m_upsamplerSource() : QString();
    QString skipped = skippedReason(m_playback.rateConversion().state);
    if (snapshot == m_snapshot && upsampler == m_upsampler && skipped == m_upsampleSkipped) {
        return;
    }
    m_snapshot = std::move(snapshot);
    m_upsampler = std::move(upsampler);
    m_upsampleSkipped = std::move(skipped);
    emit changed();
}

void SignalStatusController::reconcile(PlaybackSnapshot& snapshot) {
    const auto& path = snapshot.path;
    QStringList missing;
    for (const QString& processor : snapshot.processors) {
        if (!snapshot.reasons.contains(processor)) {
            missing.append(processor);
        }
    }
    QStringList stale;
    for (const QString& processor : m_settledProcessors) {
        if (snapshot.reasons.contains(processor) && !snapshot.processors.contains(processor)) {
            stale.append(processor);
        }
    }
    // DSD 重新調變（解碼與調變都有作用）：核心把三個速率寫成一項，用同一句才認得出來（AC-31-2）
    const bool remodulated =
        !path[PlaybackSnapshot::Decode].bypassed && !path[PlaybackSnapshot::Modulation].bypassed;
    const QString decode =
        remodulated ? remodulatedReason(path) : path[PlaybackSnapshot::Decode].detail;
    if (snapshot.bitPerfect && remodulated) {
        missing.prepend(decode);
    } else if (snapshot.bitPerfect) {
        // 處理器以外的段（DSD 轉 PCM、升頻、調變）有作用卻說位元完美：用那一段自己的說明
        for (const auto stage : {PlaybackSnapshot::Decode, PlaybackSnapshot::RateConversion,
                                 PlaybackSnapshot::Modulation}) {
            if (!path[stage].bypassed) {
                missing.append(path[stage].detail);
            }
        }
    }
    if (missing.isEmpty() && stale.isEmpty()) {
        m_settledProcessors = snapshot.processors;
        return;
    }
    for (const QString& processor : stale) {
        snapshot.reasons.removeAll(processor);
    }
    // 處理器排在 DSD 轉 PCM（或重新調變）之後、其他原因之前
    qsizetype at = !snapshot.reasons.isEmpty() && snapshot.reasons.constFirst() == decode ? 1 : 0;
    for (const QString& reason : missing) {
        snapshot.reasons.insert(at++, reason);
    }
    snapshot.bitPerfect = snapshot.reasons.isEmpty();
}

QVariantList SignalStatusController::path() const {
    QVariantList list;
    for (const SignalStage& stage : m_snapshot.path) {
        list.append(QVariantMap{
            {QStringLiteral("bypassed"), stage.bypassed},
            {QStringLiteral("detail"), stage.detail},
            {QStringLiteral("valid"), stage.format.isValid()},
            {QStringLiteral("rate"), stage.format.rate},
            {QStringLiteral("bits"), stage.format.bits},
            {QStringLiteral("channels"), stage.format.channels},
            {QStringLiteral("isFloat"), stage.format.isFloat},
            {QStringLiteral("dsdRate"), stage.format.dsdRate},
        });
    }
    return list;
}

QVariantMap SignalStatusController::lowInterference() const {
    const LowInterferenceStatus& status = m_snapshot.lowInterference;
    return {
        {QStringLiteral("memoryPlayback"), static_cast<int>(status.memoryPlayback)},
        {QStringLiteral("deferBackground"), static_cast<int>(status.deferBackground)},
        {QStringLiteral("deferredJobs"), status.deferredJobs},
        {QStringLiteral("powerThrottlingOff"), static_cast<int>(status.powerThrottlingOff)},
        {QStringLiteral("sleepPrevented"), static_cast<int>(status.sleepPrevented)},
        {QStringLiteral("priorityRaised"), static_cast<int>(status.priorityRaised)},
    };
}

QString SignalStatusController::memoryFallback() const {
    switch (m_snapshot.lowInterference.memoryFallback) {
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
    case MemoryFallback::None:
        break;
    }
    return {};
}

void SignalStatusController::setInstance(SignalStatusController* instance) {
    g_instance = instance;
}

SignalStatusController* SignalStatusController::create(QQmlEngine*, QJSEngine*) {
    auto* status = g_instance != nullptr ? g_instance : detail::signalStatus();
    Q_ASSERT_X(status, "SignalStatusController", "主程式要在建立 QML 引擎前呼叫 bindCoreServices");
    // 核心的 PlaybackService 擁有它，QML 的垃圾回收不能刪
    QJSEngine::setObjectOwnership(status, QJSEngine::CppOwnership);
    return status;
}

} // namespace auralis::ui
