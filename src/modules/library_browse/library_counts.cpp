#include "library_counts.h"

#include "albums_controller.h"
#include "artist_list.h"

#include <auralis/library_query.h>

#include <QJSEngine>
#include <QLoggingCategory>
#include <QTimer>

#include <algorithm>
#include <exception>

Q_DECLARE_LOGGING_CATEGORY(lcLib)

namespace auralis::mod::lib {

namespace {

LibraryCounts* g_instance = nullptr;

/// 剛更新過就不再讀（專輯頁、藝人頁掃描中自己每 3 秒重讀一次）。
constexpr qint64 kFreshMs = 2000;

struct Counts {
    int albums = 0;
    int artists = 0;
    int tracks = -1;
    QString error;
};

/// 工作執行緒：讀專輯清單，需要時再數曲目；例外也轉成錯誤訊息（錯誤邊界）。
/// known 是確定還在的曲目數，小於 0 時不數曲目。
Counts readCounts(const LibraryQuery& library, int known) {
    Counts counts;
    try {
        const auto albums = library.albums();
        if (!albums) {
            counts.error = albums.error().message;
            return counts;
        }
        QList<AlbumEntry> entries;
        entries.reserve(albums.value().size());
        int inAlbums = 0;
        for (const AlbumInfo& info : albums.value()) {
            AlbumEntry entry;
            entry.info = info;
            entry.artist = info.albumArtist;
            entries.append(std::move(entry));
            inAlbums += info.trackCount;
        }
        counts.albums = static_cast<int>(entries.size());
        counts.artists = static_cast<int>(groupArtists(entries).size());
        if (known >= 0) {
            // LibraryQuery 沒有計數的查詢：略過已經算到的，只讀剩下的那幾首（例：沒有專輯的曲目）
            TrackFilter rest;
            rest.offset = std::max(known, inAlbums);
            rest.limit = -1;
            const auto tracks = library.tracks(rest);
            if (!tracks) {
                counts.error = tracks.error().message;
                return counts;
            }
            counts.tracks = rest.offset + static_cast<int>(tracks.value().size());
        }
    } catch (const std::exception& e) {
        counts.error = QString::fromUtf8(e.what());
    }
    return counts;
}

} // namespace

LibraryCounts::LibraryCounts(LibraryQuery& library, AlbumsController& albums, QObject* parent)
    : QObject(parent), m_library(library), m_albums(albums) {
    m_pool.setMaxThreadCount(1);
    connect(&m_albums, &AlbumsController::libraryChanged, this, &LibraryCounts::takeFromAlbums);
    connect(&m_library, &LibraryQuery::scanFinished, this, [this] {
        if (!m_albums.loaded() && !m_albums.busy()) {
            read(Tracks::Recount);
        }
    });
}

LibraryCounts::~LibraryCounts() {
    shutdown();
}

void LibraryCounts::shutdown() {
    ++*m_generation;
    m_pool.clear();
    m_pool.waitForDone();
}

void LibraryCounts::load() {
    if (m_albums.loaded()) {
        takeFromAlbums();
        return;
    }
    QTimer::singleShot(0, this, [this] {
        if (m_albumCount < 0 && !m_busy && !m_albums.loaded() && !m_albums.busy()) {
            read(Tracks::Skip);
        }
    });
}

void LibraryCounts::refresh() {
    if (m_busy || m_albums.busy() ||
        (m_sinceUpdate.isValid() && m_sinceUpdate.elapsed() < kFreshMs)) {
        return;
    }
    read(Tracks::Resume);
}

void LibraryCounts::read(Tracks mode) {
    m_busy = true;
    int known = -1;
    if (mode == Tracks::Resume) {
        known = std::max(0, m_trackCount);
    } else if (mode == Tracks::Recount) {
        known = 0;
    }
    const quint64 generation = ++*m_generation;
    m_pool.start([this, generation, known] {
        if (generation != *m_generation) {
            return;
        }
        const Counts counts = readCounts(m_library, known);
        if (generation != *m_generation) {
            return;
        }
        QMetaObject::invokeMethod(
            this,
            [this, generation, counts] {
                if (generation != *m_generation) {
                    return;
                }
                m_busy = false;
                if (counts.error.isEmpty()) {
                    apply(counts.albums, counts.artists, counts.tracks);
                } else {
                    qCWarning(lcLib) << "側欄的數量讀取失敗：" << counts.error;
                }
            },
            Qt::QueuedConnection);
    });
}

void LibraryCounts::takeFromAlbums() {
    ++*m_generation; // 進行中的讀取比較舊，不要蓋掉
    m_busy = false;
    apply(m_albums.total(), static_cast<int>(groupArtists(m_albums.allAlbums()).size()),
          m_albums.trackTotal());
}

void LibraryCounts::apply(int albumCount, int artistCount, int trackCount) {
    m_sinceUpdate.start();
    const int tracks = trackCount >= 0 ? trackCount : m_trackCount;
    if (albumCount == m_albumCount && artistCount == m_artistCount && tracks == m_trackCount) {
        return;
    }
    m_albumCount = albumCount;
    m_artistCount = artistCount;
    m_trackCount = tracks;
    emit changed();
}

void LibraryCounts::setInstance(LibraryCounts* instance) {
    g_instance = instance;
}

LibraryCounts* LibraryCounts::create(QQmlEngine*, QJSEngine*) {
    Q_ASSERT_X(g_instance, "LibraryCounts", "模組要在載入頁面前呼叫 setInstance");
    QJSEngine::setObjectOwnership(g_instance, QJSEngine::CppOwnership);
    return g_instance;
}

} // namespace auralis::mod::lib
