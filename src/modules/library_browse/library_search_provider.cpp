#include "library_search_provider.h"

#include "artist_list.h"
#include "library_playback.h"
#include "search_controller.h"
#include "track_text.h"

#include <auralis/navigator.h>
#include <auralis/playback_service.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QLoggingCategory>
#include <QRegularExpression>

#include <algorithm>
#include <exception>
#include <utility>

Q_DECLARE_LOGGING_CATEGORY(lcLib)

namespace auralis::mod::lib {

namespace {

const QString kTracksGroup = QStringLiteral("tracks");
const QString kAlbumsGroup = QStringLiteral("albums");
const QString kAlbumPrefix = QStringLiteral("album:");
const QString kArtistPrefix = QStringLiteral("artist:");

// 和其他提供者一起排：後面的 30 起留給播放清單與指令
constexpr int kTracksOrder = 10;
constexpr int kAlbumsOrder = 20;

// 執行選到的結果比查新的字優先
constexpr int kPriorityAction = 1;
constexpr int kPrioritySearch = 0;

QString text(const char* source) {
    return QCoreApplication::translate("LibrarySearchProvider", source);
}

/// 讀音樂庫；失敗或丟例外時寫日誌、回傳空清單（工作執行緒的錯誤邊界）。
template <typename T, typename Read> QList<T> readOrEmpty(Read read) {
    try {
        auto rows = read();
        if (rows) {
            return std::move(rows).value();
        }
        qCWarning(lcLib) << "搜尋提供者讀取失敗：" << rows.error().message;
    } catch (const std::exception& e) {
        qCWarning(lcLib) << "搜尋提供者讀取失敗：" << e.what();
    }
    return {};
}

/// 和 LibraryQuery 的搜尋一樣：以空白分成多個詞，全部都要出現（不分大小寫與全形半形）。
bool containsAll(const QString& text, const QStringList& words) {
    const QString normalized = normalizeSearchText(text);
    return std::all_of(words.cbegin(), words.cend(),
                       [&normalized](const QString& word) { return normalized.contains(word); });
}

SearchGroup trackGroup(const LibraryQuery& library, const SearchQuery& query) {
    SearchCriteria criteria;
    criteria.text = query.text;
    // 只有文字的條件不會互相矛盾，一定有值；多讀一首才知道是不是全部
    TrackFilter filter = toTrackFilter(criteria).value_or(TrackFilter{});
    filter.limit = query.limit + 1;
    const auto tracks = readOrEmpty<TrackInfo>([&] { return library.tracks(filter); });
    SearchGroup group{kTracksGroup, text("曲目"), kTracksOrder, -1, {}};
    if (tracks.size() <= query.limit) {
        group.total = static_cast<int>(tracks.size());
    }
    for (const TrackInfo& track : tracks.first(std::min<qsizetype>(tracks.size(), query.limit))) {
        group.items.append(
            {LibraryPlayback::keyOf(track.ref.path, static_cast<int>(track.ref.subsong)),
             track.title, track.artist,
             formatKey(track) + QChar(0x3000) + durationText(track.durationMs), track.coverKey});
    }
    return group;
}

SearchGroup albumGroup(const LibraryQuery& library, const SearchQuery& query) {
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    const QStringList words = normalizeSearchText(query.text).split(spaces, Qt::SkipEmptyParts);
    const auto albums = readOrEmpty<AlbumInfo>([&] { return library.albums(); });

    QList<SearchItem> albumItems;
    QList<AlbumEntry> byArtist; // 名稱符合的藝人的專輯，交給藝人頁的分組
    for (const AlbumInfo& album : albums) {
        if (containsAll(album.title + QChar(u'\n') + album.albumArtist, words)) {
            albumItems.append({kAlbumPrefix + QString::number(album.id), album.title,
                               album.albumArtist, text("專輯"), album.coverKey});
        }
        if (!album.albumArtist.isEmpty() && containsAll(album.albumArtist, words)) {
            AlbumEntry entry;
            entry.artist = album.albumArtist;
            byArtist.append(std::move(entry));
        }
    }
    const QList<ArtistEntry> artists = groupArtists(byArtist);

    const int total = static_cast<int>(artists.size() + albumItems.size());
    SearchGroup group{kAlbumsGroup, text("專輯與藝人"), kAlbumsOrder, total, {}};
    const qsizetype limit = query.limit;
    const qsizetype artistCount =
        std::min(artists.size(), std::max((limit + 1) / 2, limit - albumItems.size()));
    for (const ArtistEntry& artist : artists.first(artistCount)) {
        group.items.append({kArtistPrefix + artist.name, artist.name, {}, text("藝人"), {}});
    }
    group.items.append(albumItems.first(std::min(albumItems.size(), limit - artistCount)));
    return group;
}

} // namespace

LibrarySearchProvider::LibrarySearchProvider(LibraryQuery& library, PlaybackService& playback,
                                             SearchController& search, Navigator& navigator,
                                             QObject* parent)
    : QObject(parent), m_library(library), m_playback(playback), m_search(search),
      m_navigator(navigator) {
    m_pool.setMaxThreadCount(1);
}

LibrarySearchProvider::~LibrarySearchProvider() {
    shutdown();
}

void LibrarySearchProvider::shutdown() {
    m_stopped = true;
    m_pool.clear();
    m_pool.waitForDone();
}

SearchProvider LibrarySearchProvider::provider() {
    SearchProvider result;
    result.id = QStringLiteral("library");
    result.search = [this](const SearchQuery& query, const SearchReply& reply) {
        search(query, reply);
    };
    result.activate = [this](const QString& groupId, const QString& itemId, SearchAction action) {
        activate(groupId, itemId, action);
    };
    result.showAll = [this](const QString& text) {
        showAll(text);
    };
    return result;
}

void LibrarySearchProvider::search(const SearchQuery& query, const SearchReply& reply) {
    if (query.text.trimmed().isEmpty() || query.limit <= 0) {
        // 沒有輸入時的「最近播放」要等核心開放播放紀錄的查詢，現在沒有這一組
        reply({});
        return;
    }
    m_pool.start(
        [this, query, reply] {
            if (query.expired()) {
                return;
            }
            QList<SearchGroup> groups{trackGroup(m_library, query)};
            if (query.expired()) {
                return;
            }
            groups.append(albumGroup(m_library, query));
            groups.removeIf([](const SearchGroup& group) { return group.items.isEmpty(); });
            QMetaObject::invokeMethod(
                this, [reply, groups] { reply(groups); }, Qt::QueuedConnection);
        },
        kPrioritySearch);
}

void LibrarySearchProvider::activate(const QString& groupId, const QString& itemId,
                                     SearchAction action) {
    if (groupId == kTracksGroup) {
        // LibraryPlayback::keyOf 的反向
        const qsizetype split = itemId.lastIndexOf(QLatin1Char('\n'));
        if (split > 0) {
            const QList<TrackRef> track{
                TrackRef{itemId.first(split), itemId.sliced(split + 1).toUInt()}};
            if (m_waiting == 0) {
                run(track, action);
            } else {
                runLater([track] { return track; }, action);
            }
        }
        return;
    }
    if (itemId.startsWith(kAlbumPrefix)) {
        TrackFilter filter;
        filter.albumId = itemId.sliced(kAlbumPrefix.size()).toLongLong();
        if (filter.albumId > 0) {
            runWithTracks(filter, [](const TrackInfo&) { return true; }, action);
        }
        return;
    }
    if (!itemId.startsWith(kArtistPrefix)) {
        return;
    }
    const QString artist = itemId.sliced(kArtistPrefix.size());
    if (action == SearchAction::Activate) {
        // 同右鍵選單的「前往藝人」：request 每次不同，同一位藝人再開一次也會重新選
        m_navigator.open(QStringLiteral("library"),
                         {{QStringLiteral("tab"), QStringLiteral("artists")},
                          {QStringLiteral("artist"), artist},
                          {QStringLiteral("request"), QDateTime::currentMSecsSinceEpoch()}});
        return;
    }
    // 篩選也比曲目藝人，只留藝人頁那一組專輯裡的曲目：客串的歌、沒有專輯的歌不算
    TrackFilter filter;
    filter.artist = artist;
    runWithTracks(
        filter,
        [artist](const TrackInfo& track) {
            return track.albumId != 0 &&
                   (track.albumArtist.isEmpty() ? track.artist : track.albumArtist) == artist;
        },
        action);
}

void LibrarySearchProvider::showAll(const QString& text) {
    // 先換頁再帶入：音樂庫頁不在「所有曲目」時會清掉搜尋字
    if (!m_navigator.open(QStringLiteral("library"),
                          {{QStringLiteral("tab"), QStringLiteral("tracks")}})) {
        return;
    }
    // 面板的結果不看篩選列；篩選留著的話就不是全部結果
    if (m_search.filtersActive()) {
        m_search.clearFilters();
    }
    m_search.setText(text);
}

void LibrarySearchProvider::runWithTracks(const TrackFilter& filter,
                                          std::function<bool(const TrackInfo&)> keep,
                                          SearchAction action) {
    runLater(
        [this, filter, keep = std::move(keep)] {
            const auto tracks = readOrEmpty<TrackInfo>([&] { return m_library.tracks(filter); });
            QList<TrackRef> refs;
            for (const TrackInfo& track : tracks) {
                if (keep(track)) {
                    refs.append(track.ref);
                }
            }
            return refs;
        },
        action);
}

void LibrarySearchProvider::runLater(std::function<QList<TrackRef>()> read, SearchAction action) {
    ++m_waiting;
    m_pool.start(
        [this, read = std::move(read), action] {
            QMetaObject::invokeMethod(
                this,
                [this, refs = read(), action] {
                    --m_waiting;
                    if (!m_stopped) {
                        run(refs, action);
                    }
                },
                Qt::QueuedConnection);
        },
        kPriorityAction);
}

void LibrarySearchProvider::run(const QList<TrackRef>& tracks, SearchAction action) {
    if (tracks.isEmpty()) {
        return;
    }
    switch (action) {
    case SearchAction::Activate:
        m_playback.playFrom(tracks, 0);
        break;
    case SearchAction::PlayNext:
        m_playback.enqueueNext(tracks);
        break;
    case SearchAction::Enqueue:
        m_playback.enqueueLast(tracks);
        break;
    }
}

} // namespace auralis::mod::lib
