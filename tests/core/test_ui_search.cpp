// 搜尋提供者（US-37 AC-37-3）：UiRegistry::addSearchProvider 與核心的分派器 SearchHub。
#include "ui/search_hub.h"

#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>

#include <stdexcept>
#include <thread>

using auralis::SearchAction;
using auralis::SearchGroup;
using auralis::SearchProvider;
using auralis::SearchQuery;
using auralis::SearchReply;
using auralis::core::SearchHub;
using auralis::core::UiRegistryImpl;

namespace {

SearchGroup group(const QString& id, int order, const QStringList& items = {}) {
    SearchGroup result{id, id, order, -1, {}};
    for (const QString& item : items) {
        result.items.append({item, item, {}, {}, {}});
    }
    return result;
}

/// 記下每次查詢與動作的假提供者；回覆由測試決定什麼時候給。
struct FakeProvider {
    struct Request {
        SearchQuery query;
        SearchReply reply;
    };
    QString id;
    std::vector<Request> requests;
    QStringList actions;

    explicit FakeProvider(const char* name) : id(QString::fromLatin1(name)) {}
    SearchProvider provider(bool showAll = false) {
        SearchProvider result;
        result.id = id;
        result.search = [this](const SearchQuery& query, SearchReply reply) {
            requests.push_back({query, std::move(reply)});
        };
        result.activate = [this](const QString& groupId, const QString& itemId,
                                 SearchAction action) {
            actions
                << QStringLiteral("%1/%2/%3").arg(groupId, itemId).arg(static_cast<int>(action));
        };
        if (showAll) {
            result.showAll = [this](const QString& text) {
                actions << QStringLiteral("all:") + text;
            };
        }
        return result;
    }
};

QStringList ids(const SearchHub& hub) {
    QStringList result;
    const auto groups = hub.groups();
    for (const auto& entry : groups) {
        result << entry.providerId + QLatin1Char('/') + entry.group.id;
    }
    return result;
}

const QString kText = QStringLiteral("藍");

} // namespace

TEST_CASE("AC-37-3：兩個搜尋提供者的組別合併後依 order 排序，和回覆先後無關") {
    UiRegistryImpl registry;
    SearchHub hub(registry);
    FakeProvider lib("lib");
    FakeProvider pl("pl");
    registry.addSearchProvider(lib.provider());
    registry.addSearchProvider(pl.provider());
    QSignalSpy changed(&hub, &SearchHub::resultsChanged);

    hub.search(kText, 5);
    REQUIRE(lib.requests.size() == 1);
    REQUIRE(pl.requests.size() == 1);
    CHECK(lib.requests[0].query.text == kText);
    CHECK(lib.requests[0].query.limit == 5);
    CHECK_FALSE(lib.requests[0].query.expired());
    CHECK(hub.groups().isEmpty());

    pl.requests[0].reply({group(QStringLiteral("playlists"), 20, {QStringLiteral("p1")})});
    CHECK(changed.count() == 1);
    auto tracks = group(QStringLiteral("tracks"), 10, {QStringLiteral("t1")});
    tracks.total = 123;
    lib.requests[0].reply({group(QStringLiteral("albums"), 20), tracks});
    CHECK(changed.count() == 2);
    // order 相同時照提供者登記的順序
    CHECK(ids(hub) == QStringList{QStringLiteral("lib/tracks"), QStringLiteral("lib/albums"),
                                  QStringLiteral("pl/playlists")});
    CHECK(hub.groups().constFirst().group.total == 123);

    // 同一個查詢再回覆一次：取代這個提供者上一次的，別人的不動
    lib.requests[0].reply({group(QStringLiteral("tracks"), 30)});
    CHECK(ids(hub) == QStringList{QStringLiteral("pl/playlists"), QStringLiteral("lib/tracks")});
}

TEST_CASE("AC-37-3：舊查詢的回覆被丟掉，取消之後也是") {
    UiRegistryImpl registry;
    SearchHub hub(registry);
    FakeProvider lib("lib");
    registry.addSearchProvider(lib.provider());

    hub.search(QStringLiteral("a"), 5);
    lib.requests[0].reply({group(QStringLiteral("tracks"), 10)});
    REQUIRE(hub.groups().size() == 1);

    QSignalSpy changed(&hub, &SearchHub::resultsChanged);
    hub.search(QStringLiteral("ab"), 5);
    REQUIRE(lib.requests.size() == 2);
    // 新查詢開始時清空；舊查詢在別的執行緒也看得到已經過期
    CHECK(hub.groups().isEmpty());
    CHECK(changed.count() == 1);
    bool expiredOnWorker = false;
    std::thread([&] { expiredOnWorker = lib.requests[0].query.expired(); }).join();
    CHECK(expiredOnWorker);
    CHECK_FALSE(lib.requests[1].query.expired());

    lib.requests[1].reply({group(QStringLiteral("new"), 10)});
    lib.requests[0].reply({group(QStringLiteral("old"), 10)});
    CHECK(ids(hub) == QStringList{QStringLiteral("lib/new")});

    hub.cancel();
    CHECK(hub.groups().isEmpty());
    CHECK(lib.requests[1].query.expired());
    lib.requests[1].reply({group(QStringLiteral("new"), 10)});
    CHECK(hub.groups().isEmpty());
}

TEST_CASE("AC-37-3：一個搜尋提供者丟例外時只少它的組別，另一個照常") {
    UiRegistryImpl registry;
    SearchHub hub(registry);
    SearchReply late;
    SearchProvider bad;
    bad.id = QStringLiteral("bad");
    bad.search = [&](const SearchQuery&, SearchReply reply) {
        reply({group(QStringLiteral("half"), 1)});
        late = std::move(reply);
        throw std::runtime_error("查詢壞了");
    };
    bad.activate = [](const QString&, const QString&, SearchAction) {
        throw std::runtime_error("執行壞了");
    };
    registry.addSearchProvider(bad);
    SearchProvider good;
    good.id = QStringLiteral("good");
    good.search = [](const SearchQuery&, SearchReply reply) {
        reply({group(QStringLiteral("ok"), 10)});
    };
    registry.addSearchProvider(good);

    static QStringList messages;
    messages.clear();
    const auto previous =
        qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& message) {
            messages.append(message);
        });
    hub.search(kText, 5);
    late({group(QStringLiteral("late"), 1)});
    const bool activated = hub.activate(QStringLiteral("bad"), QStringLiteral("g"),
                                        QStringLiteral("i"), SearchAction::Activate);
    qInstallMessageHandler(previous);

    CHECK(ids(hub) == QStringList{QStringLiteral("good/ok")});
    CHECK_FALSE(activated);
    const QString log = messages.join(QLatin1Char('\n'));
    CHECK(log.contains(QStringLiteral("搜尋提供者 bad")));
    CHECK(log.contains(QStringLiteral("查詢壞了")));
    CHECK(log.contains(QStringLiteral("執行壞了")));
}

TEST_CASE("AC-37-3：三種動作與「顯示全部結果」交還正確的提供者") {
    UiRegistryImpl registry;
    SearchHub hub(registry);
    FakeProvider lib("lib");
    FakeProvider pl("pl");
    registry.addSearchProvider(lib.provider(true));
    registry.addSearchProvider(pl.provider());
    hub.search(kText, 5);

    const QString tracks = QStringLiteral("tracks");
    CHECK(hub.activate(lib.id, tracks, QStringLiteral("t1"), SearchAction::Activate));
    CHECK(hub.activate(lib.id, tracks, QStringLiteral("t2"), SearchAction::PlayNext));
    CHECK(hub.activate(pl.id, QStringLiteral("playlists"), QStringLiteral("p1"),
                       SearchAction::Enqueue));
    CHECK(lib.actions == QStringList{QStringLiteral("tracks/t1/0"), QStringLiteral("tracks/t2/1")});
    CHECK(pl.actions == QStringList{QStringLiteral("playlists/p1/2")});
    CHECK_FALSE(hub.activate(QStringLiteral("沒有這個"), tracks, QStringLiteral("t1"),
                             SearchAction::Activate));

    CHECK(hub.canShowAll(lib.id));
    CHECK_FALSE(hub.canShowAll(pl.id));
    CHECK(hub.showAll(lib.id));
    CHECK(lib.actions.constLast() == QStringLiteral("all:") + kText);
    CHECK_FALSE(hub.showAll(pl.id));
}

TEST_CASE("AC-37-3：搜尋提供者同一個 id 後登記的取代先登記的，舊的結果與遲到的回覆都丟掉") {
    UiRegistryImpl registry;
    FakeProvider first("lib");
    FakeProvider second("lib");
    {
        SearchHub hub(registry);
        registry.addSearchProvider(first.provider());
        hub.search(kText, 5);
        first.requests[0].reply({group(QStringLiteral("tracks"), 10)});
        REQUIRE(hub.groups().size() == 1);

        registry.addSearchProvider(second.provider());
        CHECK(hub.groups().isEmpty());
        first.requests[0].reply({group(QStringLiteral("tracks"), 10)});
        CHECK(hub.groups().isEmpty());

        hub.search(kText, 5);
        CHECK(first.requests.size() == 1);
        CHECK(second.requests.size() == 1);
    }
    // 分派器已經拆掉：查詢算過期，遲到的回覆不做事
    CHECK(second.requests[0].query.expired());
    second.requests[0].reply({group(QStringLiteral("tracks"), 10)});
}
