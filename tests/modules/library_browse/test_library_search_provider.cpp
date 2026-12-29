// 指令面板的搜尋提供者 library（T-236，S-23，US-37 AC-37-3）：組別、數量上限、三種動作、過期、
// 顯示全部結果、模組停用。經核心的分派器 SearchHub 呼叫，和指令面板一樣。
#include "fake_playback_service.h"
#include "lib_memory_library.h"
#include "lib_test_helpers.h"
#include "library_search_provider.h"
#include "modules/module_manager.h"
#include "search_controller.h"
#include "ui/search_hub.h"

#include <QSemaphore>
#include <QSettings>
#include <QTemporaryDir>

#include <memory>
#include <stdexcept>

using namespace auralis;
using namespace auralis::test;
using namespace auralis::mod::lib;

namespace {

TrackInfo song(qint64 albumId, const QString& path, const QString& title, const QString& artist,
               const QString& albumArtist) {
    TrackInfo track = memTrack(albumId, path, artist);
    track.title = title;
    track.albumArtist = albumArtist;
    track.coverKey = QStringLiteral("cover-%1").arg(albumId);
    return track;
}

struct Fixture {
    Fixture() {
        ensureApp();
        library.set({memAlbum(1, "Night Flight", "Blue"), memAlbum(2, "Day", "Night Owl"),
                     memAlbum(3, "Dawn", "Night Owl"), memAlbum(4, "Mix", "Various Artists")},
                    {song(1, "C:/1a.flac", "Night Song", "Blue", "Blue"),
                     song(1, "C:/1b.flac", "Moon", "Blue", "Blue"),
                     song(2, "C:/2a.flac", "Sun", "Night Owl", "Night Owl"),
                     song(3, "C:/3a.flac", "Star", "Guest", "Night Owl"),
                     song(4, "C:/4a.flac", "Rain", "Night Owl", "Various Artists"),
                     song(0, "C:/loose.flac", "Loose", "Night Owl", {})});
        ui.addPage({QStringLiteral("library"), QStringLiteral("音樂庫"),
                    QUrl(QStringLiteral("qrc:/no-such-page.qml")), 0});
        ui.addSearchProvider(provider.provider());
    }
    ~Fixture() {
        provider.shutdown();
        search.shutdown();
    }
    /// 查一次並等到回覆。
    QList<core::SearchHub::Group> find(const QString& text, int limit = 5) {
        int replies = 0;
        const auto connection =
            QObject::connect(&hub, &core::SearchHub::resultsChanged, [&replies] { ++replies; });
        hub.search(text, limit);
        waitFor([&] { return replies > 0 && !hub.groups().isEmpty(); }, 3000);
        QObject::disconnect(connection);
        return hub.groups();
    }
    bool activate(const char* group, const char* item, SearchAction action) {
        return hub.activate(QStringLiteral("library"), QString::fromUtf8(group),
                            QString::fromUtf8(item), action);
    }

    MemoryLibrary library;
    FakePlaybackService playback;
    SearchController search{library};
    core::UiRegistryImpl ui;
    core::NavigatorImpl navigator{ui};
    core::SearchHub hub{ui};
    LibrarySearchProvider provider{library, playback, search, navigator};
};

/// 讓專輯的曲目查詢停住，直到 open()；解構時一定放開，測試失敗也不會卡住。
struct AlbumGate {
    explicit AlbumGate(MemoryLibrary& library) {
        library.onTracks = [proceed = proceed](const TrackFilter& filter) {
            if (filter.albumId != 0) {
                proceed->acquire();
                proceed->release();
            }
        };
    }
    ~AlbumGate() { open(); }
    void open() const { proceed->release(); }
    std::shared_ptr<QSemaphore> proceed = std::make_shared<QSemaphore>();
};

QStringList titles(const SearchGroup& group) {
    QStringList result;
    for (const SearchItem& item : group.items) {
        result.append(item.title);
    }
    return result;
}

} // namespace

TEST_CASE("AC-37-3：搜尋結果分成「曲目」與「專輯與藝人」，欄位齊全") {
    Fixture f;
    const auto groups = f.find(QStringLiteral("ＮＩＧＨＴ")); // 不分大小寫與全形半形
    REQUIRE(groups.size() == 2);

    const SearchGroup& tracks = groups.at(0).group;
    CHECK(tracks.title == QStringLiteral("曲目"));
    CHECK(tracks.total == 4);
    CHECK(titles(tracks) == QStringList{"Night Song", "Sun", "Rain", "Loose"});
    CHECK(tracks.items.first().subtitle == QStringLiteral("Blue"));
    CHECK(tracks.items.first().detail == QStringLiteral("FLAC　1:00"));
    CHECK(tracks.items.first().coverKey == QStringLiteral("cover-1"));

    const SearchGroup& albums = groups.at(1).group;
    CHECK(albums.title == QStringLiteral("專輯與藝人"));
    CHECK(albums.order > tracks.order);
    CHECK(albums.total == 4);
    CHECK(titles(albums) == QStringList{"Night Owl", "Night Flight", "Day", "Dawn"});
    CHECK(albums.items.at(0).detail == QStringLiteral("藝人"));
    CHECK(albums.items.at(1).detail == QStringLiteral("專輯"));
    CHECK(albums.items.at(1).subtitle == QStringLiteral("Blue"));
}

TEST_CASE("AC-37-3：每組不超過上限；曲目超過時總數不知道，藝人與專輯都留得到位置") {
    Fixture f;
    const auto groups = f.find(QStringLiteral("night"), 2);
    REQUIRE(groups.size() == 2);
    CHECK(groups.at(0).group.items.size() == 2);
    CHECK(groups.at(0).group.total == -1);
    CHECK(titles(groups.at(1).group) == QStringList{"Night Owl", "Night Flight"});
    CHECK(groups.at(1).group.total == 4);

    // 多個詞都要出現；沒有結果的組不給
    const auto words = f.find(QStringLiteral("owl  day"));
    REQUIRE(words.size() == 1);
    CHECK(titles(words.first().group) == QStringList{"Day"});
}

TEST_CASE("AC-37-3：沒有輸入或沒有符合時沒有組別，也不查音樂庫") {
    Fixture f;
    f.hub.search(QStringLiteral("  "), 5);
    QCoreApplication::processEvents();
    CHECK(f.hub.groups().isEmpty());
    CHECK(f.library.trackCalls == 0);
    f.hub.search(QStringLiteral("zzz"), 5);
    REQUIRE(waitFor([&] { return f.library.albumCalls == 1; }));
    QCoreApplication::processEvents();
    CHECK(f.hub.groups().isEmpty());
}

TEST_CASE("AC-37-3：曲目的三種動作") {
    Fixture f;
    const auto groups = f.find(QStringLiteral("moon"));
    REQUIRE(groups.size() == 1);
    const QByteArray id = groups.first().group.items.first().id.toUtf8();
    CHECK(f.activate("tracks", id, SearchAction::Activate));
    CHECK(f.playback.paths() == QStringList{"C:/1b.flac"});
    f.activate("tracks", id, SearchAction::PlayNext);
    f.activate("tracks", id, SearchAction::Enqueue);
    CHECK(f.playback.calls() == QStringList{"playFrom 0", "enqueueNext 1", "enqueueLast 1"});
}

TEST_CASE("AC-37-3：專輯的三種動作都是整張，照專輯順序") {
    Fixture f;
    f.activate("albums", "album:1", SearchAction::Activate);
    f.activate("albums", "album:1", SearchAction::PlayNext);
    f.activate("albums", "album:1", SearchAction::Enqueue);
    REQUIRE(waitFor([&] { return f.playback.calls().size() == 3; }));
    CHECK(f.playback.calls() == QStringList{"playFrom 0", "enqueueNext 2", "enqueueLast 2"});
    CHECK(f.playback.paths().first(1) == QStringList{"C:/1a.flac"});
    // 專輯已經不在：不動佇列
    f.activate("albums", "album:99", SearchAction::Activate);
    f.provider.shutdown();
    QCoreApplication::processEvents();
    CHECK(f.playback.calls().size() == 3);
}

TEST_CASE("AC-37-3：先選專輯再選單曲，專輯查得慢也照選的順序生效") {
    Fixture f;
    const AlbumGate gate(f.library);
    const char* const single = "C:/2a.flac\n0";
    SECTION("播放：最後播的是單曲") {
        f.activate("albums", "album:1", SearchAction::Activate);
        f.activate("tracks", single, SearchAction::Activate);
        gate.open();
        REQUIRE(waitFor([&] { return f.playback.calls().size() == 2; }));
        CHECK(f.playback.paths() == QStringList{"C:/2a.flac"});
    }
    SECTION("加到佇列：專輯在前，單曲在後") {
        f.activate("albums", "album:1", SearchAction::Enqueue);
        f.activate("tracks", single, SearchAction::Enqueue);
        QCoreApplication::processEvents();
        CHECK(f.playback.calls().isEmpty());
        gate.open();
        REQUIRE(waitFor([&] { return f.playback.calls().size() == 2; }));
        CHECK(f.playback.paths() == QStringList{"C:/1a.flac", "C:/1b.flac", "C:/2a.flac"});
        // 沒有等待中的動作了：單曲馬上執行
        f.activate("tracks", single, SearchAction::Enqueue);
        CHECK(f.playback.calls().size() == 3);
    }
    SECTION("專輯沒有曲目：後面的照常執行") {
        f.activate("albums", "album:99", SearchAction::Enqueue);
        f.activate("tracks", single, SearchAction::Enqueue);
        CHECK(f.playback.calls().isEmpty());
        gate.open();
        REQUIRE(waitFor([&] { return !f.playback.calls().isEmpty(); }));
        CHECK(f.playback.paths() == QStringList{"C:/2a.flac"});
    }
    SECTION("模組停止：等待中的都丟掉") {
        f.activate("albums", "album:1", SearchAction::Enqueue);
        f.activate("tracks", single, SearchAction::Enqueue);
        gate.open();
        f.provider.shutdown();
        QCoreApplication::processEvents();
        CHECK(f.playback.calls().isEmpty());
    }
}

TEST_CASE("AC-37-3：專輯查詢失敗時，後面選的單曲照常執行") {
    Fixture f;
    f.library.onTracks = [](const TrackFilter&) {
        throw std::runtime_error("測試的查詢失敗");
    };
    f.activate("albums", "album:1", SearchAction::Enqueue);
    f.activate("tracks", "C:/2a.flac\n0", SearchAction::Enqueue);
    CHECK(f.playback.calls().isEmpty());
    REQUIRE(waitFor([&] { return !f.playback.calls().isEmpty(); }));
    CHECK(f.playback.paths() == QStringList{"C:/2a.flac"});
}

TEST_CASE("AC-37-3：藝人 Enter 開藝人頁；接著播與加入佇列是他的專輯的全部曲目") {
    Fixture f;
    CHECK(f.activate("albums", "artist:Night Owl", SearchAction::Activate));
    CHECK(f.navigator.currentPage() == QStringLiteral("library"));
    CHECK(f.navigator.params().value(QStringLiteral("tab")) == QStringLiteral("artists"));
    CHECK(f.navigator.params().value(QStringLiteral("artist")) == QStringLiteral("Night Owl"));
    CHECK(f.navigator.params().contains(QStringLiteral("request")));
    CHECK(f.playback.calls().isEmpty());

    f.activate("albums", "artist:Night Owl", SearchAction::Enqueue);
    REQUIRE(waitFor([&] { return f.playback.calls().size() == 1; }));
    // 含客串藝人唱的、不含合輯裡的客串與沒有專輯的歌（和藝人頁看到的一樣）
    CHECK(f.playback.paths() == QStringList{"C:/2a.flac"} + QStringList{"C:/3a.flac"});
    f.activate("albums", "artist:Night Owl", SearchAction::PlayNext);
    REQUIRE(waitFor([&] { return f.playback.calls().size() == 2; }));
    CHECK(f.playback.calls().last() == QStringLiteral("enqueueNext 2"));
}

TEST_CASE("AC-37-3：過期的查詢不讀音樂庫、不回覆") {
    Fixture f;
    int replies = 0;
    const SearchProvider provider = f.provider.provider();
    const std::function<bool()> expired = [] {
        return true;
    };
    provider.search({QStringLiteral("night"), 5, expired},
                    [&replies](const QList<SearchGroup>&) { ++replies; });
    f.provider.shutdown();
    QCoreApplication::processEvents();
    CHECK(replies == 0);
    CHECK(f.library.trackCalls == 0);
}

TEST_CASE("AC-37-3：顯示全部結果開「所有曲目」並帶入搜尋字，清掉篩選") {
    Fixture f;
    f.search.setFormat(QStringLiteral("WAV"));
    f.hub.search(QStringLiteral("night"), 5);
    REQUIRE(f.hub.canShowAll(QStringLiteral("library")));
    CHECK(f.hub.showAll(QStringLiteral("library")));
    CHECK(f.navigator.currentPage() == QStringLiteral("library"));
    CHECK(f.navigator.params().value(QStringLiteral("tab")) == QStringLiteral("tracks"));
    CHECK(f.search.text() == QStringLiteral("night"));
    CHECK_FALSE(f.search.filtersActive());
}

TEST_CASE("AC-37-3：模組啟用時登記提供者 library，停止或停用時沒有") {
    ensureApp();
    for (const bool enabled : {true, false}) {
        DYNAMIC_SECTION((enabled ? "啟用" : "停用")) {
            QTemporaryDir dir(QString::fromUtf8(AURALIS_TEST_TMP) +
                              QStringLiteral("/t-236-module-XXXXXX"));
            REQUIRE(dir.isValid());
            const QString ini = dir.filePath(QStringLiteral("settings.ini"));
            {
                QSettings settings(ini, QSettings::IniFormat);
                settings.setValue(QStringLiteral("modules/LIB/enabled"), enabled);
            }
            core::CoreServices services;
            core::ModuleManager manager(services, ini);
            manager.startAll();
            CHECK((services.ui.searchProvider(QStringLiteral("library")) != nullptr) == enabled);
            manager.stopAll();
            CHECK(services.ui.searchProvider(QStringLiteral("library")) == nullptr);
        }
    }
}
