#include "playback/memory_source_registry.h"

#include <QFileInfo>
#include <QLoggingCategory>

#include <utility>

Q_DECLARE_LOGGING_CATEGORY(lcPlayback)

namespace auralis::core {

namespace {

QString fallbackText(MemoryFallback reason) {
    switch (reason) {
    case MemoryFallback::TooLarge:
        return QStringLiteral("大於上限");
    case MemoryFallback::LowMemory:
        return QStringLiteral("記憶體不足");
    case MemoryFallback::Unsupported:
        return QStringLiteral("這種檔案不能從記憶體開");
    case MemoryFallback::ReadFailed:
        return QStringLiteral("讀進記憶體失敗");
    case MemoryFallback::NotReady:
        return QStringLiteral("還沒讀完");
    case MemoryFallback::None:
    case MemoryFallback::NextTrack:
        break;
    }
    return {};
}

} // namespace

MemorySourceRegistry::MemorySourceRegistry(SourceRegistryImpl& sources, PlaybackContentCache& cache,
                                           Mode mode, ContentRequest request,
                                           std::function<bool()> superseded)
    : m_sources(sources), m_cache(cache), m_mode(mode), m_request(std::move(request)),
      m_superseded(std::move(superseded)) {}

void MemorySourceRegistry::add(std::shared_ptr<ISourceFactory> factory) {
    m_sources.add(std::move(factory));
}

bool MemorySourceRegistry::supports(const QString& path) const {
    return m_sources.supports(path);
}

Result<std::unique_ptr<IAudioSource>> MemorySourceRegistry::open(const QString& path) const {
    m_used = {.audioPath = path};
    const auto factory = m_sources.find(path);
    if (!factory) {
        return m_sources.open(path); // 沒有工廠接受：原因由它說明
    }
    ContentRequest request = m_request;
    request.acceptsContent = factory->acceptsContent();
    ContentResult result;
    if (m_mode == Mode::Read) {
        result = m_cache.load(path, request);
    } else if (request.acceptsContent) {
        result = m_cache.find(path);
    } else {
        result.reason = MemoryFallback::Unsupported;
    }
    if (result.cancelled || (m_mode == Mode::Read && m_superseded())) {
        // 已經換首、停止，或同一首有更新的要求：不要再碰硬碟，呼叫端會丟掉這個結果
        return Error{QStringLiteral("已取消"), 0, QStringLiteral("MemorySourceRegistry::open")};
    }
    if (result.content) {
        result.size = result.content->size();
        auto opened = factory->openContent(path, std::move(result.content));
        if (opened) {
            m_used.fromMemory = true;
            return opened;
        }
        // 內容有了卻開不了：照一般方式再試一次，真的壞掉時由它說明原因
        result.reason = MemoryFallback::Unsupported;
    }
    m_used.fallback = result.reason;
    qCInfo(lcPlayback).noquote() << "照一般方式讀檔：" << QFileInfo(path).fileName()
                                 << fallbackText(result.reason) << "大小" << result.size;
    return m_sources.open(path);
}

Result<std::unique_ptr<IAudioSource>> MemorySourceRegistry::openTrack(const TrackRef& track) const {
    return m_sources.openTrack(track);
}

} // namespace auralis::core
