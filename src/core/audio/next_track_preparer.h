#pragma once

#include "audio/next_track.h"

#include <auralis/audio_source.h>
#include <auralis/result.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace auralis::core {

/// 準備執行緒：替播放引擎的解碼執行緒向提供者要下一首、把它移到開始的位置，並關掉用完的音源。
/// 這三件事都可能被硬碟卡住好幾秒，放在解碼執行緒做會讓緩衝播空（P-186）。
/// 每個引擎一個，一條執行緒，沒事時睡著；不碰引擎的任何東西，只用鎖內的要求與結果交接。
///
/// 音源的擁有權：開好到交出結果之前歸準備執行緒；take() 之後歸呼叫端；retire() 之後又歸這裡，
/// 由準備執行緒關。同一時間只有一方碰它，交接都經過 m_mutex。
/// 每個要求有世代：cancel() 或新的 request() 之後，舊世代的結果不會交出去，由準備執行緒關掉。
///
/// 公開方法都不等 I/O，任何非即時執行緒可以呼叫；例外是 setProvider()（換掉時）與解構，
/// 它們等進行中的呼叫結束。
class NextTrackPreparer {
public:
    /// 準備的結果。
    struct Prepared {
        /// 空的表示沒有下一首。
        std::optional<EngineTrack> track;
        /// 移到開始位置失敗的原因：輪到這一首時照跳轉失敗處理。
        std::optional<Error> seekError;
    };

    NextTrackPreparer();
    /// 等進行中的呼叫與要關的音源都做完。
    ~NextTrackPreparer();
    NextTrackPreparer(const NextTrackPreparer&) = delete;
    NextTrackPreparer& operator=(const NextTrackPreparer&) = delete;

    /// 換提供者（nullptr 是沒有）：和原本的不同時，等進行中的呼叫結束才回來，
    /// 之後不會再碰原本的那個。相同時不等。
    void setProvider(NextTrackProvider* provider);

    /// 要 token 那首的下一首；還沒做完的上一個要求作廢。
    void request(quint64 token);
    /// 作廢目前的要求與還沒取走的結果；不等進行中的呼叫。
    void cancel();
    /// 取走結果；還沒好時 std::nullopt。
    std::optional<Prepared> take();
    /// 等結果，最多 timeout；回傳好了沒。
    bool waitReady(std::chrono::milliseconds timeout);
    /// 交出不再用的音源（nullptr 時不做事），由準備執行緒關。
    void retire(std::unique_ptr<IAudioSource> source);

    /// 把音源移到開始的位置（區段起點加 offsetFrame）；失敗時回傳原因。會讀檔。
    static std::optional<Error> seekToStart(EngineTrack& track);

private:
    struct Request {
        quint64 token = 0;
        quint64 generation = 0;
    };

    void run();
    /// 做一個要求；進來與回去時 lock 都鎖著，呼叫提供者、讀檔與關檔時放開。
    void prepare(const Request& request, std::unique_lock<std::mutex>& lock);
    void cancelLocked();

    std::mutex m_mutex;
    /// 有事做（要求、要關的音源、結束）。
    std::condition_variable m_wake;
    /// 結果好了，或進行中的呼叫結束了。
    std::condition_variable m_changed;
    NextTrackProvider* m_provider = nullptr;
    /// 準備執行緒正在 provider 的呼叫裡。
    bool m_calling = false;
    bool m_quit = false;
    std::optional<Request> m_request;
    std::optional<Prepared> m_result;
    std::deque<std::unique_ptr<IAudioSource>> m_retired;
    /// 目前要求的世代。只在鎖內改；準備執行緒在鎖外讀它來提早放棄。
    std::atomic<quint64> m_generation{0};
    /// 最後宣告：上面的都建好才開始跑。
    std::thread m_thread;
};

} // namespace auralis::core
