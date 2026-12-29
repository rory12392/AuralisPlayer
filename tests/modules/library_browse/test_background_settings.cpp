// 在背景寫檔的設定（T-244，AC-37-8）：切頁存 LIB/tab 時不等磁碟；讀得到剛設的值，最後的值不會掉。
#include "background_settings.h"
#include "lib_test_helpers.h"
#include "library_tabs.h"
#include "modules/core_services.h"
#include "modules/module_manager.h"

#include <auralis/module_settings.h>

#include <QSemaphore>
#include <QSettings>
#include <QStringList>
#include <QTemporaryDir>
#include <QThread>

#include <catch2/catch_test_macros.hpp>

#include <mutex>

using namespace auralis;
using namespace auralis::test;
using namespace auralis::mod::lib;

namespace {

/// 很慢的磁碟：在別的執行緒寫入時，要等 allow 放行才寫；記下每次寫的值與有沒有在建立它的執行緒寫。
class SlowSettings final : public ModuleSettings {
public:
    QSemaphore started;
    QSemaphore allow;

    QVariant value(const QString& key, const QVariant& defaultValue) const override {
        const std::lock_guard lock(m_mutex);
        return m_values.value(key, defaultValue);
    }
    void setValue(const QString& key, const QVariant& value) override {
        if (QThread::currentThread() == m_owner) {
            m_ownerWrites = true;
        } else {
            started.release();
            allow.acquire();
        }
        const std::lock_guard lock(m_mutex);
        m_values[key] = value;
        m_written.append(value.toString());
    }
    bool contains(const QString& key) const override {
        const std::lock_guard lock(m_mutex);
        return m_values.contains(key);
    }
    void remove(const QString& key) override {
        const std::lock_guard lock(m_mutex);
        m_values.remove(key);
    }
    QStringList written() const {
        const std::lock_guard lock(m_mutex);
        return m_written;
    }
    bool ownerWrites() const { return m_ownerWrites; }

private:
    QThread* m_owner = QThread::currentThread();
    bool m_ownerWrites = false;
    mutable std::mutex m_mutex;
    QHash<QString, QVariant> m_values;
    QStringList m_written;
};

const QString kTab = QStringLiteral("tab");

} // namespace

TEST_CASE("AC-37-8：連續切頁不在介面執行緒寫設定檔，讀得到新值，只再寫最後一頁") {
    ensureApp();
    SlowSettings disk;
    {
        BackgroundSettings settings(disk);
        LibraryTabs tabs(&settings);
        tabs.setTab(QStringLiteral("artists"));
        CHECK_FALSE(disk.ownerWrites());
        REQUIRE(disk.started.tryAcquire(1, 5000)); // 第一次正在寫，磁碟還沒好
        tabs.setTab(QStringLiteral("folders"));
        tabs.setTab(QStringLiteral("tracks"));
        CHECK(settings.value(kTab).toString() == QStringLiteral("tracks"));
        CHECK(settings.contains(kTab));
        CHECK(disk.written().isEmpty());
        disk.allow.release(10);
    }
    // 解構時等寫完
    CHECK(disk.written() == QStringList{QStringLiteral("artists"), QStringLiteral("tracks")});
    CHECK_FALSE(disk.ownerWrites());
}

TEST_CASE("AC-37-8：沒從這裡寫過的鍵照原本的設定讀，刪掉之後讀不到") {
    ensureApp();
    SlowSettings disk;
    disk.allow.release(10);
    disk.setValue(QStringLiteral("albumsView"), QStringLiteral("list"));
    BackgroundSettings settings(disk);
    CHECK(settings.value(QStringLiteral("albumsView")).toString() == QStringLiteral("list"));
    CHECK(settings.value(kTab, QStringLiteral("預設")).toString() == QStringLiteral("預設"));
    CHECK_FALSE(settings.contains(kTab));
    settings.setValue(kTab, QStringLiteral("folders"));
    settings.remove(kTab);
    CHECK_FALSE(settings.contains(kTab));
    settings.flush();
    CHECK_FALSE(disk.contains(kTab));
}

TEST_CASE("AC-10-7：模組停止時，最後切到的分頁已經寫進 settings.ini") {
    ensureApp();
    QTemporaryDir dir(QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/t-244-tab-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString ini = dir.filePath(QStringLiteral("settings.ini"));
    core::CoreServices services;
    core::ModuleManager manager(services, ini);
    manager.startAll();
    LibraryTabs* tabs = LibraryTabs::create(nullptr, nullptr);
    tabs->setTab(QStringLiteral("artists"));
    tabs->setTab(QStringLiteral("folders"));
    manager.stopAll();
    CHECK(QSettings(ini, QSettings::IniFormat).value(QStringLiteral("LIB/tab")).toString() ==
          QStringLiteral("folders"));
}
