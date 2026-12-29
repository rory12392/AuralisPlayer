// 側欄「音樂庫」區的 C++ 部分（T-232，US-37 AC-37-1）：數量是整個音樂庫的總數、不多讀一次音樂庫、
// 掃描中與掃描完成後更新；模組登記的側欄區塊，停用時沒有。
#include "albums_controller.h"
#include "fake_playback_service.h"
#include "lib_memory_library.h"
#include "lib_test_helpers.h"
#include "library_counts.h"
#include "modules/module_manager.h"
#include "search_controller.h"
#include "ui/ui_registry_impl.h"

#include <QSettings>
#include <QTemporaryDir>

using namespace auralis;
using namespace auralis::test;
using namespace auralis::mod::lib;

namespace {

AlbumInfo countedAlbum(qint64 id, const QString& artist, int trackCount) {
    AlbumInfo album = memAlbum(id, QStringLiteral("專輯 %1").arg(id), artist);
    album.trackCount = trackCount;
    return album;
}

QList<TrackInfo> someTracks(qint64 albumId, int count) {
    QList<TrackInfo> tracks;
    for (int i = 0; i < count; ++i) {
        tracks.append(memTrack(albumId, QStringLiteral("C:/%1/%2.flac").arg(albumId).arg(i), "A"));
    }
    return tracks;
}

struct Fixture {
    Fixture() { ensureApp(); }
    MemoryLibrary library;
    FakePlaybackService playback;
    SearchController search{library};
    AlbumsController albums{library, playback, search, nullptr};
    LibraryCounts counts{library, albums};
};

} // namespace

TEST_CASE("AC-37-1：專輯頁讀好時數量直接用它的資料，不多讀音樂庫；篩選不影響") {
    Fixture f;
    // 兩張同藝人、一張另一位；另有 3 首沒有專輯的曲目
    f.library.set({countedAlbum(1, "A", 2), countedAlbum(2, "A", 1), countedAlbum(3, "B", 1)},
                  someTracks(1, 2) + someTracks(2, 1) + someTracks(3, 1) + someTracks(0, 3));
    CHECK(f.counts.albums() == -1); // 還沒讀到，不是 0
    CHECK(f.counts.artists() == -1);
    CHECK(f.counts.tracks() == -1);

    // 主視窗的順序：側欄先建立，同一輪裡專輯頁開始讀
    f.counts.load();
    f.albums.load();
    REQUIRE(waitFor([&] { return f.counts.albums() >= 0; }));
    CHECK(f.counts.albums() == 3);
    CHECK(f.counts.artists() == 2);
    CHECK(f.counts.tracks() == 7);
    CHECK(f.library.albumCalls == 1);
    CHECK(f.library.trackCalls == 1);

    f.search.setFormat(QStringLiteral("沒有這種格式"));
    REQUIRE(f.albums.count() == 0);
    CHECK(f.counts.albums() == 3);
    CHECK(f.counts.tracks() == 7);
}

TEST_CASE("AC-37-1：停在別的頁時只讀專輯清單，不讀曲目") {
    Fixture f;
    f.library.set({countedAlbum(1, "A", 2), countedAlbum(2, "", 1)},
                  someTracks(1, 2) + someTracks(2, 1));
    f.counts.load();
    REQUIRE(waitFor([&] { return f.counts.albums() >= 0; }));
    CHECK(f.counts.albums() == 2);
    CHECK(f.counts.artists() == 2); // 沒有藝人資料的是「未知藝人」一組
    CHECK(f.counts.tracks() == -1); // 畫面用核心的 Library.trackCount
    CHECK(f.library.albumCalls == 1);
    CHECK(f.library.trackCalls == 0);
}

TEST_CASE("AC-37-1：掃描完成後更新，只讀還沒算到的曲目；變少也對") {
    Fixture f;
    f.library.set({countedAlbum(1, "A", 50)}, someTracks(1, 50));
    f.counts.load();
    REQUIRE(waitFor([&] { return f.counts.albums() == 1; }));

    f.library.set({countedAlbum(1, "A", 50), countedAlbum(2, "B", 30)},
                  someTracks(1, 50) + someTracks(2, 30) + someTracks(0, 4));
    f.library.emitScanFinished();
    REQUIRE(waitFor([&] { return f.counts.albums() == 2; }));
    CHECK(f.counts.artists() == 2);
    CHECK(f.counts.tracks() == 84);
    CHECK(f.library.tracksReturned == 4); // 專輯裡的 80 首不用讀

    f.library.set({countedAlbum(2, "B", 30)}, someTracks(2, 30));
    f.library.emitScanFinished();
    REQUIRE(waitFor([&] { return f.counts.albums() == 1; }));
    CHECK(f.counts.tracks() == 30);

    // 專輯頁讀過之後由它重讀，這裡不另外讀
    f.albums.load();
    REQUIRE(waitFor([&] { return f.albums.loaded(); }));
    const int before = f.library.albumCalls;
    f.library.set({}, {});
    f.library.emitScanFinished();
    REQUIRE(waitFor([&] { return f.counts.albums() == 0; }));
    CHECK(f.counts.tracks() == 0); // 真的是空的才是 0
    CHECK(f.library.albumCalls == before + 1);
}

TEST_CASE("AC-37-1：掃描中定時更新，專輯的曲數還沒寫好也算得到，剛更新過時略過") {
    Fixture f;
    // 掃描途中 albums.track_count 還是 0
    f.library.set({countedAlbum(1, "A", 0)}, someTracks(1, 20));
    f.counts.refresh();
    REQUIRE(waitFor([&] { return f.counts.tracks() == 20; }));
    CHECK(f.library.albumCalls == 1);
    f.counts.refresh();
    QThread::msleep(50);
    QCoreApplication::processEvents();
    CHECK(f.library.albumCalls == 1);

    f.library.set({countedAlbum(1, "A", 0)}, someTracks(1, 25));
    QThread::msleep(2100);
    f.counts.refresh();
    REQUIRE(waitFor([&] { return f.counts.tracks() == 25; }));
    CHECK(f.library.tracksReturned == 25); // 第二次只讀多出來的 5 首
}

TEST_CASE("AC-37-1：模組登記和側欄頁同 id 的區塊，排在播放清單區前面；停用時都沒有") {
    ensureApp();
    for (const bool enabled : {true, false}) {
        DYNAMIC_SECTION((enabled ? "啟用" : "停用")) {
            QTemporaryDir dir(QString::fromUtf8(AURALIS_TEST_TMP) +
                              QStringLiteral("/t-232-module-XXXXXX"));
            REQUIRE(dir.isValid());
            const QString ini = dir.filePath(QStringLiteral("settings.ini"));
            {
                QSettings settings(ini, QSettings::IniFormat);
                settings.setValue(QStringLiteral("modules/LIB/enabled"), enabled);
            }
            core::CoreServices services;
            core::ModuleManager manager(services, ini);
            manager.startAll();
            const QVariantList pages = services.ui.sidebarPages();
            const QVariantList sections = services.ui.sidebarSections();
            if (enabled) {
                REQUIRE(pages.size() == 1);
                REQUIRE(sections.size() == 1);
                const QVariantMap section = sections.first().toMap();
                CHECK(section.value(QStringLiteral("id")) == QStringLiteral("library"));
                CHECK(pages.first().toMap().value(QStringLiteral("id")) ==
                      QStringLiteral("library"));
                CHECK(section.value(QStringLiteral("order")).toInt() < 10); // 播放清單區是 10
            } else {
                CHECK(pages.isEmpty());
                CHECK(sections.isEmpty());
            }
            manager.stopAll();
        }
    }
}
