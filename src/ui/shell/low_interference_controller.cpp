#include "shell/low_interference_controller.h"

#include "platform/playback_system_guard.h"
#include "playback/playback_activity.h"
#include "shell/core_bindings.h"
#include "shell/signal_status_controller.h"

#include <auralis/job_runner.h>
#include <auralis/playback_service.h>

#include <QJSEngine>

#include <utility>

namespace auralis::ui {

namespace {

LowInterferenceStatus::Item toItem(bool on) {
    return on ? LowInterferenceStatus::Item::On : LowInterferenceStatus::Item::Off;
}

} // namespace

LowInterferenceController::LowInterferenceController(JobRunner& runner, QObject* parent)
    : QObject(parent), m_runner(runner), m_deferredCount(runner.deferredCount()) {
    connect(&runner, &JobRunner::deferredCountChanged, this, [this] {
        // 從工作執行緒排隊來的通知可能是舊的，讀現在的值
        const int count = m_runner.deferredCount();
        if (count != m_deferredCount) {
            m_deferredCount = count;
            emit deferredCountChanged();
            updateDeferredText();
            updateTexts();
        }
    });
    updateTexts();
}

void LowInterferenceController::attach(const Sources& sources) {
    m_sources = {sources.settings, sources.playback, sources.signalStatus,
                 sources.guard,    sources.system,   sources.background};
    m_setMemoryPlayback = sources.setMemoryPlayback;
    m_trackLimitMiB = memoryPlaybackLimitMiB();
    if (sources.settings) {
        connect(sources.settings, &core::LowInterferenceSettings::changed, this, [this] {
            applyMemoryPlayback();
            updateDeferring();
            emit settingsChanged();
            updateTexts();
        });
    }
    if (sources.background) {
        connect(sources.background, &core::PlaybackActivity::activeChanged, this,
                &LowInterferenceController::updateDeferring);
    }
    if (sources.playback) {
        connect(sources.playback, &PlaybackService::stateChanged, this,
                [this](PlaybackService::State state) {
                    if (state == PlaybackService::State::Playing) {
                        m_trackLimitMiB = memoryPlaybackLimitMiB();
                    }
                    updateDeferredText();
                    updateTexts();
                });
        connect(sources.playback, &PlaybackService::trackChanged, this,
                [this] { m_trackLimitMiB = memoryPlaybackLimitMiB(); });
    }
    if (sources.signalStatus) {
        connect(sources.signalStatus, &SignalStatusController::changed, this,
                &LowInterferenceController::updateTexts);
    }
    applyMemoryPlayback();
    updateDeferring();
    emit settingsChanged();
    updateTexts();
}

void LowInterferenceController::applyMemoryPlayback() {
    if (!m_setMemoryPlayback || !m_sources.settings) {
        return;
    }
    const std::pair wanted{effective(Item::MemoryPlayback),
                           qint64{memoryPlaybackLimitMiB()} * 1024 * 1024};
    if (m_appliedMemory != wanted) {
        m_appliedMemory = wanted;
        m_setMemoryPlayback(wanted.first, wanted.second);
    }
}

void LowInterferenceController::setDeferring(bool on) {
    m_runner.setDeferring(on);
    const int limit = on ? kDeferringFrameRate : 0;
    if (limit != m_frameRateLimit) {
        m_frameRateLimit = limit;
        emit frameRateLimitChanged();
        updateTexts();
    }
}

void LowInterferenceController::updateDeferring() {
    setDeferring(m_sources.background && m_sources.background->active() &&
                 effective(Item::DeferBackground));
}

void LowInterferenceController::fillStatus(LowInterferenceStatus& status) const {
    if (m_sources.background) {
        status.deferBackground = toItem(deferring());
        status.deferredJobs = m_deferredCount;
    }
    if (m_sources.guard) {
        const core::PlaybackSystemGuard::Status system = m_sources.guard->status();
        status.powerThrottlingOff = toItem(system.powerThrottlingOff.active);
        status.sleepPrevented = toItem(system.preventSleep.active);
        // 優先權是向系統讀回的：使用者自己調高時，沒有要這裡調高也會是真
        status.priorityRaised =
            toItem(system.raisePriority.active && effective(Item::RaisePriority) &&
                   m_sources.system && m_sources.system->active());
    }
}

UiCommand LowInterferenceController::modeCommand() {
    UiCommand command;
    command.id = QStringLiteral("playback/low-interference");
    command.title = tr("低干擾模式");
    command.aliases = {QStringLiteral("low interference")};
    command.order = 20;
    command.run = [this] {
        setMode(!mode());
    };
    command.value = [this] {
        return mode() ? tr("開啟") : tr("關閉");
    };
    return command;
}

void LowInterferenceController::updateTexts() {
    LowInterferenceInput input;
    if (m_sources.playback) {
        switch (m_sources.playback->state()) {
        case PlaybackService::State::Playing:
            input.state = PlaybackSnapshot::State::Playing;
            break;
        case PlaybackService::State::Paused:
            input.state = PlaybackSnapshot::State::Paused;
            break;
        case PlaybackService::State::Stopped:
            break;
        }
    }
    // 不用 SignalStatus 上次讀到的：剛改設定時它最多慢 0.25 秒，會閃一下「沒有生效」
    fillStatus(input.status);
    input.mode = mode();
    input.memoryPlayback = effective(Item::MemoryPlayback);
    input.memoryLimitMiB = m_trackLimitMiB;
    input.deferBackground = effective(Item::DeferBackground);
    input.powerThrottlingOff = effective(Item::PowerThrottlingOff);
    input.preventSleep = effective(Item::PreventSleep);
    input.raisePriority = effective(Item::RaisePriority);
    input.requestedDeviceBufferMs = deviceBufferMs();
    if (m_sources.signalStatus) {
        // 記憶體播放由播放服務填，只有快照裡有
        input.status.memoryPlayback =
            static_cast<LowInterferenceStatus::Item>(m_sources.signalStatus->lowInterference()
                                                         .value(QStringLiteral("memoryPlayback"))
                                                         .toInt());
        input.memoryFallback = m_sources.signalStatus->memoryFallback();
        input.bufferFullMs = m_sources.signalStatus->bufferFullMs();
        input.deviceBufferMs = m_sources.signalStatus->deviceBufferMs();
        input.deviceBufferFellBack = m_sources.signalStatus->deviceBufferFellBack();
        input.underruns = m_sources.signalStatus->underruns();
    }
    LowInterferenceTexts texts = lowInterferenceTexts(input);
    if (!(texts == m_texts)) {
        m_texts = std::move(texts);
        emit textsChanged();
    }
}

void LowInterferenceController::updateDeferredText() {
    QString text;
    if (m_deferredCount > 0) {
        const bool playing =
            m_sources.playback && m_sources.playback->state() == PlaybackService::State::Playing;
        text = (playing ? tr("播放中，已暫緩 %1 項背景工作") : tr("已暫緩 %1 項背景工作"))
                   .arg(m_deferredCount);
    }
    if (text != m_deferredText) {
        m_deferredText = text;
        emit deferredTextChanged();
    }
}

void LowInterferenceController::setMode(bool on) {
    if (m_sources.settings) {
        m_sources.settings->setMode(on);
    }
}

bool LowInterferenceController::setting(Item item) const {
    return m_sources.settings && m_sources.settings->setting(item);
}

void LowInterferenceController::setSetting(Item item, bool on) {
    if (m_sources.settings) {
        m_sources.settings->setSetting(item, on);
    }
}

bool LowInterferenceController::effective(Item item) const {
    return m_sources.settings && m_sources.settings->effective(item);
}

int LowInterferenceController::memoryPlaybackLimitMiB() const {
    return m_sources.settings ? m_sources.settings->memoryPlaybackLimitMiB() : 2048;
}

void LowInterferenceController::setMemoryPlaybackLimitMiB(int value) {
    if (m_sources.settings) {
        m_sources.settings->setMemoryPlaybackLimitMiB(value);
    }
}

int LowInterferenceController::decodeAheadMs() const {
    return m_sources.settings ? m_sources.settings->decodeAheadMs() : 500;
}

void LowInterferenceController::setDecodeAheadMs(int value) {
    if (m_sources.settings) {
        m_sources.settings->setDecodeAheadMs(value);
    }
}

int LowInterferenceController::deviceBufferMs() const {
    return m_sources.settings ? m_sources.settings->deviceBufferMs() : 0;
}

void LowInterferenceController::setDeviceBufferMs(int value) {
    if (m_sources.settings) {
        m_sources.settings->setDeviceBufferMs(value);
    }
}

LowInterferenceController* LowInterferenceController::create(QQmlEngine*, QJSEngine*) {
    auto* controller = detail::lowInterference();
    Q_ASSERT_X(controller, "LowInterferenceController",
               "主程式要在建立 QML 引擎前呼叫 bindCoreServices");
    // 核心的 JobRunner 擁有它，QML 的垃圾回收不能刪
    QJSEngine::setObjectOwnership(controller, QJSEngine::CppOwnership);
    return controller;
}

} // namespace auralis::ui
