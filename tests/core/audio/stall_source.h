#pragma once

// 會停住的假音源與提供者（T-229）：模擬硬碟停頓時的開檔、跳轉、關檔。停多久可以是固定時間，
// 也可以由測試用 Gate 決定何時放行（不靠時間差）。

#include "engine_helpers.h"
#include "signal_writer.h"

#include "audio/next_track.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace auralis::test {

/// 等到 condition 成立；回傳有沒有在時限內成立。
inline bool waitUntil(const std::function<bool()>& condition, int timeoutMs = 20000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!condition() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return condition();
}

/// 走到這裡的執行緒停住，直到測試 release()。最多停 10 秒：被等的一方做錯時測試失敗、不會卡死
/// （expired 是 true 表示不是測試放行的）。
class Gate {
public:
    /// cancelled：引擎給提供者的「這次已經作廢」；停住時成立就記進 abandoned（照樣等放行）。
    void pass(const std::function<bool()>& cancelled = {}) {
        entered = true;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!released.load()) {
            if (cancelled && cancelled()) {
                abandoned = true;
            }
            if (std::chrono::steady_clock::now() > deadline) {
                expired = true;
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    void release() { released = true; }

    std::atomic<bool> entered{false};
    std::atomic<bool> released{false};
    std::atomic<bool> expired{false};
    /// 停住的時候引擎已經不要這次的結果了（撤回或停止真的被看到了）。
    std::atomic<bool> abandoned{false};
};

/// 一首會停住的曲目：開檔、seek()、解構各停幾毫秒，或停在 Gate。
struct StallTrack {
    AudioFormat format = cd();
    QByteArray data;
    quint64 token = 0;
    qint64 startFrame = 0;
    qint64 endFrame = -1;
    int openMs = 0;
    int seekMs = 0;
    int closeMs = 0;
    Gate* openGate = nullptr;
    Gate* seekGate = nullptr;
    Gate* closeGate = nullptr;
    /// 讀到第幾個樣本框時停在哪個 Gate（照順序）。
    std::vector<std::pair<qint64, Gate*>> readGates;
    bool seekFails = false;
};

/// 開過與關掉的音源數（要比引擎活得久）。
struct SourceCount {
    std::atomic<int> opened{0};
    std::atomic<int> closed{0};
    bool balanced() const { return opened.load() == closed.load(); }
};

class StallSource final : public IAudioSource {
public:
    /// cancelled 只在移到起點那次 seek() 用：那時還在提供者的這次準備裡，之後就失效了。
    StallSource(StallTrack track, SourceCount& count, std::function<bool()> cancelled = {})
        : m_track(std::move(track)), m_count(count), m_cancelled(std::move(cancelled)),
          m_inner(m_track.format, m_track.data) {
        ++m_count.opened;
    }
    ~StallSource() override {
        stall(m_track.closeMs, m_track.closeGate);
        ++m_count.closed;
    }
    StallSource(const StallSource&) = delete;
    StallSource& operator=(const StallSource&) = delete;

    AudioFormat format() const override { return m_inner.format(); }
    qint64 lengthFrames() const override { return m_inner.lengthFrames(); }
    Result<qint64> read(std::byte* dest, qint64 maxFrames) override {
        if (m_nextGate < m_track.readGates.size() &&
            m_readFrames >= m_track.readGates[m_nextGate].first) {
            m_track.readGates[m_nextGate++].second->pass();
        }
        auto read = m_inner.read(dest, maxFrames);
        m_readFrames += read.value();
        return read;
    }
    Result<qint64> seek(qint64 frame) override {
        // 只有第一次（移到區段起點）會停：播放中的跳轉與重做不在這裡測
        if (!m_sought) {
            m_sought = true;
            stall(m_track.seekMs, m_track.seekGate, m_cancelled);
        }
        if (m_track.seekFails) {
            return Error{QStringLiteral("跳轉失敗"), 0, QStringLiteral("seek")};
        }
        return m_inner.seek(frame);
    }

    static void stall(int milliseconds, Gate* gate, const std::function<bool()>& cancelled = {}) {
        if (milliseconds > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
        }
        if (gate != nullptr) {
            gate->pass(cancelled);
        }
    }

private:
    StallTrack m_track;
    SourceCount& m_count;
    std::function<bool()> m_cancelled;
    MemorySource m_inner;
    bool m_sought = false;
    qint64 m_readFrames = 0;
    std::size_t m_nextGate = 0;
};

/// 「開檔」：照設定停住再交出音源。
inline core::EngineTrack openStalled(const StallTrack& track, SourceCount& count,
                                     const std::function<bool()>& cancelled = {}) {
    StallSource::stall(track.openMs, track.openGate, cancelled);
    core::EngineTrack next;
    next.source = std::make_unique<StallSource>(track, count, cancelled);
    next.startFrame = track.startFrame;
    next.endFrame = track.endFrame;
    next.token = track.token;
    return next;
}

/// 下一首由測試決定（offer()，同一首可以交出很多次）；記下每次被問時的 token、有沒有呼叫還沒回來。
class StallProvider final : public core::NextTrackProvider {
public:
    explicit StallProvider(SourceCount& count) : m_count(count) {}

    std::optional<core::EngineTrack> nextTrack() override { return std::nullopt; }
    std::optional<core::EngineTrack>
    nextTrackAfter(quint64 token, const std::function<bool()>& cancelled) override {
        std::optional<StallTrack> track;
        {
            const std::lock_guard lock(m_mutex);
            m_asked.push_back(token);
            if (token == m_after) {
                track = m_track;
            }
        }
        ++calling;
        std::optional<core::EngineTrack> next;
        if (track) {
            next = openStalled(*track, m_count, cancelled);
        } else if (emptyGate != nullptr) {
            emptyGate->pass(cancelled);
        }
        --calling;
        return next;
    }
    /// after 那首之後接 track；其他的之後沒有下一首。
    void offer(quint64 after, std::optional<StallTrack> track) {
        const std::lock_guard lock(m_mutex);
        m_after = after;
        m_track = std::move(track);
    }
    std::vector<quint64> asked() const {
        const std::lock_guard lock(m_mutex);
        return m_asked;
    }
    std::atomic<int> calling{0};
    /// 回答「沒有下一首」之前停在這裡（播放之前設定）。
    Gate* emptyGate = nullptr;

private:
    SourceCount& m_count;
    mutable std::mutex m_mutex;
    quint64 m_after = 0;
    std::optional<StallTrack> m_track;
    std::vector<quint64> m_asked;
};

/// 一首雜訊，內容由 token 決定。
inline StallTrack noiseTrack(quint64 token, double seconds, AudioFormat format = cd()) {
    StallTrack made;
    made.token = token;
    made.format = format;
    made.data =
        makeNoise(format, static_cast<int>(format.rate * seconds), static_cast<quint32>(token));
    return made;
}

/// 引擎與它用到的東西，照解構順序排：引擎最先拆，後端、提供者、計數都比它活得久。
struct StallRig {
    SourceCount count;
    StallProvider provider{count};
    core::CaptureBackend backend;
    core::ProcessorChainImpl chain;
    std::unique_ptr<core::PlaybackEngine> engine = std::make_unique<core::PlaybackEngine>(chain);

    explicit StallRig(double speed = fastCapture().speed) : backend(longCapture(speed)) {
        engine->setNextTrackProvider(&provider);
    }
    /// 等的時候補的靜音也會記錄：留得夠長，電腦忙時也不會記滿。
    static core::CaptureBackend::Options longCapture(double speed) {
        core::CaptureBackend::Options options = fastCapture();
        options.speed = speed;
        options.maxCaptureSeconds = 60;
        return options;
    }
    void play(const StallTrack& first) {
        REQUIRE(engine->play(openStalled(first, count), backend));
    }
    static qint64 framesOf(const StallTrack& t) { return t.data.size() / t.format.bytesPerFrame(); }
};

} // namespace auralis::test
