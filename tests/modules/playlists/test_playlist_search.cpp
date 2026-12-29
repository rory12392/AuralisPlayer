// 播放清單的搜尋提供者（T-237，US-37 AC-37-3）：模組登記、名稱比對、每組上限、三種動作、
// 空的與檔案都不見的清單、過期的查詢、模組停用。經核心的 SearchHub 走一遍，和指令面板用的路徑相同。
#include "modules/module_manager.h"
#include "pl_test_helpers.h"
#include "playlist_store.h"
#include "playlists_controller.h"
#include "test_qt_app.h"

#include <QLocale>
#include <QSettings>

using namespace auralis;
using auralis::mod::pl::PlaylistItem;
using auralis::mod::pl::PlaylistsController;
using auralis::mod::pl::PlaylistStore;

namespace {

const QString kProvider = QStringLiteral("playlists");

TrackRef track(const QString& name) {
    return {QStringLiteral("Q:/音樂/%1.flac").arg(name), 0};
}

/// 核心服務＋只有測試登記的模組（PL），資料庫在測試暫存。先用 store 放好資料再 start()。
struct SearchFixture {
    test::PlDatabase db;
    PlaylistStore store{*db.db};
    QString ini = db.dir.filePath(QStringLiteral("settings.ini"));
    core::CoreServices services;
    core::ModuleManager manager{services, ini};

    SearchFixture() {
        test::ensureQtApp("auralis_pl_tests");
        services.databasePath = db.path;
    }
    ~SearchFixture() { manager.stopAll(); }

    qint64 add(const QString& name, const QStringList& tracks = {}) {
        const auto id = store.create(name);
        REQUIRE(id.hasValue());
        QList<TrackRef> refs;
        for (const auto& item : tracks) {
            refs.append(track(item));
        }
        REQUIRE(store.addTracks(id.value(), refs).hasValue());
        return id.value();
    }
    /// 目前的結果；沒有任何一組時是 std::nullopt。
    std::optional<SearchGroup> search(const QString& text, int limit = 5) {
        services.searchHub.search(text, limit);
        const auto groups = services.searchHub.groups();
        if (groups.isEmpty()) {
            return std::nullopt;
        }
        CHECK(groups.size() == 1);
        CHECK(groups.first().providerId == kProvider);
        return groups.first().group;
    }
    QStringList titles(const QString& text, int limit = 5) {
        QStringList result;
        if (const auto group = search(text, limit)) {
            for (const auto& item : group->items) {
                result.append(item.title);
            }
        }
        return result;
    }
    /// 搜尋 text，對第一筆做 action。
    void run(const QString& text, SearchAction action) {
        const auto group = search(text);
        REQUIRE(group.has_value());
        REQUIRE_FALSE(group->items.isEmpty());
        REQUIRE(services.searchHub.activate(kProvider, group->id, group->items.first().id, action));
    }
    QStringList queue() const {
        QStringList names;
        for (const auto& entry : services.playback.queue()) {
            names.append(entry.track.path.section(QLatin1Char('/'), -1).section('.', 0, 0));
        }
        return names;
    }
    QString notice() const {
        return services.notifier.current().value(QStringLiteral("text")).toString();
    }
};

} // namespace

TEST_CASE("AC-37-3：播放清單用名稱比對，不分大小寫與全形半形，多個詞都要符合") {
    SearchFixture f;
    f.add(QStringLiteral("Night Drive"), {"a", "b"});
    f.add(QStringLiteral("深夜 Jazz"));
    f.add(QStringLiteral("通勤"));
    f.manager.startAll();

    const auto group = f.search(QStringLiteral("NIGHT"));
    REQUIRE(group.has_value());
    CHECK(group->title == QStringLiteral("播放清單"));
    CHECK(group->order == 30); // 排在「曲目」「專輯與藝人」之後
    CHECK(group->total == 1);
    REQUIRE(group->items.size() == 1);
    CHECK(group->items.first().title == QStringLiteral("Night Drive"));
    CHECK(group->items.first().detail == QStringLiteral("2 首"));

    CHECK(f.titles(QStringLiteral("ｊａｚｚ")) == QStringList{QStringLiteral("深夜 Jazz")});
    CHECK(f.titles(QStringLiteral("jazz 深")) == QStringList{QStringLiteral("深夜 Jazz")});
    CHECK(f.titles(QStringLiteral("jazz 通勤")).isEmpty());
    // 沒有符合的、空的、只有空白的：連小標都不給
    CHECK_FALSE(f.search(QStringLiteral("沒有這個")).has_value());
    CHECK_FALSE(f.search(QString()).has_value());
    CHECK_FALSE(f.search(QStringLiteral("  ")).has_value());
    // 播放清單沒有「顯示全部結果」；上面都要有登記才算數
    REQUIRE(f.services.ui.searchProvider(kProvider) != nullptr);
    CHECK_FALSE(f.services.searchHub.canShowAll(kProvider));
}

TEST_CASE("AC-37-3：每組最多給 limit 筆，總數照實，首數有千分位") {
    SearchFixture f;
    QStringList many;
    for (int i = 0; i < 1234; ++i) {
        many.append(QString::number(i));
    }
    f.add(QStringLiteral("清單 0"), many);
    for (int i = 1; i < 8; ++i) {
        f.add(QStringLiteral("清單 %1").arg(i));
    }
    f.manager.startAll();

    const auto group = f.search(QStringLiteral("清單"), 3);
    REQUIRE(group.has_value());
    CHECK(group->total == 8);
    REQUIRE(group->items.size() == 3);
    // 依側欄的順序
    CHECK(group->items.at(0).title == QStringLiteral("清單 0"));
    CHECK(group->items.at(2).title == QStringLiteral("清單 2"));
    CHECK(group->items.at(0).detail == QStringLiteral("%1 首").arg(QLocale().toString(1234)));
    CHECK(group->items.at(1).detail == QStringLiteral("0 首"));
}

TEST_CASE("AC-37-3：Enter 從第一首播放，Shift+Enter 接著播，Ctrl+Enter 加到佇列最後") {
    SearchFixture f;
    f.add(QStringLiteral("甲"), {"a1", "a2"});
    f.add(QStringLiteral("乙"), {"b1", "b2"});
    f.add(QStringLiteral("丙"), {"c1"});
    f.manager.startAll();

    f.run(QStringLiteral("甲"), SearchAction::Activate);
    CHECK(f.queue() == QStringList{"a1", "a2"});
    CHECK(f.services.playback.currentIndex() == 0);
    f.run(QStringLiteral("乙"), SearchAction::Enqueue);
    CHECK(f.queue() == QStringList{"a1", "a2", "b1", "b2"});
    f.run(QStringLiteral("丙"), SearchAction::PlayNext);
    CHECK(f.queue() == QStringList{"a1", "c1", "a2", "b1", "b2"});
    CHECK(f.notice().isEmpty());
}

TEST_CASE("AC-37-3：空的、檔案都不見的播放清單不動佇列並說明；部分不見時略過那幾首") {
    SearchFixture f;
    f.add(QStringLiteral("空清單"));
    const QList<PlaylistItem> gone{{0, track("x"), true}, {1, track("y"), true}};
    const QList<PlaylistItem> partly{{0, track("x"), true}, {1, track("z"), false}};
    REQUIRE(f.store.createImported(QStringLiteral("全不見"), gone).hasValue());
    REQUIRE(f.store.createImported(QStringLiteral("部分"), partly).hasValue());
    f.manager.startAll();

    for (const auto action :
         {SearchAction::Activate, SearchAction::PlayNext, SearchAction::Enqueue}) {
        f.run(QStringLiteral("空清單"), action);
        CHECK(f.notice() == QStringLiteral("這個播放清單還沒有曲目"));
        f.run(QStringLiteral("全不見"), action);
        CHECK(f.notice() == QStringLiteral("這個播放清單的曲目都找不到"));
        CHECK(f.queue().isEmpty());
    }
    f.run(QStringLiteral("部分"), SearchAction::Enqueue);
    CHECK(f.queue() == QStringList{"z"});
}

TEST_CASE("AC-37-3：過期的查詢不回覆；結果出現後才刪掉的播放清單不做事") {
    SearchFixture f;
    const qint64 id = f.add(QStringLiteral("通勤"), {"a"});
    f.manager.startAll();

    const auto provider = f.services.ui.searchProvider(kProvider);
    REQUIRE(provider != nullptr);
    int replies = 0;
    const auto count = [&replies](const QList<SearchGroup>&) {
        ++replies;
    };
    bool expired = true;
    const SearchQuery query{QStringLiteral("通勤"), 5, [&expired] {
                                return expired;
                            }};
    provider->search(query, count);
    CHECK(replies == 0);
    expired = false;
    provider->search(query, count);
    CHECK(replies == 1);

    const auto group = f.search(QStringLiteral("通勤"));
    REQUIRE(group.has_value());
    REQUIRE(PlaylistsController::create(nullptr, nullptr)->remove(id));
    CHECK(f.services.searchHub.activate(kProvider, group->id, group->items.first().id,
                                        SearchAction::Activate));
    CHECK(f.queue().isEmpty());
    CHECK(f.notice().isEmpty());
    // 改動後的搜尋馬上是新的內容
    CHECK_FALSE(f.search(QStringLiteral("通勤")).has_value());
}

TEST_CASE("AC-37-3：模組啟用時才有播放清單的搜尋結果，停止後收回") {
    for (const bool enabled : {true, false}) {
        DYNAMIC_SECTION((enabled ? "啟用" : "停用")) {
            SearchFixture f;
            f.add(QStringLiteral("通勤"), {"a"});
            {
                QSettings settings(f.ini, QSettings::IniFormat);
                settings.setValue(QStringLiteral("modules/PL/enabled"), enabled);
            }
            f.manager.startAll();
            CHECK(f.search(QStringLiteral("通勤")).has_value() == enabled);
            f.manager.stopAll();
            CHECK_FALSE(f.search(QStringLiteral("通勤")).has_value());
        }
    }
}
