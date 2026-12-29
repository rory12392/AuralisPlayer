// 目前曲目的波形輪廓服務（AC-37-5，T-235）：目前這首與下一首、換曲不留上一首的、取消、播放中暫緩
// 與恢復（停住時別的連線可以寫資料庫、檔案可以改名）、失敗後檔案沒變不重試、停止時不讀檔、結束程式不卡住。
// 停止時與下一首的檔案被換掉、沒變時不閃（T-246）。
#include "waveform_service_fixture.h"

#include <catch2/generators/catch_generators.hpp>

#include <QElapsedTimer>
#include <QFile>

using namespace auralis;
using namespace auralis::core;
using namespace auralis::test;
using Fixture = auralis::test::WaveformFixture;

TEST_CASE("AC-37-5：播放時算目前這首，再算下一首；不算其他的，也不重複排") {
    Fixture f(QStringLiteral("t-235-next"));
    CHECK(f.service->peaks().isEmpty());
    f.play(1);
    REQUIRE(f.waitPeaks());
    CHECK(f.showsPeaksOf(1));
    REQUIRE(f.waitIdle());
    // 四首裡只碰目前與下一首；每首一件查快取、一件分析
    CHECK(f.factory->opened == 2);
    CHECK(f.submitted.count() == 4);
    CHECK(f.rows() == 2);

    // 暫停、繼續、佇列後面的變動都不會再排
    f.playback.pause();
    f.playback.play();
    f.playback.enqueueLast({f.tracks.at(0)});
    REQUIRE(f.waitIdle());
    CHECK(f.submitted.count() == 4);

    // 換到下一首：已經算好，當下就有
    f.playback.next();
    CHECK(f.showsPeaksOf(2));
}

TEST_CASE("AC-37-5：換曲的當下就換掉或清空，不會留著上一首的輪廓") {
    Fixture f(QStringLiteral("t-235-switch"));
    f.play(0);
    REQUIRE(f.waitPeaks());
    REQUIRE(f.waitIdle());
    QSignalSpy changed(f.service.get(), &WaveformService::changed);
    f.playback.playAt(3); // 還沒算過的那首
    CHECK(f.service->peaks().isEmpty());
    CHECK(changed.count() == 1);
    REQUIRE(f.waitPeaks());
    CHECK(f.showsPeaksOf(3));
    REQUIRE(f.waitIdle());
    // 換回算過的那首：從快取拿到的也是它自己的
    f.playback.playAt(0);
    REQUIRE(f.waitPeaks());
    CHECK(f.showsPeaksOf(0));
    // 佇列清空、沒有目前曲目
    f.playback.reset(0, -1);
    CHECK(f.service->peaks().isEmpty());
}

TEST_CASE("AC-37-5：分析到一半換曲就取消舊的，舊的不寫進快取；同時只讀一個檔案") {
    Fixture f(QStringLiteral("t-235-cancel"), 60.0);
    {
        ReadGate gate(*f.factory);
        f.play(0);
        REQUIRE(gate.wait());
        f.playback.playAt(2);
        f.playback.playAt(3);
        QTest::qWait(50);
        CHECK(f.factory->opened == 1); // 舊的還沒停，新的不會開始
        gate.open();
        REQUIRE(f.waitPeaks());
    }
    CHECK(f.showsPeaksOf(3));
    REQUIRE(f.waitIdle());
    CHECK(f.factory->opened == 2);
    const auto keys = allRows(f.database, QStringLiteral("SELECT path_key FROM waveform_cache"));
    REQUIRE(keys.size() == 1);
    CHECK(keys.first().first().toString().endsWith(QStringLiteral("3.mem")));
}

TEST_CASE("AC-37-5、AC-32-3：播放中暫緩時不分析；停在檢查點時別的連線可以寫，恢復後做完") {
    Fixture f(QStringLiteral("t-235-defer"), 60.0);
    SECTION("還沒開始就暫緩：不開檔，恢復後才算") {
        f.jobs.setDeferring(true);
        f.play(0);
        REQUIRE(QTest::qWaitFor([&] { return f.jobs.deferredCount() == 1; }, kWaitMs));
        QTest::qWait(100);
        CHECK(f.factory->opened == 0);
        CHECK(f.service->peaks().isEmpty());
        f.jobs.setDeferring(false);
        CHECK(f.waitPeaks());
    }
    SECTION("分析到一半才暫緩：停在檢查點，沒有握著資料庫") {
        ReadGate gate(*f.factory, 20);
        f.play(0);
        REQUIRE(gate.wait());
        f.jobs.setDeferring(true);
        gate.open();
        REQUIRE(QTest::qWaitFor([&] { return f.jobs.deferredCount() == 1; }, kWaitMs));
        QTest::qWait(100);
        const int reads = f.factory->reads;
        QTest::qWait(200);
        CHECK(f.factory->reads == reads);
        // 停住時別的連線拿得到寫入鎖。工作一直停著，握著鎖的話這裡會等到逾時而失敗；
        // 不量時間：硬碟忙時開檔與寫入本身就會超過 1 秒（P-228）
        CHECK(openDb(f.database)
                  ->executeScript(QStringLiteral("BEGIN IMMEDIATE; INSERT INTO playlists VALUES "
                                                 "(1, '清單', 0, 1, 1); COMMIT;"))
                  .hasValue());
        CHECK(f.jobs.deferredCount() == 1);
        f.jobs.setDeferring(false);
        CHECK(f.waitPeaks());
    }
    SECTION("暫緩中已經算過的照樣從快取拿") {
        f.play(0);
        REQUIRE(f.waitPeaks());
        REQUIRE(f.waitIdle());
        f.service.reset();
        f.service = std::make_unique<WaveformService>(f.playback, f.sources, f.jobs, f.database);
        f.jobs.setDeferring(true);
        const int opened = f.factory->opened;
        f.playback.playAt(0);
        CHECK(f.waitPeaks());
        CHECK(f.factory->opened == opened);
    }
    SECTION("暫緩中換曲與結束都不卡住") {
        ReadGate gate(*f.factory, 20);
        f.play(0);
        REQUIRE(gate.wait());
        f.jobs.setDeferring(true);
        gate.open();
        REQUIRE(QTest::qWaitFor([&] { return f.jobs.deferredCount() == 1; }, kWaitMs));
        QElapsedTimer timer;
        timer.start();
        f.service.reset();
        CHECK(timer.elapsed() < 3000);
        CHECK(f.rows() == 0);
    }
}

TEST_CASE("AC-37-5、AC-32-3：分析到一半暫緩時不開著音樂檔，可以改名；恢復後從頭算完") {
    Fixture f(QStringLiteral("t-235-defer-file"));
    f.factory->realFiles = true;
    const QString path = f.tracks.at(0).path;
    const AudioFormat format = pcmFormat(44100, 16);
    writeSegmentsFlac(path, format, segmentsPcm(format, {{30.0, toneAmplitude(path)}}));
    ReadGate gate(*f.factory, 20);
    f.playback.playFrom({f.tracks.at(0)}, 0);
    f.playback.playAt(0);
    REQUIRE(gate.wait());
    const QString renamed = f.dir + QStringLiteral("\\renamed.mem");
    CHECK_FALSE(QFile::rename(path, renamed)); // 正在讀：檔案真的開著
    f.jobs.setDeferring(true);
    gate.open();
    REQUIRE(QTest::qWaitFor([&] { return f.jobs.deferredCount() == 1; }, kWaitMs));
    CHECK(QFile::rename(path, renamed));
    CHECK(QFile::rename(renamed, path));
    CHECK(f.factory->opened == 1);
    CHECK(f.service->peaks().isEmpty());
    f.jobs.setDeferring(false);
    REQUIRE(f.waitPeaks());
    CHECK(f.showsPeaksOf(0));
    CHECK(f.factory->opened == 2);
    REQUIRE(f.waitIdle());
    CHECK(f.rows() == 1);
}

TEST_CASE("AC-37-5：算不出來的曲目不留半套，檔案沒變就不再試；檔案改變後重算") {
    Fixture f(QStringLiteral("t-235-fail"));
    SECTION("讀到一半失敗") {
        f.factory->failAfter = 10;
        f.play(0);
        REQUIRE(f.waitIdle());
        CHECK(f.service->peaks().isEmpty());
        CHECK(f.rows() == 0);
        CHECK(f.factory->opened == 2);
        f.playback.playAt(1);
        REQUIRE(f.waitIdle());
        f.playback.playAt(0);
        REQUIRE(f.waitIdle());
        // 只多試了新出現的那首（索引 2）
        CHECK(f.factory->opened == 3);
    }
    SECTION("失敗之後檔案改了：再試一次；沒改的不試") {
        f.factory->failAfter = 0;
        f.play(0);
        REQUIRE(f.waitIdle());
        REQUIRE(f.factory->opened == 2); // 索引 0、1 都失敗
        f.factory->failAfter = -1;
        writeBytes(f.tracks.at(0).path, QByteArray(99, 'y'));
        f.playback.playAt(2);
        REQUIRE(f.waitIdle());
        REQUIRE(f.factory->opened == 4);
        f.playback.playAt(0);
        REQUIRE(f.waitIdle());
        CHECK(f.showsPeaksOf(0));
        CHECK(f.factory->opened == 5); // 索引 1 沒改，不再試
        CHECK(f.rows() == 3);
    }
    SECTION("檔案不在，補上之後重播同一首：再試一次") {
        const QString path = f.tracks.at(0).path;
        REQUIRE(QFile::remove(path));
        f.playback.playFrom({f.tracks.at(0)}, 0);
        f.playback.playAt(0);
        REQUIRE(f.waitIdle());
        CHECK(f.factory->opened == 0);
        writeBytes(path, QByteArray(10, 'x'));
        f.playback.stop();
        f.playback.playAt(0);
        REQUIRE(f.waitIdle());
        CHECK(f.showsPeaksOf(0));
        CHECK(f.factory->opened == 1);
    }
    SECTION("分析途中檔案被換掉：不存") {
        f.factory->onRead = [&](const QString& path, int read) {
            if (read == 10) {
                writeBytes(path, QByteArray(99, 'y'));
            }
        };
        f.playback.playFrom({f.tracks.at(0)}, 0);
        f.playback.playAt(0);
        REQUIRE(f.waitIdle());
        CHECK(f.service->peaks().isEmpty());
        CHECK(f.rows() == 0);
    }
    SECTION("上次算過之後檔案改了：重算並取代") {
        f.playback.playFrom({f.tracks.at(0)}, 0);
        f.playback.playAt(0);
        REQUIRE(f.waitPeaks());
        REQUIRE(f.waitIdle());
        writeBytes(f.tracks.at(0).path, QByteArray(99, 'y'));
        f.service = std::make_unique<WaveformService>(f.playback, f.sources, f.jobs, f.database);
        f.playback.pause();
        REQUIRE(f.waitPeaks());
        REQUIRE(f.waitIdle());
        CHECK(f.factory->opened == 2);
        CHECK(f.rows() == 1);
    }
}

TEST_CASE("AC-37-5：停止時檔案被換掉，再播放時清掉舊的輪廓並重算") {
    Fixture f(QStringLiteral("t-246-replaced"));
    f.playback.playFrom({f.tracks.at(0)}, 0);
    f.playback.playAt(0);
    REQUIRE(f.waitPeaks());
    REQUIRE(f.waitIdle());
    REQUIRE(f.factory->opened == 1);
    f.playback.stop();
    const int before = f.submitted.count();
    QSignalSpy changed(f.service.get(), &WaveformService::changed);

    SECTION("重算並取代快取") {
        writeBytes(f.tracks.at(0).path, QByteArray(99, 'y'));
        REQUIRE(f.waitIdle());
        CHECK(f.submitted.count() == before); // 停止時不核對
        f.playback.play();
        REQUIRE(f.waitIdle());
        CHECK(f.factory->opened == 2);
        CHECK(changed.count() == 2); // 清掉一次、算好一次
        CHECK(f.showsPeaksOf(0));
        CHECK(f.rows() == 1);
    }
    SECTION("播放中暫緩分析時也先清掉") {
        writeBytes(f.tracks.at(0).path, QByteArray(99, 'y'));
        f.jobs.setDeferring(true);
        f.playback.play();
        REQUIRE(QTest::qWaitFor([&] { return f.jobs.deferredCount() == 1; }, kWaitMs));
        CHECK(f.service->peaks().isEmpty());
        CHECK(f.factory->opened == 1);
        f.jobs.setDeferring(false);
        REQUIRE(f.waitPeaks());
        CHECK(f.showsPeaksOf(0));
    }
    SECTION("檔案不見了：清掉，放回來再播放時從快取拿") {
        const QString path = f.tracks.at(0).path;
        const QString moved = f.dir + QStringLiteral("\\moved.mem");
        REQUIRE(QFile::rename(path, moved));
        f.playback.play();
        REQUIRE(f.waitIdle());
        CHECK(f.service->peaks().isEmpty());
        f.playback.stop();
        REQUIRE(QFile::rename(moved, path));
        f.playback.play();
        REQUIRE(f.waitIdle());
        CHECK(f.showsPeaksOf(0));
        CHECK(f.factory->opened == 1);
    }
}

TEST_CASE("AC-37-5：下一首預先算好之後被換掉，切過去時重算") {
    Fixture f(QStringLiteral("t-246-next"));
    f.play(0);
    REQUIRE(f.waitPeaks());
    REQUIRE(f.waitIdle());
    REQUIRE(f.factory->opened == 2);
    writeBytes(f.tracks.at(1).path, QByteArray(99, 'y'));
    QSignalSpy changed(f.service.get(), &WaveformService::changed);
    f.playback.next();
    CHECK(changed.count() == 1);
    REQUIRE(f.waitIdle());
    CHECK(f.showsPeaksOf(1));
    CHECK(f.factory->opened == 4); // 索引 1 重算、索引 2 是新的下一首
    CHECK(changed.count() == 3);   // 換曲、清掉、算好
}

TEST_CASE("AC-37-5：檔案沒變時只核對，不重新分析、輪廓不閃") {
    Fixture f(QStringLiteral("t-246-unchanged"));
    const bool withDatabase = GENERATE(true, false);
    if (!withDatabase) {
        // 存不進快取的時候也一樣
        f.service.reset();
        f.database.clear();
        f.service = std::make_unique<WaveformService>(f.playback, f.sources, f.jobs, f.database);
    }
    f.play(0);
    REQUIRE(f.waitPeaks());
    REQUIRE(f.waitIdle());
    REQUIRE(f.factory->opened == 2);
    int before = f.submitted.count();
    QSignalSpy changed(f.service.get(), &WaveformService::changed);
    f.playback.stop();
    f.playback.play();
    REQUIRE(f.waitIdle());
    CHECK(f.submitted.count() > before); // 核對過
    CHECK(changed.count() == 0);
    CHECK(f.showsPeaksOf(0));
    CHECK(f.factory->opened == 2);

    // 核對途中又停止再播放：照樣核對完，不重新分析
    f.playback.stop();
    f.playback.play();
    f.playback.stop();
    f.playback.play();
    REQUIRE(f.waitIdle());
    CHECK(changed.count() == 0);
    CHECK(f.factory->opened == 2);

    before = f.submitted.count();
    f.playback.next();
    CHECK(f.showsPeaksOf(1));
    REQUIRE(f.waitIdle());
    CHECK(f.submitted.count() > before);
    CHECK(changed.count() == 1); // 只有換曲
    CHECK(f.showsPeaksOf(1));
    CHECK(f.factory->opened == 3); // 只多了新的下一首
}

TEST_CASE("AC-37-5：停止時不讀檔案，進行中的分析也停掉") {
    Fixture f(QStringLiteral("t-235-stopped"), 60.0);
    f.playback.playFrom(f.tracks, 0); // 假服務的 playFrom 不改狀態：還是停止
    REQUIRE(f.waitIdle());
    CHECK(f.submitted.count() == 0);

    ReadGate gate(*f.factory);
    f.playback.playAt(0);
    REQUIRE(gate.wait());
    f.playback.stop();
    gate.open();
    REQUIRE(f.waitIdle());
    CHECK(f.service->peaks().isEmpty());
    CHECK(f.rows() == 0);
    CHECK(f.factory->opened == 1);
}

TEST_CASE("AC-37-5：沒有資料庫時照樣算得出來，只是不存") {
    Fixture f(QStringLiteral("t-235-nodb"));
    f.service.reset();
    const QString none;
    WaveformService service(f.playback, f.sources, f.jobs, none);
    f.play(0);
    CHECK(QTest::qWaitFor([&] { return !service.peaks().isEmpty(); }, kWaitMs));
}
