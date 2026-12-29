// 上排分頁（US-37）：UiRegistry::addTopTab 與 Navigator.currentTopTab。
#include "ui/ui_registry_impl.h"

#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>

using auralis::UiContribution;
using auralis::core::NavigatorImpl;
using auralis::core::UiRegistryImpl;

namespace {

UiContribution page(const QString& id, int order = 0) {
    return {id, id, QUrl(QStringLiteral("qrc:/test/%1.qml").arg(id)), order};
}

QStringList tabIds(const UiRegistryImpl& registry) {
    // 走 QML 讀的屬性
    QStringList ids;
    const auto tabs = registry.property("topTabs").toList();
    for (const auto& tab : tabs) {
        ids << tab.toMap().value(QStringLiteral("id")).toString();
    }
    return ids;
}

} // namespace

TEST_CASE("AC-37-1：上排分頁依 order 排序，同一個 id 後登記的取代先登記的") {
    UiRegistryImpl registry;
    QSignalSpy changed(&registry, &UiRegistryImpl::changed);
    registry.addTopTab(page(QStringLiteral("settings"), 30));
    registry.addTopTab(page(QStringLiteral("signal"), 10));
    CHECK(changed.count() == 2);
    CHECK(tabIds(registry) == QStringList{QStringLiteral("signal"), QStringLiteral("settings")});
    // 不是側欄頁
    CHECK(registry.sidebarPages().isEmpty());

    registry.addTopTab(page(QStringLiteral("signal"), 40));
    CHECK(tabIds(registry) == QStringList{QStringLiteral("settings"), QStringLiteral("signal")});
}

TEST_CASE("AC-37-1：上排分頁和其他頁面共用 id，一般頁改登記成分頁時取代原本的") {
    UiRegistryImpl registry;
    NavigatorImpl navigator(registry);
    registry.addPage(page(QStringLiteral("settings")));
    REQUIRE(navigator.open(QStringLiteral("settings")));
    CHECK(navigator.currentTopTab().isEmpty());

    QSignalSpy changed(&navigator, &NavigatorImpl::currentChanged);
    auto tab = page(QStringLiteral("settings"));
    tab.source = QUrl(QStringLiteral("qrc:/test/tab.qml"));
    registry.addTopTab(tab);
    CHECK(registry.pageIds() == QStringList{QStringLiteral("settings")});
    CHECK(navigator.currentSource() == tab.source);
    CHECK(navigator.currentTopTab() == QStringLiteral("settings"));
    CHECK(changed.count() == 1);

    // 反過來也一樣：改回一般頁就不是分頁
    registry.addPage(page(QStringLiteral("settings")));
    CHECK(tabIds(registry).isEmpty());
    CHECK(navigator.currentTopTab().isEmpty());
}

TEST_CASE("AC-37-1：currentTopTab 在分頁、一般頁、全螢幕頁與返回時都正確") {
    UiRegistryImpl registry;
    NavigatorImpl navigator(registry);
    registry.addSidebarPage(page(QStringLiteral("library/albums")));
    registry.addPage(page(QStringLiteral("library/album")));
    registry.addFullscreenPage(page(QStringLiteral("fullscreen")));
    registry.addTopTab(page(QStringLiteral("signal"), 10));
    registry.addTopTab(page(QStringLiteral("settings"), 20));
    const auto current = [&] {
        return navigator.property("currentTopTab").toString();
    };

    CHECK(current().isEmpty());
    REQUIRE(navigator.open(QStringLiteral("library/albums")));
    CHECK(current().isEmpty());

    QSignalSpy changed(&navigator, &NavigatorImpl::currentChanged);
    REQUIRE(navigator.open(QStringLiteral("signal")));
    CHECK(changed.count() == 1);
    CHECK(current() == QStringLiteral("signal"));
    CHECK(navigator.currentSource() == QUrl(QStringLiteral("qrc:/test/signal.qml")));
    CHECK_FALSE(navigator.fullscreen());

    REQUIRE(navigator.open(QStringLiteral("settings")));
    CHECK(current() == QStringLiteral("settings"));
    REQUIRE(navigator.enterFullscreen());
    CHECK(current().isEmpty());
    REQUIRE(navigator.leaveFullscreen());
    CHECK(current() == QStringLiteral("settings"));

    REQUIRE(navigator.open(QStringLiteral("library/album")));
    CHECK(current().isEmpty());
    REQUIRE(navigator.back());
    CHECK(current() == QStringLiteral("settings"));
    REQUIRE(navigator.back());
    CHECK(current() == QStringLiteral("signal"));
    REQUIRE(navigator.back());
    CHECK(current().isEmpty());
}
