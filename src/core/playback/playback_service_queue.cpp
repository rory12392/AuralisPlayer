// PlaybackService 的佇列操作（AC-11-2）：取代、接著播放、加到最後、移出、排序、清空、隨機、重複。
// 佇列在引擎預開下一首之後改變時，撤回引擎手上的那首（afterQueueChange），
// 讓無縫接續照新的佇列走。
#include "playback/playback_service_impl.h"

#include <unordered_set>

namespace auralis::core {

void PlaybackServiceImpl::playFrom(const QList<TrackRef>& tracks, int index) {
    m_queue.replace(tracks, index);
    {
        const std::lock_guard lock(m_nextMutex);
        m_skippedTracks.clear(); // 舊佇列還沒通知的不用再說
    }
    startEntry(m_queue.current());
}

void PlaybackServiceImpl::enqueueNext(const QList<TrackRef>& tracks) {
    m_queue.insertNext(tracks);
    afterQueueChange();
}

void PlaybackServiceImpl::enqueueLast(const QList<TrackRef>& tracks) {
    m_queue.append(tracks);
    afterQueueChange();
}

void PlaybackServiceImpl::playAt(int index) {
    const auto entry = m_queue.entryAt(index);
    if (!entry) {
        return;
    }
    // 使用者明確選了它：之前開不了的也再試一次
    m_queue.setUnplayable(entry->id, false);
    startEntry(m_queue.entry(entry->id));
}

void PlaybackServiceImpl::remove(const QList<quint64>& ids) {
    // 還在開檔時，要開的那首就是「正在播的」
    const auto current = m_pendingEntry ? m_pendingEntry : m_queue.current();
    const std::unordered_set<quint64> doomed(ids.begin(), ids.end());
    const bool removesCurrent = current && doomed.contains(current->id);
    // 移掉正在播的那首時接著播它後面第一首沒被移掉的
    std::optional<QueueEntry> successor;
    QList<quint64> skipped;
    if (removesCurrent) {
        NextStep step = stepFrom(current->id, false);
        skipped = step.skipped;
        for (qsizetype tries = m_queue.entries().size();
             step.next && doomed.contains(step.next->id) && tries > 0; --tries) {
            step = stepFrom(step.next->id, false);
            skipped += step.skipped;
        }
        successor = step.next;
        if (successor && doomed.contains(successor->id)) {
            successor.reset();
        }
    }
    if (m_queue.remove(ids) == 0) {
        return;
    }
    if (!removesCurrent) {
        afterQueueChange();
        return;
    }
    if ((m_state != State::Stopped || m_pendingEntry) && successor) {
        notifySkipped(skipped); // 一起移出的不通知
        startEntry(m_queue.entry(successor->id));
        return;
    }
    stop();
    emit trackChanged();
    emit queueChanged();
}

void PlaybackServiceImpl::move(int from, int to) {
    if (m_queue.move(from, to)) {
        afterQueueChange();
    }
}

void PlaybackServiceImpl::clear() {
    // 還在開檔時，要開的那首就是「正在播的」：留下它（開好時本來就會成為目前曲目）
    if (m_pendingEntry && m_queue.entry(m_pendingEntry->id)) {
        m_queue.setCurrent(m_pendingEntry->id);
    }
    m_queue.clearExceptCurrent();
    afterQueueChange();
}

void PlaybackServiceImpl::setRepeatMode(RepeatMode mode) {
    if (mode == m_queue.repeat()) {
        return;
    }
    m_queue.setRepeat(mode);
    emit repeatModeChanged(mode);
    afterQueueChange();
}

void PlaybackServiceImpl::setShuffle(bool on) {
    if (on == m_queue.shuffle()) {
        return;
    }
    m_queue.setShuffle(on);
    emit shuffleChanged(on);
    afterQueueChange();
}

} // namespace auralis::core
