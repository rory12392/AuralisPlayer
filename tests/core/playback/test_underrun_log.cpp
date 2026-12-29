// 欠載日誌（US-32 AC-32-6）：一行的內容、第一次立刻寫、5 秒內合併、引擎停下時補寫；
// 以及快照裡低干擾各項的來源函式什麼時候被呼叫。
#include "snapshot_fixture.h"

#include "playback/underrun_log.h"

#include <QRegularExpression>

#include <mutex>

using namespace std::chrono_literals;
using auralis::LowInterferenceStatus;
using auralis::core::UnderrunLog;

namespace {

UnderrunLog::Context context(qint64 positionMs = 83000) {
    return {.track = {QStringLiteral("D:/音樂/100%1 純度.flac"), 0},
            .positionMs = positionMs,
            .output = QStringLiteral("WASAPI 獨占"),
            .bufferMs = 682.7,
            .deviceBufferMs = 10};
}

std::mutex g_mutex;
QStringList g_lines;

void collect(QtMsgType type, const QMessageLogContext& where, const QString& message) {
    if (message.startsWith(QStringLiteral("欠載："))) {
        const std::lock_guard lock(g_mutex);
        g_lines.append(
            QStringLiteral("%1 %2 %3")
                .arg(type == QtWarningMsg ? QStringLiteral("warning") : QStringLiteral("其他等級"),
                     QString::fromLatin1(where.category), message));
    }
}

/// 測試期間收下欠載日誌（「等級 分類 內容」）。
struct UnderrunLines {
    UnderrunLines() {
        g_lines.clear();
        previous = qInstallMessageHandler(collect);
    }
    ~UnderrunLines() { qInstallMessageHandler(previous); }
    UnderrunLines(const UnderrunLines&) = delete;
    UnderrunLines& operator=(const UnderrunLines&) = delete;

    static QStringList all() {
        const std::lock_guard lock(g_mutex);
        return g_lines;
    }
    QtMessageHandler previous;
};

} // namespace

TEST_CASE("AC-32-6：欠載日誌一行寫次數、曲目、位置、輸出與緩衝，沒有值的寫「—」") {
    const UnderrunLog::Clock::time_point start{};
    UnderrunLog log;
    CHECK_FALSE(log.isNew(0));
    CHECK_FALSE(log.take(start));
    REQUIRE(log.isNew(3));
    log.add(3, context());
    CHECK(
        log.take(start).value_or(QString()) ==
        QStringLiteral("欠載：+3（這次播放共 3 次）　曲目：D:/音樂/100%1 純度.flac#0　位置：1:23　"
                       "輸出：WASAPI 獨占　緩衝：683 ms／裝置 10 ms"));

    log.add(5, {.track = {QStringLiteral("整軌.cue"), 7}, .positionMs = 3723000});
    CHECK(log.flush(start).value_or(QString()) ==
          QStringLiteral("欠載：+2（這次播放共 5 次）　曲目：整軌.cue#7　位置：1:02:03　輸出：—　"
                         "緩衝：—／裝置 —"));

    auto shortBuffer = context(-1);
    shortBuffer.deviceBufferMs = 2.67;
    log.add(6, shortBuffer);
    const QString line = log.flush(start).value_or(QString());
    CHECK(line.contains(QStringLiteral("位置：—")));
    CHECK(line.endsWith(QStringLiteral("緩衝：683 ms／裝置 2.7 ms")));
}

TEST_CASE("AC-32-6：第一次欠載立刻寫，之後 5 秒內的合併成一筆") {
    const UnderrunLog::Clock::time_point start{};
    UnderrunLog log;
    log.add(1, context());
    REQUIRE(log.take(start));
    CHECK_FALSE(log.take(start)); // 寫過的不重複

    log.add(2, context(84000));
    CHECK_FALSE(log.take(start + 1s));
    log.add(4, context(85000));
    CHECK_FALSE(log.take(start + 4999ms));
    const QString merged = log.take(start + 5s).value_or(QString());
    CHECK(merged.startsWith(QStringLiteral("欠載：+3（這次播放共 4 次）")));
    CHECK(merged.contains(QStringLiteral("位置：1:25"))); // 最近一次的狀況

    // 合併期從上次寫的時候算；過了很久才又發生的立刻寫
    CHECK_FALSE(log.take(start + 20s));
    log.add(5, context());
    CHECK(log.take(start + 20s));
    // 引擎停下時不等 5 秒，沒有新的就不寫
    log.add(6, context());
    CHECK_FALSE(log.take(start + 21s));
    CHECK(log.flush(start + 21s).value_or(QString()).startsWith(QStringLiteral("欠載：+1")));
    CHECK_FALSE(log.flush(start + 22s));
}

TEST_CASE("AC-32-6：播放中欠載寫進播放服務的日誌，暫停時補寫，次數和快照相同") {
    const UnderrunLines lines;
    SnapshotFixture f;
    const auto track = f.add(QStringLiteral("t"), 9.0);
    f.service.playFrom({track}, 0);
    REQUIRE(f.measured());
    CHECK(UnderrunLines::all().isEmpty());
    REQUIRE(f.holdUntil([&] { return f.service.snapshot().underruns >= 1; }));
    REQUIRE(UnderrunLines::all().size() == 1); // 第一次立刻寫
    f.holdUntil([&] { return f.service.snapshot().underruns >= 4; });
    f.service.pause();

    const qint64 total = f.service.snapshot().underruns;
    REQUIRE(total >= 4);
    const QStringList all = UnderrunLines::all();
    REQUIRE(all.size() >= 2);
    static const QRegularExpression pattern(QStringLiteral(
        "^warning auralis\\.playback 欠載：\\+(\\d+)（這次播放共 (\\d+) 次）　曲目：(.+)#0　"
        "位置：\\d+:\\d\\d　輸出：(.+)　緩衝：\\d+ ms／裝置 .+$"));
    qint64 sum = 0;
    for (const QString& line : all) {
        INFO(line.toStdString());
        const auto match = pattern.match(line);
        REQUIRE(match.hasMatch());
        sum += match.captured(1).toLongLong();
        CHECK(match.captured(2).toLongLong() == sum);
        CHECK(match.captured(3) == track.path);
        CHECK(match.captured(4) == f.service.outputStatus().backend);
    }
    CHECK(sum == total);
}

TEST_CASE("AC-32-6：快照的低干擾各項由來源函式填，暫停中也問，停止時不問") {
    SnapshotFixture f;
    int calls = 0;
    f.service.setLowInterferenceSource([&calls](LowInterferenceStatus& status) {
        ++calls;
        status.deferBackground = LowInterferenceStatus::Item::On;
        status.deferredJobs = 2;
    });
    CHECK(f.service.snapshot() == PlaybackSnapshot{});
    CHECK(calls == 0);

    f.service.playFrom({f.add(QStringLiteral("t"), 9.0)}, 0);
    REQUIRE(f.measured());
    calls = 0;
    CHECK(f.service.snapshot().lowInterference.deferredJobs == 2);
    CHECK(calls == 1);
    f.service.pause();
    CHECK(f.service.snapshot().lowInterference.deferBackground == LowInterferenceStatus::Item::On);
    CHECK(calls == 2);
    f.service.stop();
    CHECK(f.service.snapshot() == PlaybackSnapshot{});
    CHECK(calls == 2);
}
