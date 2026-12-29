// 音樂庫分頁（T-200，US-10 AC-10-7）：上次的分頁存 LIB/tab（預設 albums）、Ctrl+Tab 的循環、
// 舊的頁面 id（library/albums 等）與 library 的 tab 參數對到哪個分頁。
#include "lib_test_helpers.h"
#include "library_tabs.h"
#include "settings/module_settings_impl.h"

#include <auralis/module_settings.h>

#include <QFile>
#include <QHash>

#include <catch2/catch_test_macros.hpp>

using namespace auralis;
using namespace auralis::test;
using namespace auralis::mod::lib;

namespace {

class MemorySettings final : public ModuleSettings {
public:
    QVariant value(const QString& key, const QVariant& defaultValue) const override {
        return m_values.value(key, defaultValue);
    }
    void setValue(const QString& key, const QVariant& value) override { m_values[key] = value; }
    bool contains(const QString& key) const override { return m_values.contains(key); }
    void remove(const QString& key) override { m_values.remove(key); }

private:
    QHash<QString, QVariant> m_values;
};

} // namespace

TEST_CASE("AC-10-7：上次的分頁存 LIB/tab，預設 albums，重新建立後保留") {
    ensureApp();
    MemorySettings settings;
    {
        LibraryTabs tabs(&settings);
        CHECK(tabs.tab() == QStringLiteral("albums"));
        int changed = 0;
        QObject::connect(&tabs, &LibraryTabs::tabChanged, [&changed] { ++changed; });
        tabs.setTab(QStringLiteral("folders"));
        tabs.setTab(QStringLiteral("folders")); // 同樣的值不再通知
        CHECK(changed == 1);
        CHECK(settings.value(QStringLiteral("tab"), {}).toString() == QStringLiteral("folders"));
        tabs.setTab(QStringLiteral("playlist")); // 不認得的分頁不理
        CHECK(tabs.tab() == QStringLiteral("folders"));
    }
    LibraryTabs again(&settings);
    CHECK(again.tab() == QStringLiteral("folders"));

    settings.setValue(QStringLiteral("tab"), QStringLiteral("壞掉的值"));
    LibraryTabs broken(&settings);
    CHECK(broken.tab() == QStringLiteral("albums"));
}

TEST_CASE("AC-10-7：寫進真的 settings.ini 的 LIB 段，新的實例（重新啟動）讀回同一個分頁") {
    ensureApp();
    const QString path =
        QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/t-200-settings.ini");
    QFile::remove(path);
    {
        core::ModuleSettingsImpl settings(path, QStringLiteral("LIB"));
        LibraryTabs tabs(&settings);
        tabs.setTab(QStringLiteral("tracks"));
    }
    core::ModuleSettingsImpl settings(path, QStringLiteral("LIB"));
    LibraryTabs tabs(&settings);
    CHECK(tabs.tab() == QStringLiteral("tracks"));
}

TEST_CASE("AC-10-7：Ctrl+Tab／Ctrl+Shift+Tab 的下一個／上一個分頁循環") {
    ensureApp();
    LibraryTabs tabs(nullptr);
    CHECK(tabs.nextTab(1) == QStringLiteral("artists"));
    CHECK(tabs.nextTab(-1) == QStringLiteral("tracks")); // 第一個往前是最後一個
    tabs.setTab(QStringLiteral("tracks"));
    CHECK(tabs.nextTab(1) == QStringLiteral("albums")); // 最後一個往後是第一個
    CHECK(tabs.nextTab(-1) == QStringLiteral("folders"));
}

TEST_CASE("AC-10-7：舊的頁面 id 是別名，library 的 tab 參數開到對應分頁") {
    ensureApp();
    LibraryTabs tabs(nullptr);
    CHECK(tabs.tabForPage(QStringLiteral("library/albums"), {}) == QStringLiteral("albums"));
    CHECK(tabs.tabForPage(QStringLiteral("library/artists"),
                          {{QStringLiteral("artist"), QStringLiteral("藝人 1")}}) ==
          QStringLiteral("artists"));
    CHECK(tabs.tabForPage(QStringLiteral("library/folders"), {}) == QStringLiteral("folders"));
    CHECK(tabs.tabForPage(QStringLiteral("library/tracks"), {}) == QStringLiteral("tracks"));
    CHECK(tabs.tabForPage(QStringLiteral("library"),
                          {{QStringLiteral("tab"), QStringLiteral("folders")}}) ==
          QStringLiteral("folders"));
    // 沒帶 tab 或 tab 不認得：空字串＝照上次的分頁
    CHECK(tabs.tabForPage(QStringLiteral("library"), {}).isEmpty());
    CHECK(tabs.tabForPage(QStringLiteral("library"), {{QStringLiteral("tab"), QStringLiteral("x")}})
              .isEmpty());
    // 專輯詳細頁、別的頁面不是音樂庫的分頁
    CHECK(tabs.tabForPage(QStringLiteral("library/album"), {}).isEmpty());
    CHECK(tabs.tabForPage(QStringLiteral("playlist"), {}).isEmpty());

    CHECK(tabs.isLibraryPage(QStringLiteral("library")));
    CHECK(tabs.isLibraryPage(QStringLiteral("library/tracks")));
    CHECK_FALSE(tabs.isLibraryPage(QStringLiteral("library/album")));
    CHECK_FALSE(tabs.isLibraryPage(QStringLiteral("settings")));
}

TEST_CASE("AC-37-1：分頁跟著目前的頁面，返回時回到當時的那一頁（T-232）") {
    ensureApp();
    LibraryTabs tabs(nullptr);
    tabs.setTab(QStringLiteral("folders"));
    const QString library = QStringLiteral("library");
    const QVariantMap artists{{QStringLiteral("tab"), QStringLiteral("artists")}};
    const QVariantMap tracks{{QStringLiteral("tab"), QStringLiteral("tracks")}};
    const QVariantMap playlist{{QStringLiteral("id"), 1}};

    // 啟動時開的 library 沒帶 tab：照上次的分頁
    CHECK(tabs.follow(library, {}) == QStringLiteral("folders"));
    CHECK(tabs.follow(library, artists) == QStringLiteral("artists"));
    CHECK(tabs.follow(library, artists) == QStringLiteral("artists")); // 重複呼叫沒有作用
    CHECK(tabs.follow(QStringLiteral("playlist"), playlist).isEmpty());
    CHECK(tabs.tab() == QStringLiteral("artists")); // 離開音樂庫時不動
    CHECK(tabs.follow(library, tracks) == QStringLiteral("tracks"));

    // 一路返回
    CHECK(tabs.follow(QStringLiteral("playlist"), playlist).isEmpty());
    CHECK(tabs.follow(library, artists) == QStringLiteral("artists"));
    CHECK(tabs.follow(library, {}) == QStringLiteral("folders"));

    // 不是返回、也沒帶 tab：照上次的分頁
    CHECK(tabs.follow(QStringLiteral("library/tracks"), {}) == QStringLiteral("tracks"));
    CHECK(tabs.follow(QStringLiteral("library/album"), {{QStringLiteral("albumId"), 1}}).isEmpty());
    CHECK(tabs.follow(library, {}) == QStringLiteral("tracks"));
}

TEST_CASE("AC-10-7：專輯分頁的捲動位置記一次、取一次（專輯詳細頁返回時用）") {
    ensureApp();
    LibraryTabs tabs(nullptr);
    CHECK(tabs.takeAlbumsScroll() < 0); // 沒記過
    tabs.setAlbumsScroll(480.0);
    CHECK(tabs.takeAlbumsScroll() == 480.0);
    CHECK(tabs.takeAlbumsScroll() < 0); // 取過就清掉
}

TEST_CASE("AC-10-7：同一次「前往藝人」只套用一次，沒帶 request 的每次都套用（T-205）") {
    ensureApp();
    LibraryTabs tabs(nullptr);
    CHECK(tabs.takeArtistRequest(QVariant(1.0)));
    CHECK_FALSE(tabs.takeArtistRequest(QVariant(1.0)));
    CHECK(tabs.takeArtistRequest(QVariant(2.0)));
    CHECK(tabs.takeArtistRequest(QVariant()));
    CHECK(tabs.takeArtistRequest(QVariant()));
    CHECK_FALSE(tabs.takeArtistRequest(QVariant(2.0)));
}
