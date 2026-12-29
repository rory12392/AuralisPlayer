// PlaybackService：開檔與 token 登記、送出開始播放的要求、開始播放的背景執行緒。
#include "playback/playback_service_impl.h"

#include "library/cue_tracks.h"

namespace auralis::core {

Result<EngineTrack> PlaybackServiceImpl::openTrack(const QueueEntry& entry, qint64 offsetMs,
                                                   MemorySourceRegistry::Mode mode, quint64 readId,
                                                   const std::function<bool()>& cancelled) {
    TokenInfo info;
    // 整檔或 CUE 區段（身分是 .cue 路徑加軌號）都由核心的 openTrack 開好
    auto opened = m_memory.isOn() ? m_memory.open(entry.track, mode, readId, cancelled, info.memory)
                                  : core::openTrack(entry.track, m_sources);
    if (!opened) {
        return opened.error();
    }
    EngineTrack track = std::move(opened).value();
    info.entryId = entry.id;
    info.sourceRate = framesPerSecond(track.source->format());
    // 長度是這一段的長度：到檔尾的區段用音源長度扣掉起點
    const qint64 sourceLength = track.source->lengthFrames();
    const qint64 length = track.endFrame >= 0 ? track.endFrame - track.startFrame
                          : sourceLength >= 0 ? sourceLength - track.startFrame
                                              : -1;
    if (info.sourceRate > 0) {
        info.durationMs = length >= 0 ? length * 1000 / info.sourceRate : -1;
        track.offsetFrame = offsetMs * info.sourceRate / 1000;
    }
    const std::lock_guard lock(m_tokenMutex);
    track.token = m_nextToken++;
    m_tokens.emplace(track.token, info);
    return track;
}

std::optional<PlaybackServiceImpl::TokenInfo> PlaybackServiceImpl::tokenInfo(quint64 token) const {
    const std::lock_guard lock(m_tokenMutex);
    const auto it = m_tokens.find(token);
    if (it == m_tokens.end()) {
        return std::nullopt;
    }
    return it->second;
}

// ---- 送出開始播放的要求（UI 執行緒） ----

void PlaybackServiceImpl::startEntry(std::optional<QueueEntry> entry, qint64 offsetMs,
                                     bool automatic) {
    m_startTries = m_queue.entries().size();
    m_automaticStart = automatic;
    requestStart(std::move(entry), offsetMs);
}

void PlaybackServiceImpl::requestStart(std::optional<QueueEntry> entry, qint64 offsetMs) {
    m_timer.stop();
    if (!entry || m_startTries < 0) {
        stop();
        emit queueChanged();
        return;
    }
    if (!m_starter.joinable()) {
        return; // shutdown() 之後：模組正在收，不再開始
    }
    // 選預設輸出（會發 outputPathChanging，模組在這裡換 DSD 包裝器）留在 UI 執行緒，之後才讀包裝器
    IOutputBackend* backend = ensureBackend();
    if (!backend) {
        stopWithError(tr("沒有可用的輸出裝置"));
        return;
    }
    yieldPreload(entry);
    m_pendingEntry = entry;
    m_pendingOffset = offsetMs;
    StartJob job;
    const bool sameTrack = tokenInfo(m_token).value_or(TokenInfo{}).entryId == entry->id;
    if (m_automaticStart || m_switchingOutput || (sameTrack && m_state == State::Playing)) {
        // 自動接續、播放中重開、換輸出（UI 執行緒在等）：不為了讀進記憶體而停在那裡
        job.memoryMode = MemorySourceRegistry::Mode::CachedOnly;
    }
    job.entry = std::move(entry);
    job.offsetMs = offsetMs;
    job.backend = backend;
    job.dsdSink = m_outputs.dsdSink();
    job.dsdToPcm = m_outputs.dsdToPcm();
    job.buffering = m_buffering;
    setEngineInUse(true); // 當掉標記要在背景執行緒碰到外掛之前寫好（AC-25-3）
    postJob(std::move(job));
}

void PlaybackServiceImpl::skipAndContinue(const QueueEntry& entry, const QString& reason) {
    markUnplayable(entry, reason);
    --m_startTries;
    const NextStep step = stepFrom(entry.id, true);
    notifySkipped(step.skipped);
    requestStart(step.next, 0);
}

// ---- 開始播放的背景執行緒 ----

void PlaybackServiceImpl::postJob(StartJob job) {
    freezeSnapshot(); // 引擎接著歸背景執行緒
    job.readId = m_memory.startReading(job.entry ? std::optional(job.entry->track) : std::nullopt);
    {
        const std::lock_guard lock(m_startMutex);
        job.seq = ++m_startSeq;
        // 被取代的還沒開始淡出：留給這一個，不然會在有聲音的地方直接切斷
        job.fadeOut = job.fadeOut || (m_job && m_job->fadeOut);
        m_job = std::move(job);
    }
    m_startWake.notify_one();
    m_starting = true;
}

void PlaybackServiceImpl::starterLoop() {
    std::unique_lock lock(m_startMutex);
    for (;;) {
        m_startWake.wait(lock, [this] { return m_quit || m_job.has_value(); });
        if (m_quit) {
            return;
        }
        StartJob job = std::move(*m_job);
        m_job.reset();
        m_jobRunning = true;
        lock.unlock();
        StartResult result = runJob(std::move(job));
        lock.lock();
        m_jobRunning = false;
        m_results.push_back(std::move(result));
        m_startIdle.notify_all();
        // 結果在 UI 執行緒處理；服務先解構時 Qt 丟掉這個呼叫
        QMetaObject::invokeMethod(this, [this] { drainStartResults(); }, Qt::QueuedConnection);
    }
}

PlaybackServiceImpl::StartResult PlaybackServiceImpl::runJob(StartJob job) {
    StartResult result;
    result.seq = job.seq;
    result.entry = job.entry;
    result.offsetMs = job.offsetMs;
    if (job.fadeOut) {
        m_engine.fadeOut(); // 已經被取代也要做：之後不論做什麼，舊的聲音都不能直接切斷
    }
    // 先停：之後換 DSD 包裝器、開新音源時不會和解碼執行緒同時碰引擎
    m_engine.stop();
    forgetAskedNext(); // 停好之後才清：停止前要的那次已經作廢，不會再記下
    const auto cancelled = [this, seq = job.seq] {
        return m_startSeq.load() != seq;
    };
    if (!job.entry || cancelled()) {
        return result;
    }
    auto opened = openTrack(*job.entry, job.offsetMs, job.memoryMode, job.readId, cancelled);
    if (!opened) {
        result.openError = opened.error();
        return result;
    }
    if (cancelled()) {
        return result;
    }
    result.token = opened.value().token;
    m_engine.setDsdSink(std::move(job.dsdSink));
    m_engine.setDsdToPcm(std::move(job.dsdToPcm));
    m_engine.setNextTrackProvider(this);
    m_engine.setDecodeAheadMs(job.buffering.decodeAheadMs);
    result.buffering = job.buffering;
    result.deviceBufferUsed = job.backend->setDeviceBufferMs(job.buffering.deviceBufferMs);
    auto started = m_engine.play(std::move(opened).value(), *job.backend, cancelled);
    if (!started) {
        result.startError = started.error();
        result.errorKind = job.backend->lastErrorKind();
        result.dsdRejected = m_engine.dsdPathRejected();
        return result;
    }
    result.outputFormat = started.value().outputFormat;
    return result;
}

void PlaybackServiceImpl::drainStartResults() {
    std::deque<StartResult> results;
    {
        const std::lock_guard lock(m_startMutex);
        results.swap(m_results);
    }
    for (const StartResult& result : results) {
        finishStart(result);
    }
}

void PlaybackServiceImpl::waitForStart() {
    while (m_starting) {
        {
            std::unique_lock lock(m_startMutex);
            m_startIdle.wait(lock, [this] { return !m_job && !m_jobRunning; });
        }
        // 處理結果時可能又送出下一首（跳過開不了的），所以再等一輪
        drainStartResults();
    }
}

} // namespace auralis::core
