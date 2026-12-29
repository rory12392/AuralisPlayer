#pragma once

#include "audio/next_track.h"
#include "audio/source_registry_impl.h"
#include "playback/memory_source_registry.h"
#include "playback/playback_content_cache.h"

#include <auralis/result.h>
#include <auralis/track_ref.h>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace auralis::core {

/// 播放服務的記憶體播放（US-32）：內容快取，加上把下一首先讀進來的一條預讀執行緒。
/// PlaybackServiceImpl 擁有它。預讀執行緒第一次開啟時才建立，只碰快取、音源註冊表與這裡的要求，
/// 不碰佇列、引擎與播放服務。
///
/// 鎖：m_mutex 只保護交接的要求，拿著時不呼叫快取；快取有自己的鎖，兩把不會同時拿。
/// 執行緒：open() 在開始播放的背景執行緒或引擎的準備執行緒，isOn() 任何執行緒，其他在 UI 執行緒，
/// 而且都不等讀檔。
class PlaybackMemory {
public:
    explicit PlaybackMemory(SourceRegistryImpl& sources) : m_sources(sources) {}
    /// 等預讀執行緒結束：最多等目前這一塊讀完。
    ~PlaybackMemory();
    PlaybackMemory(const PlaybackMemory&) = delete;
    PlaybackMemory& operator=(const PlaybackMemory&) = delete;

    /// playingPath 是正在播的檔案：上限改了時不放掉它，其他超過新上限的放掉。
    void configure(bool on, qint64 limitBytes, const QString& playingPath);
    bool isOn() const { return m_on.load(); }

    /// 每送出一個開始播放的要求呼叫一次：track 是要播的那首，空的是只停止。回傳讀檔的編號：
    /// 和上一個要求同一首時不變，讀到一半的接著讀；不同時舊編號的讀檔在下一塊之前放棄。
    quint64 startReading(const std::optional<TrackRef>& track);
    /// 開一首曲目：mode 是 Read 時等內容讀完（readId 是 startReading() 給的），CachedOnly 時只看
    /// 快取。used 是實際怎麼開的。放棄讀檔，或讀完時 superseded 成立就回傳 Error，不照一般方式開。
    Result<EngineTrack> open(const TrackRef& track, MemorySourceRegistry::Mode mode, quint64 readId,
                             const std::function<bool()>& superseded, TrackMemory& used);

    /// 接下來要播 next：請預讀執行緒先讀進來。playingPath 是正在播、不能放掉的檔案；
    /// afterToken 是正在播的那首，換首之後同一個檔會再確認一次有沒有被改過。重複呼叫不做事。
    void want(const TrackRef& next, const QString& playingPath, quint64 afterToken);
    /// 不用預讀了（沒有下一首）；讀到一半的放棄。
    void wantNothing();
    /// 要改播 track：正在預讀的就是它的音訊檔時留著給它用，不是就放棄。
    void keepOnly(const TrackRef& track);
    /// 放掉快取裡大於 largerThan 的內容（預設是全部），exceptPath 除外；預讀執行緒才真的釋放。
    void discard(const QString& exceptPath = {}, qint64 largerThan = -1);
    /// 關程式：進行中的讀檔都在下一塊之前放棄。
    void close();
    /// close() 之後：等預讀執行緒結束。
    void join() {
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    PlaybackContentCache& cache() { return m_cache; }

private:
    struct Wanted {
        TrackRef track;
        QString playingPath;
        quint64 afterToken = 0;
    };
    void run();
    /// 預讀執行緒：把 wanted 的音訊檔讀進快取。
    void preload(const Wanted& wanted, quint64 generation);
    /// 預讀執行緒：曲目實際的音訊檔（CUE 曲目要解析 .cue）；找不到時是空的。
    static QString audioPathOf(const TrackRef& track);
    void cancelLocked();

    SourceRegistryImpl& m_sources;
    PlaybackContentCache m_cache;
    std::atomic<bool> m_on{false};
    std::atomic<qint64> m_limitBytes{0};

    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::optional<Wanted> m_wanted;
    /// 正在預讀的那個檔現在是給哪一首用的。和 m_wanted 是同一份 .cue 的不同軌時，要解析才知道是不是
    /// 同一個檔，由預讀執行緒在下一塊之前比對。
    TrackRef m_target;
    /// 有還沒處理的要求／還沒釋放的內容。
    bool m_pending = false;
    bool m_collect = false;
    bool m_quit = false;
    /// 要求作廢就加一；預讀執行緒看到不同就放棄手上的。
    std::atomic<quint64> m_generation{0};
    std::thread m_thread;

    /// 開始播放的執行緒正在讀（或最近讀過）的那首，只在 UI 執行緒；編號不同時它就放棄。
    std::optional<TrackRef> m_reading;
    std::atomic<quint64> m_readId{0};
};

} // namespace auralis::core
