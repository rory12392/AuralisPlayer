// 播放中暫緩音樂庫的自動工作（AC-32-3）：自動的掃描與補值被留住或停在檢查點，停住時資料庫照樣
// 可以寫；使用者的掃描不被擋住；取消與結束程式不卡住。直接呼叫 JobRunner::setDeferring()。
#include "library/library_manager.h"
#include "library/library_query_impl.h"
#include "library/library_watcher.h"
#include "library/migrator.h"
#include "library/sqlite_connection.h"
#include "library_fixtures.h"
#include "test_qt_app.h"

#include <auralis/job_runner.h>

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include <atomic>
#include <memory>
#include <vector>

using namespace auralis;
using namespace auralis::core;
using namespace auralis::test;
using Trigger = LibraryManager::ScanTrigger;

namespace {

/// 比掃描器一批（256 首）多，第一批寫完後還有一個檢查點。
constexpr int kManyFiles = 300;
constexpr int kFirstBatch = 256;

/// 在工作執行緒回報進度的地方攔住它，測試才能在確定的位置開始暫緩。
class ProgressGate {
public:
    explicit ProgressGate(JobRunner& jobs) {
        m_connection = QObject::connect(
            &jobs, &JobRunner::progress, &jobs,
            [this](quint64, double fraction) {
                if (!m_active) {
                    return;
                }
                m_fraction = fraction;
                m_reached.release();
                m_proceed.acquire();
                // 掃描的進度至少隔 100 毫秒才回報，慢一點讓下一次也會回報
                QThread::msleep(120);
            },
            Qt::DirectConnection);
    }
    ~ProgressGate() {
        open();
        QObject::disconnect(m_connection);
    }
    /// 等工作回報超過 0 的進度；返回時它停在回報的地方。
    bool waitForProgress() {
        while (m_reached.tryAcquire(1, 20000)) {
            if (m_fraction > 0) {
                return true;
            }
            m_proceed.release();
        }
        return false;
    }
    /// 放行，之後不再攔。
    void open() {
        m_active = false;
        m_proceed.release();
    }

private:
    QMetaObject::Connection m_connection;
    std::atomic<bool> m_active{true};
    std::atomic<double> m_fraction{0};
    QSemaphore m_reached;
    QSemaphore m_proceed;
};

struct Service {
    QString dir;
    QString root;
    QString databasePath;
    JobRunner jobs{1}; // 一條執行緒：停住的工作佔著名額時，後面的工作會卡住
    LibraryQueryImpl query{databasePath};
    std::unique_ptr<LibraryManager> manager;
    std::unique_ptr<SqliteConnection> db;

    explicit Service(const QString& name) {
        ensureQtApp("auralis_core_tests");
        dir = freshTestDir(QStringLiteral("t-220-") + name);
        root = dir + QStringLiteral("\\音樂");
        databasePath = dir + QStringLiteral("\\library.db");
        REQUIRE(migrateDatabase(databasePath).hasValue());
        manager = std::make_unique<LibraryManager>(jobs, query, databasePath);
        auto opened = SqliteConnection::open(databasePath);
        REQUIRE(opened.hasValue());
        db = std::move(opened).value();
    }

    void waitIdle() {
        REQUIRE(QTest::qWaitFor([this] { return !manager->isScanning(); }, 60000));
    }
    void execute(const QString& sql) {
        const auto done = db->execute(sql);
        INFO((done ? QString() : done.error().message).toStdString());
        REQUIRE(done.hasValue());
    }
    int trackCount() {
        const auto rows = db->query(QStringLiteral("SELECT count(*) FROM tracks"));
        REQUIRE(rows.hasValue());
        return rows.value().first().first().toInt();
    }
    /// 另一條連線現在能不能馬上寫（播放清單、播放紀錄走的路）。
    void checkWritable() {
        QElapsedTimer elapsed;
        elapsed.start();
        execute(QStringLiteral("BEGIN IMMEDIATE"));
        execute(QStringLiteral("INSERT INTO play_events (path, path_key, subsong, played_at, "
                               "listened_ms, duration_ms) VALUES ('a', 'a', 0, 1, 1, 1)"));
        execute(QStringLiteral("COMMIT"));
        CHECK(elapsed.elapsed() < 1000);
    }

    /// 加入有 kManyFiles 首的資料夾，之後清空曲目，讓下一次掃描全部重讀。
    void prepareManyFiles() {
        const QString first = root + QStringLiteral("\\0.flac");
        writeFlac(first, {});
        for (int i = 1; i < kManyFiles; ++i) {
            REQUIRE(QFile::copy(first, root + QStringLiteral("\\%1.flac").arg(i)));
        }
        REQUIRE(manager->addFolder(root) == LibraryManager::AddResult::Added);
        waitIdle();
        REQUIRE(trackCount() == kManyFiles);
        execute(QStringLiteral("DELETE FROM files"));
        REQUIRE(trackCount() == 0);
    }

    /// 開始一次自動的掃描，讓它停在第一批寫完之後的檢查點。
    void parkAutomaticScan() {
        prepareManyFiles();
        ProgressGate gate(jobs);
        // 占住寫入鎖，掃描開始後會等在第一次寫入：超過回報進度的最短間隔，下一次一定會回報
        execute(QStringLiteral("BEGIN IMMEDIATE"));
        manager->rescan({}, Trigger::Automatic);
        QThread::msleep(1000);
        execute(QStringLiteral("COMMIT"));
        REQUIRE(gate.waitForProgress());
        jobs.setDeferring(true);
        CHECK_FALSE(manager->scanDeferred()); // 還沒走到檢查點
        gate.open();
        REQUIRE(QTest::qWaitFor([this] { return manager->scanDeferred(); }, 20000));
    }
};

/// 每次掃描完記下它掃到幾個檔案（用檔案數分辨掃的是哪個資料夾）。
std::shared_ptr<std::vector<int>> recordScans(LibraryManager& manager) {
    auto scanned = std::make_shared<std::vector<int>>();
    QObject::connect(&manager, &LibraryManager::lastReportChanged, &manager,
                     [&manager, scanned] { scanned->push_back(manager.lastReport().scanned); });
    return scanned;
}

} // namespace

TEST_CASE("AC-32-3：自動掃描停在檢查點時資料庫可以寫入，恢復後接著掃完") {
    Service sv(QStringLiteral("parked"));
    sv.parkAutomaticScan();
    CHECK(sv.manager->isScanning());
    CHECK(sv.jobs.deferredCount() == 1);
    CHECK(sv.trackCount() == kFirstBatch); // 停在兩批之間
    sv.checkWritable();
    QTest::qWait(200);
    CHECK(sv.trackCount() == kFirstBatch);

    QSignalSpy deferredChanged(sv.manager.get(), &LibraryManager::scanDeferredChanged);
    sv.jobs.setDeferring(false);
    CHECK_FALSE(sv.manager->scanDeferred());
    CHECK(deferredChanged.size() == 1);
    sv.waitIdle();
    CHECK(sv.trackCount() == kManyFiles);
    CHECK(sv.manager->lastReport().scanned == kManyFiles);
    CHECK_FALSE(sv.manager->lastReport().cancelled);
}

TEST_CASE("AC-32-3：自動掃描停住時使用者要求掃描，目前這筆做完、使用者的接著做，不等恢復") {
    Service sv(QStringLiteral("promote"));
    sv.parkAutomaticScan();
    const auto scanned = recordScans(*sv.manager);
    sv.manager->rescan(sv.root);
    CHECK_FALSE(sv.manager->scanDeferred());
    sv.waitIdle(); // 仍在暫緩中
    CHECK(*scanned == std::vector<int>{kManyFiles, kManyFiles});
    CHECK(sv.trackCount() == kManyFiles);
}

TEST_CASE("AC-32-3：使用者的掃描先做，同一個資料夾的自動掃描改成使用者的、不重複排") {
    Service sv(QStringLiteral("order"));
    const QString a = sv.root + QStringLiteral("\\A");
    const QString b = sv.root + QStringLiteral("\\B");
    writeFlac(a + QStringLiteral("\\1.flac"), {});
    writeFlac(b + QStringLiteral("\\1.flac"), {});
    writeFlac(b + QStringLiteral("\\2.flac"), {});
    REQUIRE(sv.manager->addFolder(a) == LibraryManager::AddResult::Added);
    REQUIRE(sv.manager->addFolder(b) == LibraryManager::AddResult::Added);
    sv.waitIdle();
    const auto scanned = recordScans(*sv.manager);

    sv.jobs.setDeferring(true);
    sv.manager->rescan();                      // 正在做：全部（3 個檔）
    sv.manager->rescan(a, Trigger::Automatic); // 1 個檔
    sv.manager->rescan(b, Trigger::Automatic); // 2 個檔
    sv.manager->rescan(b);                     // 併進上一筆，排到 a 前面
    REQUIRE(QTest::qWaitFor([&] { return sv.manager->scanDeferred(); }, 20000));
    CHECK(*scanned == std::vector<int>{3, 2});
    CHECK(sv.jobs.deferredCount() == 1);

    sv.jobs.setDeferring(false);
    sv.waitIdle();
    CHECK(*scanned == std::vector<int>{3, 2, 1});
}

TEST_CASE("AC-32-3：啟動時的檢查與補值被暫緩；加入與移除資料夾照常執行") {
    Service sv(QStringLiteral("startup"));
    writeFlac(sv.root + QStringLiteral("\\1.flac"), {});
    REQUIRE(sv.manager->addFolder(sv.root) == LibraryManager::AddResult::Added);
    sv.waitIdle();

    sv.jobs.setDeferring(true);
    QSignalSpy deferredChanged(sv.manager.get(), &LibraryManager::scanDeferredChanged);
    LibraryWatcher watcher(*sv.manager);
    watcher.start();
    CHECK(sv.manager->isScanning());
    CHECK(sv.manager->scanDeferred());
    CHECK(deferredChanged.size() == 1);
    CHECK(sv.jobs.deferredCount() == 2); // 掃描與補值

    const QString other = sv.dir + QStringLiteral("\\另一個");
    writeFlac(other + QStringLiteral("\\1.flac"), {});
    REQUIRE(sv.manager->addFolder(other) == LibraryManager::AddResult::Added);
    sv.waitIdle();
    CHECK(sv.trackCount() == 2);
    CHECK(sv.jobs.deferredCount() == 1); // 補值還留著

    sv.manager->rescan({}, Trigger::Automatic);
    REQUIRE(sv.manager->scanDeferred());
    sv.manager->removeFolder(other);
    // 移除後重新排的一次全部掃描算在使用者的移除裡，也不等
    sv.waitIdle();
    CHECK(sv.trackCount() == 1);
}

TEST_CASE("AC-32-3：取消被暫緩的掃描馬上結束，不等恢復") {
    Service sv(QStringLiteral("cancel"));
    SECTION("停在檢查點的") {
        sv.parkAutomaticScan();
        sv.manager->cancelScan();
        sv.waitIdle();
        CHECK(sv.manager->lastReport().cancelled);
        CHECK(sv.trackCount() == kFirstBatch); // 已寫入的保留
    }
    SECTION("還沒開始的") {
        sv.jobs.setDeferring(true);
        sv.manager->rescan({}, Trigger::Automatic);
        REQUIRE(sv.manager->scanDeferred());
        sv.manager->cancelScan();
        sv.waitIdle();
    }
    SECTION("還沒交給 JobRunner 就取消的") {
        sv.jobs.setDeferring(true);
        const auto once = QObject::connect(sv.manager.get(), &LibraryManager::scanningChanged,
                                           [&] { sv.manager->cancelScan(); });
        sv.manager->rescan({}, Trigger::Automatic);
        QObject::disconnect(once);
        sv.waitIdle();
    }
    CHECK(sv.jobs.deferredCount() == 0);
}

TEST_CASE("AC-32-3：掃描被暫緩時結束程式不卡住") {
    Service sv(QStringLiteral("quit-scan"));
    SECTION("停在檢查點的") {
        sv.parkAutomaticScan();
    }
    SECTION("還沒開始的，另有補值也被留住") {
        sv.jobs.setDeferring(true);
        sv.manager->rescan({}, Trigger::Automatic);
        sv.manager->startMetaBackfill();
        REQUIRE(sv.jobs.deferredCount() == 2);
    }
    QElapsedTimer elapsed;
    elapsed.start();
    sv.manager.reset();
    CHECK(elapsed.elapsed() < 5000);
    CHECK(sv.jobs.waitForDone(10000));
}

TEST_CASE("AC-32-3：補值停在檢查點時資料庫可以寫入，恢復後補完；停住時結束程式不等到逾時") {
    Service sv(QStringLiteral("backfill"));
    for (int i = 0; i < 5; ++i) {
        writeFlac(sv.root + QStringLiteral("\\%1.flac").arg(i), {});
    }
    REQUIRE(sv.manager->addFolder(sv.root) == LibraryManager::AddResult::Added);
    sv.waitIdle();
    sv.execute(QStringLiteral("UPDATE tracks SET bitrate = NULL, meta_backfill = 1"));
    const auto pending = [&sv] {
        const auto rows =
            sv.db->query(QStringLiteral("SELECT count(*) FROM tracks WHERE meta_backfill = 1"));
        REQUIRE(rows.hasValue());
        return rows.value().first().first().toInt();
    };
    {
        ProgressGate gate(sv.jobs);
        sv.manager->startMetaBackfill();
        REQUIRE(gate.waitForProgress());
        sv.jobs.setDeferring(true);
        gate.open();
        REQUIRE(QTest::qWaitFor([&] { return sv.jobs.deferredCount() == 1; }, 20000));
    }
    CHECK_FALSE(sv.manager->scanDeferred()); // 補值不是掃描
    CHECK(pending() == 5);
    sv.checkWritable();

    SECTION("恢復") {
        sv.jobs.setDeferring(false);
        REQUIRE(sv.jobs.waitForDone(20000));
        CHECK(pending() == 0);
    }
    SECTION("結束程式") {
        QElapsedTimer elapsed;
        elapsed.start();
        sv.manager.reset();
        CHECK(elapsed.elapsed() < 3000);
        CHECK(sv.jobs.waitForDone(10000));
    }
}
