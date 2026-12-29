#pragma once

#include "audio/source_registry_impl.h"
#include "playback/playback_content_cache.h"

#include <functional>

namespace auralis::core {

/// 一首曲目是怎麼開的（US-32）。
struct TrackMemory {
    /// 從記憶體播放：這首不會再讀它的檔案。
    bool fromMemory = false;
    /// 記憶體播放開著、但這首照一般方式讀檔的原因。
    MemoryFallback fallback = MemoryFallback::None;
    /// 實際開的音訊檔（CUE 曲目是 .cue 指到的那個）。
    QString audioPath;
};

/// 播放時交給 core::openTrack() 的音源註冊表：先向內容快取要檔案內容，再請同一個工廠從記憶體開；
/// 沒有內容時照一般方式開檔，並記下原因。每開一首建一個，只給一條執行緒用。
/// 只有播放走這裡；記憶體播放關閉時不建它，直接用 SourceRegistryImpl。
class MemorySourceRegistry final : public SourceRegistry {
public:
    enum class Mode {
        /// 沒有就讀，讀完才開（目前曲目）。
        Read,
        /// 只看快取，沒有就不等（自動接續、播放中重開、換輸出）。
        CachedOnly,
    };
    /// superseded：讀完之後、開音源之前再看一次；成立時不開，回傳 Error（內容已經留在快取給取代它
    /// 的那次用，所以和 request.cancelled 不同）。
    MemorySourceRegistry(SourceRegistryImpl& sources, PlaybackContentCache& cache, Mode mode,
                         ContentRequest request, std::function<bool()> superseded);

    void add(std::shared_ptr<ISourceFactory> factory) override;
    bool supports(const QString& path) const override;
    Result<std::unique_ptr<IAudioSource>> open(const QString& path) const override;
    /// 播放不走這個方法（引擎自己依區段讀），照一般方式開。
    Result<std::unique_ptr<IAudioSource>> openTrack(const TrackRef& track) const override;

    /// 最近一次 open() 的結果。
    const TrackMemory& used() const { return m_used; }

private:
    SourceRegistryImpl& m_sources;
    PlaybackContentCache& m_cache;
    Mode m_mode;
    ContentRequest m_request;
    std::function<bool()> m_superseded;
    mutable TrackMemory m_used;
};

} // namespace auralis::core
