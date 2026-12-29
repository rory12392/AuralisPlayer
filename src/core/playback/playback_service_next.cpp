// PlaybackService 的下一首：提供者（引擎在準備執行緒呼叫）、佇列改變時要不要撤回、
// 跳過開不了的曲目何時通知。
#include "playback/playback_service_impl.h"

#include <algorithm>
#include <utility>

namespace auralis::core {

// ---- 下一首提供者（引擎的準備執行緒） ----

std::optional<EngineTrack>
PlaybackServiceImpl::nextTrackAfter(quint64 token, const std::function<bool()>& cancelled) {
    const auto info = tokenInfo(token);
    if (!info) {
        return std::nullopt;
    }
    // 選下一首與記下選了哪首在同一把鎖裡（m_nextMutex 鎖著時呼叫）：佇列在這之後才改的話，
    // UI 執行緒一定比得出不同。已經作廢的那次不記，不會蓋掉重新開始播放時的清除
    const auto choose = [&]() -> std::optional<QueueEntry> {
        if (cancelled()) {
            return std::nullopt;
        }
        auto next = m_queue.nextAfter(info->entryId, true);
        m_askedNext = {token, info->entryId, next ? next->id : 0};
        return next;
    };
    std::unique_lock lock(m_nextMutex);
    auto next = choose();
    // 開不了的一首一首跳過，最多試整個佇列一輪
    for (qsizetype tries = m_queue.entries().size(); next && tries >= 0; --tries) {
        lock.unlock();
        // 不讀整個檔：大檔案會來不及接上，沒有先讀好的照一般方式開
        auto opened = openTrack(*next, 0, MemorySourceRegistry::Mode::CachedOnly, 0, cancelled);
        if (opened) {
            return std::move(opened).value();
        }
        lock.lock();
        if (cancelled()) {
            // 開檔的期間撤回或停止了：不標記、不通知，也不再往後試（真的輪到它時會再試一次）
            return std::nullopt;
        }
        m_queue.setUnplayable(next->id, true);
        // 目前這首可能還要播很久：等真的換過它才通知（notifySkipped）
        std::erase_if(m_skippedTracks, [&](const auto& it) { return it.entryId == next->id; });
        m_skippedTracks.push_back({next->id, next->track, opened.error().message});
        // 清單上的標記馬上更新；訊號一律在 UI 執行緒發
        QMetaObject::invokeMethod(this, [this] { emit queueChanged(); }, Qt::QueuedConnection);
        next = choose();
    }
    return std::nullopt;
}

// ---- 撤回（UI 執行緒） ----

void PlaybackServiceImpl::forgetAskedNext() {
    const std::lock_guard lock(m_nextMutex);
    m_askedNext = {};
}

bool PlaybackServiceImpl::askedNextOutdated() const {
    const std::lock_guard lock(m_nextMutex);
    if (m_askedNext.token == 0 || m_askedNext.token < m_token) {
        return false; // 還沒要過；或要到的那首已經在播了
    }
    const auto next = m_queue.nextAfter(m_askedNext.afterId, true);
    return (next ? next->id : 0) != m_askedNext.chosenId;
}

void PlaybackServiceImpl::afterQueueChange() {
    emit queueChanged();
    // 開始中（含從停止或暫停開始）預填可能已經照舊佇列預開了下一首
    if ((m_state == State::Playing || m_pendingEntry) && askedNextOutdated()) {
        m_engine.invalidateNextTrack();
    }
}

// ---- 跳過開不了的曲目的通知（UI 執行緒） ----

PlaybackServiceImpl::NextStep PlaybackServiceImpl::stepFrom(quint64 id, bool automatic) const {
    // 準備執行緒在同一把鎖裡標記開不了的：越過的和下一首一定對得上
    const std::lock_guard lock(m_nextMutex);
    NextStep step;
    step.next = m_queue.nextAfter(id, automatic);
    const int index = m_queue.indexOf(id);
    if (index < 0) {
        return step;
    }
    if (automatic && m_queue.repeat() == RepeatMode::One) {
        if (!step.next) {
            step.skipped << id; // 單曲循環重開它失敗
        }
        return step;
    }
    // 從 id 的下一項走到第一首開得了的，和 PlaybackQueue::nextAfter 同一個順序；
    // 重複全部時走完一圈都沒有的話 id 自己也算
    const QList<QueueEntry> entries = m_queue.entries();
    const qsizetype size = entries.size();
    const bool wraps = m_queue.repeat() == RepeatMode::All;
    for (qsizetype i = 1; i <= size && (wraps || index + i < size); ++i) {
        const QueueEntry& entry = entries.at((index + i) % size);
        if (!entry.unplayable) {
            break;
        }
        step.skipped << entry.id;
    }
    return step;
}

void PlaybackServiceImpl::notifySkipped(const QList<quint64>& ids) {
    for (const quint64 id : ids) {
        const auto skipped = takeSkipped(id);
        // 已經移出佇列的不用再說；沒有記下的是之前通知過的
        if (skipped && m_queue.entry(id)) {
            emit trackSkipped(skipped->track, skipped->reason);
        }
    }
}

std::optional<PlaybackServiceImpl::SkippedTrack> PlaybackServiceImpl::takeSkipped(quint64 id) {
    const std::lock_guard lock(m_nextMutex);
    const auto it = std::find_if(m_skippedTracks.begin(), m_skippedTracks.end(),
                                 [id](const SkippedTrack& track) { return track.entryId == id; });
    if (it == m_skippedTracks.end()) {
        return std::nullopt;
    }
    SkippedTrack taken = std::move(*it);
    m_skippedTracks.erase(it);
    return taken;
}

void PlaybackServiceImpl::startNextAfter(quint64 id) {
    const NextStep step = stepFrom(id, true);
    notifySkipped(step.skipped);
    startEntry(step.next, 0, true);
}

} // namespace auralis::core
