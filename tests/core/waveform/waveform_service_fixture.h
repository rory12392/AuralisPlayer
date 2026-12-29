#pragma once

// 波形輪廓服務的測試共用：假的播放服務與音源、真的資料庫與背景工作；停住讀取的閘門。
#include "library_fixtures.h"
#include "migration_test_helpers.h"
#include "test_qt_app.h"
#include "ui/fake_playback_service.h"
#include "waveform_fixtures.h"

#include "audio/source_registry_impl.h"
#include "library/migrator.h"
#include "waveform/waveform_analyzer.h"
#include "waveform/waveform_service.h"

#include <auralis/job_runner.h>

#include <catch2/catch_test_macros.hpp>

#include <QSemaphore>
#include <QSignalSpy>
#include <QTest>

#include <memory>

namespace auralis::test {

/// 等工作做完的上限。平常不到 2 秒；整組測試平行跑、硬碟忙時量到慢 60 倍，只防卡死不量速度。
inline constexpr int kWaitMs = 120000;

struct WaveformFixture {
    explicit WaveformFixture(const QString& name, double seconds = 5.0)
        : factory(std::make_shared<ToneFactory>(seconds)) {
        ensureQtApp("test_waveform_service");
        dir = freshTestDir(name);
        database = dir + QStringLiteral("\\library.db");
        REQUIRE(core::migrateDatabase(database).hasValue());
        sources.add(factory);
        for (int i = 0; i < 4; ++i) {
            const QString path = dir + QStringLiteral("\\%1.mem").arg(i);
            writeBytes(path, QByteArray(10 + i, 'x'));
            tracks.append({path, 0});
        }
        service = std::make_unique<core::WaveformService>(playback, sources, jobs, database);
    }

    void play(int index) {
        playback.playFrom(tracks, index);
        playback.playAt(index);
    }
    /// 目前的輪廓是不是這一首的（每首假曲目的振幅都不同）。
    bool showsPeaksOf(int index) const {
        const QByteArray peaks = service->peaks();
        return peaks.size() == core::kWaveformPoints &&
               peaksNear(peaks, 0, core::kWaveformPoints, toneAmplitude(tracks.at(index).path));
    }
    bool waitPeaks() {
        return QTest::qWaitFor([this] { return !service->peaks().isEmpty(); }, kWaitMs);
    }
    /// 等到沒有工作在跑，也沒有新的被排進來。
    bool waitIdle() {
        for (int quiet = 0; quiet < 3;) {
            const int before = submitted.count();
            if (!jobs.waitForDone(kWaitMs)) {
                return false;
            }
            QTest::qWait(20);
            quiet = submitted.count() == before ? quiet + 1 : 0;
        }
        return true;
    }
    int rows() {
        return scalar(*openDb(database), QStringLiteral("SELECT count(*) FROM waveform_cache"))
            .toInt();
    }

    QString dir;
    QString database;
    std::shared_ptr<ToneFactory> factory;
    QList<TrackRef> tracks;
    FakePlaybackService playback;
    core::SourceRegistryImpl sources;
    JobRunner jobs;
    QSignalSpy submitted{&jobs, &JobRunner::submitted};
    std::unique_ptr<core::WaveformService> service;
};

/// 把第一次讀取停住，直到 open()；解構時一定放開，測試失敗也不會卡住。
struct ReadGate {
    explicit ReadGate(ToneFactory& factory, int atRead = 1) {
        factory.onRead = [this, atRead](const QString&, int read) {
            if (read == atRead) {
                reached.release();
                proceed.acquire();
                proceed.release();
            }
        };
    }
    ~ReadGate() { open(); }
    void open() { proceed.release(); }
    /// 等的時候要跑事件迴圈：服務在主執行緒收到「查完快取」之後才送出分析。
    bool wait() {
        return QTest::qWaitFor([this] { return reached.tryAcquire(); }, kWaitMs);
    }
    QSemaphore reached;
    QSemaphore proceed;
};

} // namespace auralis::test
