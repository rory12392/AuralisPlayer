// PlaybackService：建立、輸出後端、開始播放的結果、輪詢引擎與狀態。其他部分各自一個檔：
// 佇列操作 playback_service_queue.cpp、傳輸控制 playback_service_transport.cpp、
// 開始播放的要求與開檔 playback_service_tracks.cpp、輸出切換 playback_service_output.cpp。
#include "playback/playback_service_impl.h"

#include <QLoggingCategory>

#include <algorithm>
#include <random>

Q_LOGGING_CATEGORY(lcPlayback, "auralis.playback")

namespace auralis::core {

namespace {

/// 位置訊號的間隔（毫秒）。
constexpr int kPollMs = 50;

} // namespace

PlaybackServiceImpl::PlaybackServiceImpl(SourceRegistryImpl& sources, OutputRegistryImpl& outputs,
                                         ProcessorChainImpl& processors, QObject* parent)
    : PlaybackServiceImpl(sources, outputs, processors, std::random_device{}(), parent) {}

PlaybackServiceImpl::PlaybackServiceImpl(SourceRegistryImpl& sources, OutputRegistryImpl& outputs,
                                         ProcessorChainImpl& processors, quint32 seed,
                                         QObject* parent)
    : PlaybackService(parent), m_sources(sources), m_outputs(outputs), m_processors(processors),
      m_queue(seed), m_memory(sources), m_engine(processors) {
    m_timer.setInterval(kPollMs);
    connect(&m_timer, &QTimer::timeout, this, &PlaybackServiceImpl::poll);
    m_starter = std::thread([this] { starterLoop(); });
}

PlaybackServiceImpl::~PlaybackServiceImpl() {
    quitStarter();
    m_engine.stop();
}

void PlaybackServiceImpl::shutdown() {
    if (!m_starter.joinable()) {
        return;
    }
    quitStarter();
    m_starting = false; // 引擎回到這裡手上；還沒處理的結果序號已經不同，晚到會丟掉
    stop();
    // 引擎停止時不等準備執行緒：換掉提供者才會等它手上那次開檔回來
    m_engine.setNextTrackProvider(nullptr);
    m_memory.join();
}

void PlaybackServiceImpl::quitStarter() {
    if (!m_starter.joinable()) {
        return; // shutdown() 收過了
    }
    {
        // 關程式：還沒開始的要求丟掉，做到一半的在下一個檢查點放棄；
        // 開檔本身不能中斷，所以最多等一次開檔
        const std::lock_guard lock(m_startMutex);
        m_quit = true;
        m_job.reset();
        ++m_startSeq;
    }
    m_memory.close(); // 兩條執行緒讀進記憶體的都在下一塊（4 MiB）之前放棄
    m_startWake.notify_all();
    m_starter.join();
}

void PlaybackServiceImpl::setOutputBackend(std::unique_ptr<IOutputBackend> backend) {
    stop();
    // 背景執行緒可能還拿著原本的後端：等它停好才換
    waitForStart();
    m_backend = std::move(backend);
    m_choice = {};
}

IOutputBackend* PlaybackServiceImpl::ensureBackend() {
    if (m_backend) {
        return m_backend.get();
    }
    // 輸出選擇（輸出面板）之前的預設：第一個輸出路徑（WASAPI 獨占）的第一個裝置
    for (const auto& factory : m_outputs.factories()) {
        const QList<OutputDevice> devices = factory->devices();
        if (devices.isEmpty()) {
            continue;
        }
        auto created = factory->create(devices.constFirst().id);
        if (created) {
            m_backend = std::move(created).value();
            m_choice = {factory->name(), devices.constFirst().id, devices.constFirst().name};
            emit outputPathChanging(m_choice.backend);
            return m_backend.get();
        }
        qCWarning(lcPlayback).noquote() << "建立輸出失敗：" << created.error().message;
    }
    return nullptr;
}

// ---- 開始、輪詢、結束（UI 執行緒） ----

void PlaybackServiceImpl::markUnplayable(const QueueEntry& entry, const QString& reason) {
    qCWarning(lcPlayback).noquote() << "無法播放：" << entry.track.path << reason;
    m_queue.setUnplayable(entry.id, true);
    takeSkipped(entry.id); // 現在就通知：之前記下的不再補發
    emit trackSkipped(entry.track, reason);
}

void PlaybackServiceImpl::finishStart(const StartResult& result) {
    if (result.seq != m_startSeq.load()) {
        return; // 之後又送了要求：這個結果作廢，引擎由後來的要求處理
    }
    m_starting = false;
    m_pendingEntry.reset();
    if (!result.entry) {
        setEngineInUse(false); // 只停止
        releaseMemory();       // 送出停止之後才讀完的
        return;
    }
    const QueueEntry& entry = *result.entry;
    if (!m_queue.entry(entry.id)) {
        // 開檔期間這首被移出佇列（清空佇列時它還不是目前曲目）
        stop();
        emit queueChanged();
        return;
    }
    if (result.openError) {
        skipAndContinue(entry, result.openError->message);
        return;
    }
    if (result.startError) {
        if (result.errorKind == OutputErrorKind::FormatNotSupported || result.dsdRejected) {
            // 裝置不支援這個格式，或 DSD 包裝器和這個輸出路徑不相容：跳過這首（AC-02-2）
            skipAndContinue(entry, result.startError->message);
            return;
        }
        stopWithError(deviceErrorText(result.errorKind, *result.startError));
        return;
    }
    const TokenInfo info = tokenInfo(result.token).value_or(TokenInfo{});
    m_token = result.token;
    m_sourceRate = info.sourceRate;
    m_durationMs = info.durationMs;
    m_outputRate = framesPerSecond(result.outputFormat);
    m_converterGeneration = m_engine.rateConverterGeneration();
    m_redoGeneration = m_engine.processorRedoGeneration();
    if (result.seq == m_redoSeq) {
        m_lastRedoRestart = std::chrono::steady_clock::now();
    }
    m_activeBuffering = result.buffering;
    m_deviceBufferUsed = result.deviceBufferUsed;
    m_outputError.clear();
    m_queue.setCurrent(entry.id);
    beginSnapshot();
    setState(State::Playing);
    emit playStarted(result.offsetMs > 0);
    emit trackChanged();
    emit queueChanged();
    setPosition(result.offsetMs);
    updateOutputStatus();
    m_timer.start();
}

void PlaybackServiceImpl::poll() {
    if (m_state != State::Playing || m_starting) {
        return;
    }
    collectSnapshot();
    if (const auto failure = m_engine.outputError()) {
        // 裝置被拔除或被佔用（AC-02-4）：停止並留下原因，裝置恢復後可以再按播放
        stopWithError(deviceErrorText(failure->kind, failure->error));
        return;
    }
    if (checkRateConverter() || checkProcessorRedo()) {
        return; // 從目前位置重開了
    }
    const PlaybackEngine::Position position = m_engine.position();
    if (position.token != m_token) {
        onTokenChanged(position.token);
        if (m_token != position.token) {
            return; // 照佇列重來了
        }
    }
    if (m_outputRate > 0) {
        setPosition(position.frames * 1000 / m_outputRate);
    }
    updateOutputStatus();
    if (m_engine.isFinished()) {
        onFinished();
        return; // 播完了：緩衝大小改了也不用重開，下一次播放就用新值
    }
    updatePreload();
    checkBuffering(position.ended);
}

void PlaybackServiceImpl::onTokenChanged(quint64 token) {
    const auto info = tokenInfo(token);
    const auto current = m_queue.current();
    const NextStep step = current ? stepFrom(current->id, true) : NextStep{};
    if (!info || !step.next || step.next->id != info->entryId) {
        // 已經寫進緩衝、來不及撤回的下一首和現在的佇列不符（使用者在曲目最後、一個解碼超前的
        // 長度之內改了佇列）：照佇列重來
        notifySkipped(step.skipped);
        startEntry(step.next, 0, true);
        return;
    }
    m_token = token;
    m_sourceRate = info->sourceRate;
    m_durationMs = info->durationMs;
    m_outputRate = framesPerSecond(m_engine.status().outputFormat);
    m_queue.setCurrent(info->entryId);
    {
        // 聽過的 token 不會再用到（token 只增不減）
        const std::lock_guard lock(m_tokenMutex);
        std::erase_if(m_tokens, [token](const auto& item) { return item.first < token; });
    }
    releaseMemory();
    emit playStarted(false);
    emit trackChanged();
    emit queueChanged();
    notifySkipped(step.skipped); // 真的越過了開不了的
}

void PlaybackServiceImpl::onFinished() {
    const auto error = m_engine.decodeError();
    if (!error) {
        const auto current = m_queue.current();
        startNextAfter(current ? current->id : 0);
        return;
    }
    // 解碼中途失敗，或換格式時重開裝置失敗（position().token 是開不了的那首）
    const OutputErrorKind kind = m_backend ? m_backend->lastErrorKind() : OutputErrorKind::Other;
    if (kind == OutputErrorKind::DeviceBusy || kind == OutputErrorKind::DeviceLost) {
        stopWithError(deviceErrorText(kind, *error));
        return;
    }
    const auto info = tokenInfo(m_engine.position().token);
    const auto failed = info ? m_queue.entry(info->entryId) : std::nullopt;
    if (!failed) {
        stop();
        return;
    }
    markUnplayable(*failed, error->message);
    startNextAfter(failed->id);
}

void PlaybackServiceImpl::stopEngine() {
    haltEngine();
    if (!m_starting) {
        setEngineInUse(false); // 還在背景執行緒手上時，等只停止的要求做完（finishStart）
    }
}

void PlaybackServiceImpl::setEngineInUse(bool inUse) {
    if (inUse != m_engineInUse) {
        m_engineInUse = inUse;
        emit engineInUseChanged(inUse);
    }
}

void PlaybackServiceImpl::haltEngine() {
    m_timer.stop();
    yieldPreload({});
    m_pendingEntry.reset();
    if (m_starting) {
        // 引擎在背景執行緒手上：送一個只停止的要求，手上的開始也在下一個檢查點放棄，UI 不等
        postJob(StartJob{});
        return;
    }
    freezeSnapshot();
    m_engine.stop();
}

void PlaybackServiceImpl::fadeOutEngine() {
    // 只淡出、停止的要求；接著 startEntry() 送的要求取代它時，還沒開始的淡出由那個要求做
    StartJob job;
    job.fadeOut = true;
    postJob(std::move(job));
}

void PlaybackServiceImpl::stopWithError(const QString& error) {
    qCWarning(lcPlayback).noquote() << "播放停止：" << error;
    stopEngine();
    m_outputError = error;
    setState(State::Stopped);
    updateOutputStatus();
}

void PlaybackServiceImpl::setState(State state) {
    if (state == State::Stopped) {
        m_session.end(); // 這次播放到這裡為止
    }
    const bool changed = state != m_state;
    m_state = state;
    releaseMemory(); // 停止時引擎已經停了，或交給背景執行緒停；開始時放掉開檔途中關閉設定的
    if (changed) {
        emit stateChanged(state);
    }
}

void PlaybackServiceImpl::setPosition(qint64 positionMs) {
    m_positionMs = positionMs;
    emit positionChanged(positionMs);
}

void PlaybackServiceImpl::updateOutputStatus() {
    OutputStatus status;
    bool hasVolume = false;
    qsizetype volumeAt = -1;
    bool volumeAvailable = true;
    RateConversionStatus rate;
    if (!m_starting && m_engine.isPlaying()) {
        const PlaybackEngine::Status engine = m_engine.status();
        rate = engine.rate;
        status.backend = engine.backend;
        status.sourceFormat = engine.sourceFormat;
        status.deviceFormat = engine.deviceFormat;
        status.bitPerfect = engine.bitPerfect;
        status.reasons = engine.reasons;
        hasVolume = !engine.volumeReason.isEmpty();
        volumeAt = engine.volumeAt;
        volumeAvailable = engine.volumeAvailable;
    } else if (m_state != State::Stopped) {
        // 暫停時裝置關著、換首開檔途中引擎在背景執行緒手上：顯示之前的狀態，
        // 只有音量那一項跟著現在的設定
        status = m_output;
        volumeAvailable = m_volumeAvailable;
        rate = m_rateStatus;
        // 音量那一項不一定在最後（輸出端的原因排在它後面，T-194）：照記下的位置換掉或插入
        volumeAt = m_outputVolumeAt;
        if (m_outputHasVolume) {
            status.reasons.removeAt(volumeAt);
        }
        hasVolume = volumeAt >= 0 && volumeAvailable && m_engine.volume() != 100;
        if (hasVolume) {
            status.reasons.insert(volumeAt, volumeReasonText(m_engine.volume()));
        }
        status.bitPerfect = status.reasons.isEmpty();
    }
    m_outputVolumeAt = volumeAt;
    m_outputHasVolume = hasVolume;
    status.error = m_outputError;
    if (!(status == m_output)) {
        m_output = status;
        emit outputStatusChanged(status);
    }
    if (volumeAvailable != m_volumeAvailable) {
        m_volumeAvailable = volumeAvailable;
        emit volumeAvailableChanged(volumeAvailable);
    }
    if (!(rate == m_rateStatus)) {
        m_rateStatus = rate;
        emit rateConversionChanged(rate);
    }
}

void PlaybackServiceImpl::setVolume(int percent) {
    const int clamped = std::clamp(percent, 0, 100);
    if (clamped == m_engine.volume()) {
        return;
    }
    m_engine.setVolume(clamped);
    emit volumeChanged(clamped);
    // 輸出狀態的「音量 n%」立刻跟上，不等下一次輪詢
    updateOutputStatus();
}

QString PlaybackServiceImpl::volumeUnavailableReason() const {
    return m_volumeAvailable ? QString() : tr("DSD 直通時無法調整音量");
}

} // namespace auralis::core
