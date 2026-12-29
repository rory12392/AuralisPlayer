// 記憶體播放（US-32 AC-32-1）：預讀執行緒，與播放服務的接線。
#include "playback/playback_service_impl.h"

#include "library/cue_tracks.h"

#include <utility>

namespace auralis::core {

namespace {

bool sameTrack(const TrackRef& a, const TrackRef& b) {
    return a.path == b.path && a.subsong == b.subsong;
}

} // namespace

// ---- 預讀 ----

PlaybackMemory::~PlaybackMemory() {
    close();
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void PlaybackMemory::configure(bool on, qint64 limitBytes, const QString& playingPath) {
    const bool limitChanged = m_limitBytes.load() != limitBytes;
    if (!on || limitChanged) {
        wantNothing(); // 上限改了：下一首重新判斷一次
    }
    m_limitBytes = limitBytes;
    m_on = on;
    if (limitChanged) {
        discard(playingPath, limitBytes);
    }
    if (on && !m_thread.joinable()) {
        m_thread = std::thread([this] { run(); });
    }
}

quint64 PlaybackMemory::startReading(const std::optional<TrackRef>& track) {
    // 關閉時一律當成不同：之後的開檔不等舊的讀完
    if (!isOn() || !track || !m_reading || !sameTrack(*track, *m_reading)) {
        ++m_readId;
    }
    m_reading = track;
    return m_readId.load();
}

Result<EngineTrack> PlaybackMemory::open(const TrackRef& track, MemorySourceRegistry::Mode mode,
                                         quint64 readId, const std::function<bool()>& superseded,
                                         TrackMemory& used) {
    ContentRequest request;
    request.limitBytes = m_limitBytes.load();
    request.cancelled = [this, readId] {
        return m_readId.load() != readId;
    };
    const MemorySourceRegistry registry(m_sources, m_cache, mode, std::move(request), superseded);
    auto opened = core::openTrack(track, registry);
    used = registry.used();
    return opened;
}

void PlaybackMemory::cancelLocked() {
    ++m_generation;
    m_wanted.reset();
    m_pending = false;
}

void PlaybackMemory::want(const TrackRef& next, const QString& playingPath, quint64 afterToken) {
    {
        const std::lock_guard lock(m_mutex);
        if (m_wanted && sameTrack(m_wanted->track, next) && m_wanted->afterToken == afterToken) {
            return;
        }
        // 同一個檔（重複單曲、CUE 的下一軌）讀到一半時不重來，讀完再確認一次
        if (m_wanted && m_wanted->track.path != next.path) {
            cancelLocked();
        }
        m_target = next;
        m_wanted = Wanted{next, playingPath, afterToken};
        m_pending = true;
    }
    m_wake.notify_one();
}

void PlaybackMemory::wantNothing() {
    const std::lock_guard lock(m_mutex);
    if (m_wanted) {
        cancelLocked();
    }
}

void PlaybackMemory::keepOnly(const TrackRef& track) {
    const std::lock_guard lock(m_mutex);
    if (m_wanted && m_wanted->track.path != track.path) {
        cancelLocked();
    }
    m_target = track;
}

void PlaybackMemory::discard(const QString& exceptPath, qint64 largerThan) {
    if (!m_thread.joinable()) {
        return; // 沒開過
    }
    m_cache.discard(exceptPath, largerThan);
    {
        const std::lock_guard lock(m_mutex);
        m_collect = true;
    }
    m_wake.notify_one();
}

void PlaybackMemory::close() {
    m_cache.close();
    {
        const std::lock_guard lock(m_mutex);
        m_quit = true;
        cancelLocked();
    }
    m_wake.notify_one();
}

void PlaybackMemory::run() {
    std::unique_lock lock(m_mutex);
    for (;;) {
        m_wake.wait(lock, [this] { return m_quit || m_collect || m_pending; });
        if (m_quit) {
            return;
        }
        if (std::exchange(m_collect, false)) {
            lock.unlock();
            m_cache.collect();
            lock.lock();
            continue; // 等的期間要求可能變了
        }
        m_pending = false;
        const Wanted wanted = *m_wanted;
        const quint64 generation = m_generation.load();
        lock.unlock();
        preload(wanted, generation);
        lock.lock();
    }
}

QString PlaybackMemory::audioPathOf(const TrackRef& track) {
    if (!isCuePath(track.path)) {
        return track.path;
    }
    const auto cue = loadCue(track.path);
    if (!cue) {
        return {}; // 輪到它開檔時會說明原因
    }
    for (const auto& cueTrack : cue.value().sheet.tracks) {
        if (cueTrack.number == static_cast<int>(track.subsong)) {
            return cue.value().audioPaths[static_cast<size_t>(cueTrack.fileIndex)];
        }
    }
    return {};
}

void PlaybackMemory::preload(const Wanted& wanted, quint64 generation) {
    const QString path = audioPathOf(wanted.track);
    const auto factory = path.isEmpty() ? nullptr : m_sources.find(path);
    if (!factory) {
        return;
    }
    ContentRequest request;
    request.limitBytes = m_limitBytes.load();
    request.acceptsContent = factory->acceptsContent();
    request.keepPath = wanted.playingPath;
    TrackRef checked = wanted.track;
    bool otherFile = false;
    request.recheck = [&] {
        TrackRef target;
        {
            const std::lock_guard lock(m_mutex);
            target = m_target;
        }
        if (m_generation.load() == generation && !sameTrack(target, checked)) {
            otherFile = PlaybackContentCache::keyOf(audioPathOf(target)) !=
                        PlaybackContentCache::keyOf(path);
            checked = target;
        }
    };
    request.cancelled = [&] {
        return otherFile || m_generation.load() != generation;
    };
    request.recheck(); // 還沒開始讀就改播另一軌了
    m_cache.load(path, request);
}

// ---- 播放服務（UI 執行緒） ----

void PlaybackServiceImpl::setMemoryPlayback(bool on, qint64 limitBytes) {
    m_memory.configure(on, limitBytes, playingMemory().audioPath);
    releaseMemory();
    if (m_state == State::Playing && !m_starting) {
        updatePreload();
    }
}

void PlaybackServiceImpl::updatePreload() {
    if (!m_memory.isOn()) {
        return;
    }
    const auto current = m_queue.current();
    const auto next = current ? m_queue.nextAfter(current->id, true) : std::nullopt;
    if (next) {
        m_memory.want(next->track, playingMemory().audioPath, m_token);
    } else {
        m_memory.wantNothing();
    }
}

void PlaybackServiceImpl::yieldPreload(const std::optional<QueueEntry>& entry) {
    const quint64 playing = tokenInfo(m_token).value_or(TokenInfo{}).entryId;
    // 手上的開始要求是別首：預讀執行緒可能正在等它讀完，不撤回的話它會為了預讀而讀完整個檔
    const bool leaving = m_pendingEntry && m_pendingEntry->id != playing;
    if (!entry) {
        if (leaving) {
            m_memory.wantNothing();
        }
        return;
    }
    // 重開正在播的那首時預讀照舊
    if (entry->id != playing || leaving) {
        m_memory.keepOnly(entry->track);
    }
}

void PlaybackServiceImpl::releaseMemory() {
    if (m_switchingOutput) {
        return; // 換回原本的輸出時還要用
    }
    if (m_state == State::Stopped) {
        if (!m_pendingEntry) {
            m_memory.wantNothing();
            m_memory.discard();
        }
    } else if (!m_memory.isOn()) {
        const TrackMemory memory = playingMemory();
        const bool keep = m_state == State::Playing && memory.fromMemory;
        m_memory.discard(keep ? memory.audioPath : QString());
    }
}

void PlaybackServiceImpl::fillMemoryStatus(LowInterferenceStatus& status) const {
    using Item = LowInterferenceStatus::Item;
    const TrackMemory memory = playingMemory();
    status.memoryPlayback = memory.fromMemory ? Item::On : Item::Off;
    status.memoryFallback = MemoryFallback::None;
    if (!memory.fromMemory && m_memory.isOn()) {
        // 沒有記下原因的是開檔時設定還關著
        status.memoryFallback =
            memory.fallback == MemoryFallback::None ? MemoryFallback::NextTrack : memory.fallback;
    }
}

} // namespace auralis::core
