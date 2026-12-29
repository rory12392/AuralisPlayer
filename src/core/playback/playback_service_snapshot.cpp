// PlaybackService 的狀態快照（US-37 AC-37-4、US-32 AC-32-6）：這次播放的累計與組成快照。
#include "audio/playback_engine_snapshot.h"
#include "playback/playback_service_impl.h"

#include <QLoggingCategory>

#include <algorithm>

Q_DECLARE_LOGGING_CATEGORY(lcPlayback)

namespace auralis::core {

// ---- 這次播放的累計 ----

void PlaybackSession::begin(qint64 underrunsBefore) {
    *this = {};
    m_active = true;
    m_underrunsBefore = underrunsBefore;
    m_history.append(-1);
}

void PlaybackSession::advance(qint64 elapsedMs, double lowestMs, qint64 underrunsTotal) {
    if (!m_active) {
        return;
    }
    const qint64 underruns = underrunsTotal - m_underrunsBefore;
    if (underruns > m_underruns) {
        // 欠載就是緩衝空了；刻意排空期間發生的也算
        lowestMs = 0;
        m_underruns = underruns;
    }
    const auto lower = [lowestMs](double& value) {
        if (lowestMs >= 0) {
            value = value < 0 ? lowestMs : std::min(value, lowestMs);
        }
    };
    lower(m_lowestMs);
    lower(m_history.last());
    const qint64 slotBefore = m_playedMs / kSlotMs;
    m_playedMs += elapsedMs;
    // 一次跨過很多格時（輪詢停了很久）只留得下最近的幾格
    const qint64 newSlots = std::min<qint64>(m_playedMs / kSlotMs - slotBefore, kMaxSlots);
    for (qint64 i = 0; i < newSlots; ++i) {
        m_history.append(-1);
    }
    if (m_history.size() > kMaxSlots) {
        m_history.remove(0, m_history.size() - kMaxSlots);
    }
}

// ---- 快照 ----

void PlaybackServiceImpl::beginSnapshot() {
    if (!m_session.isActive()) {
        m_session.begin(m_engine.underrunsBeforePlay());
        m_underrunLog = {};
    }
    m_sessionTick = std::chrono::steady_clock::now();
    m_snapshotLive = true;
}

void PlaybackServiceImpl::collectSnapshot() {
    if (!m_snapshotLive) {
        return;
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - m_sessionTick);
    m_sessionTick += elapsed; // 不到 1 毫秒的留到下一次，不會越差越多
    m_session.advance(elapsed.count(), m_engine.takeLowestBufferMs(),
                      m_engine.underrunsBeforePlay() + m_engine.underruns());
    logUnderruns(false);
}

void PlaybackServiceImpl::freezeSnapshot() {
    if (!m_snapshotLive) {
        return;
    }
    collectSnapshot();
    logUnderruns(true);
    m_lastSnapshot = liveSnapshot();
    m_snapshotLive = false;
}

void PlaybackServiceImpl::logUnderruns(bool stopping) {
    if (m_underrunLog.isNew(m_session.underruns())) {
        const auto current = m_queue.current();
        m_underrunLog.add(m_session.underruns(),
                          {.track = current ? current->track : TrackRef{},
                           .positionMs = m_positionMs,
                           .output = m_output.backend,
                           .bufferMs = m_engine.bufferLevel().fullMs,
                           .deviceBufferMs = m_engine.status().deviceBufferMs});
    }
    const auto line =
        stopping ? m_underrunLog.flush(m_sessionTick) : m_underrunLog.take(m_sessionTick);
    if (line) {
        qCWarning(lcPlayback).noquote() << *line;
    }
}

PlaybackSnapshot PlaybackServiceImpl::liveSnapshot() const {
    PlaybackSnapshot snapshot;
    const PlaybackEngine::Status status = m_engine.status();
    fillSignalPath(snapshot, status);
    snapshot.deviceBufferMs = status.deviceBufferMs;
    snapshot.deviceBufferFellBack = status.deviceBufferFellBack;
    const PlaybackEngine::BufferLevel level = m_engine.bufferLevel();
    snapshot.bufferMs = level.currentMs;
    snapshot.bufferFullMs = level.fullMs;
    snapshot.bufferLowestMs = m_session.lowestMs();
    snapshot.bufferHistoryMs = m_session.history();
    snapshot.underruns = m_session.underruns();
    snapshot.playedMs = m_session.playedMs();
    return snapshot;
}

PlaybackSnapshot PlaybackServiceImpl::snapshot() const {
    if (m_state == State::Stopped) {
        return {};
    }
    // 開始中的要求還沒回來、暫停時引擎不歸這裡或已經停了：給上一次的值
    PlaybackSnapshot snapshot = m_snapshotLive ? liveSnapshot() : m_lastSnapshot;
    snapshot.state = m_state == State::Paused ? PlaybackSnapshot::State::Paused
                                              : PlaybackSnapshot::State::Playing;
    if (!m_snapshotLive) {
        // 暫停中、換首開檔途中改音量時原因會跟著變
        snapshot.bitPerfect = m_output.bitPerfect;
        snapshot.reasons = m_output.reasons;
    }
    fillMemoryStatus(snapshot.lowInterference);
    if (m_lowInterferenceSource) {
        m_lowInterferenceSource(snapshot.lowInterference);
    }
    return snapshot;
}

} // namespace auralis::core
