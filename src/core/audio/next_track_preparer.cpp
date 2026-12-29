// 播放引擎的準備執行緒：開下一首、跳到開始的位置、關掉用完的音源（P-186）。
#include "audio/next_track_preparer.h"

#include <algorithm>
#include <utility>

namespace auralis::core {

NextTrackPreparer::NextTrackPreparer() : m_thread([this] { run(); }) {}

NextTrackPreparer::~NextTrackPreparer() {
    {
        const std::lock_guard lock(m_mutex);
        cancelLocked();
        m_quit = true;
    }
    m_wake.notify_all();
    m_thread.join();
}

void NextTrackPreparer::setProvider(NextTrackProvider* provider) {
    std::unique_lock lock(m_mutex);
    if (provider == m_provider) {
        return;
    }
    m_provider = provider;
    m_changed.wait(lock, [this] { return !m_calling; });
}

void NextTrackPreparer::request(quint64 token) {
    {
        const std::lock_guard lock(m_mutex);
        cancelLocked();
        m_request = Request{token, m_generation.load(std::memory_order_relaxed)};
    }
    m_wake.notify_all();
}

void NextTrackPreparer::cancel() {
    {
        const std::lock_guard lock(m_mutex);
        cancelLocked();
    }
    m_wake.notify_all();
}

void NextTrackPreparer::cancelLocked() {
    m_generation.fetch_add(1, std::memory_order_release);
    m_request.reset();
    if (m_result && m_result->track) {
        m_retired.push_back(std::move(m_result->track->source));
    }
    m_result.reset();
}

std::optional<NextTrackPreparer::Prepared> NextTrackPreparer::take() {
    const std::lock_guard lock(m_mutex);
    return std::exchange(m_result, std::nullopt);
}

bool NextTrackPreparer::waitReady(std::chrono::milliseconds timeout) {
    std::unique_lock lock(m_mutex);
    return m_changed.wait_for(lock, timeout, [this] { return m_result.has_value(); });
}

void NextTrackPreparer::retire(std::unique_ptr<IAudioSource> source) {
    if (!source) {
        return;
    }
    {
        const std::lock_guard lock(m_mutex);
        m_retired.push_back(std::move(source));
    }
    m_wake.notify_all();
}

std::optional<Error> NextTrackPreparer::seekToStart(EngineTrack& track) {
    const qint64 first = track.startFrame + std::max<qint64>(0, track.offsetFrame);
    if (first <= 0) {
        return std::nullopt;
    }
    auto sought = track.source->seek(first);
    return sought ? std::nullopt : std::optional<Error>(sought.error());
}

void NextTrackPreparer::run() {
    std::unique_lock lock(m_mutex);
    for (;;) {
        m_wake.wait(lock, [this] { return m_quit || m_request || !m_retired.empty(); });
        // 開下一首優先於關舊的：關檔晚一點沒有影響，下一首晚了會斷音
        if (m_request) {
            const Request request = *m_request;
            m_request.reset();
            prepare(request, lock);
        } else if (!m_retired.empty()) {
            std::unique_ptr<IAudioSource> source = std::move(m_retired.front());
            m_retired.pop_front();
            lock.unlock();
            source.reset();
            lock.lock();
        } else {
            return; // m_quit，而且沒有剩下要關的
        }
    }
}

void NextTrackPreparer::prepare(const Request& request, std::unique_lock<std::mutex>& lock) {
    const auto cancelled = [this, &request] {
        return m_generation.load(std::memory_order_acquire) != request.generation;
    };
    Prepared prepared;
    if (NextTrackProvider* provider = m_provider) {
        m_calling = true;
        lock.unlock();
        prepared.track = provider->nextTrackAfter(request.token, cancelled);
        lock.lock();
        m_calling = false;
        m_changed.notify_all();
        lock.unlock();
        if (prepared.track && !prepared.track->source) {
            prepared.track.reset();
        }
        if (prepared.track && !cancelled()) {
            prepared.seekError = seekToStart(*prepared.track);
        }
        lock.lock();
    }
    if (!cancelled()) {
        m_result = std::move(prepared);
        m_changed.notify_all();
    } else if (prepared.track) {
        // 準備的期間被作廢：交給同一條執行緒的關檔步驟，不在鎖內關
        m_retired.push_back(std::move(prepared.track->source));
    }
}

} // namespace auralis::core
