// 輸出監看的讀寫同步（M-10 審查修正）：跳轉換世代的順序、寫入端的覆寫公告。
// 直接用 OutputMonitorImpl（不開引擎），送出的框數由測試設定。
#include "engine_helpers.h"
#include "monitor_probe.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using auralis::OutputMonitorBlock;
using auralis::core::OutputMonitorImpl;
using auralis::test::cd;
using auralis::test::OutputMonitorProbe;

using State = OutputMonitorBlock::State;

namespace {

constexpr qint64 kRingFrames = 32768;

/// 從 from 寫到 to（不含），每段最多 4096 框（值不重要，這裡只看位置）。
void writeUntil(OutputMonitorImpl& monitor, qint64 from, qint64 to) {
    std::vector<std::byte> chunk(static_cast<std::size_t>(4096 * cd().bytesPerFrame()));
    for (qint64 at = from; at < to;) {
        const qint64 n = std::min<qint64>(4096, to - at);
        monitor.write(chunk.data(), n, at);
        at += n;
    }
}

} // namespace

TEST_CASE("AC-23-2：跳轉的 restart() 換世代之前插入讀取，不會把跳轉前的資料標成新世代") {
    std::atomic<qint64> rendered{0};
    OutputMonitorImpl monitor(rendered);
    monitor.configure(OutputMonitorImpl::Kind::Pcm, cd(), kRingFrames);
    monitor.addReader();
    writeUntil(monitor, 0, 8192);
    rendered.store(8192);
    std::vector<float> samples;
    const OutputMonitorBlock before = monitor.read(1024, samples);
    REQUIRE(before.state == State::Ok);

    // 跳轉：引擎丟掉環形緩衝後（送出的框不再變）呼叫 restart(rendered)；讀取端夾在兩步中間
    OutputMonitorProbe::restartRange(monitor, 8192);
    const OutputMonitorBlock middle = monitor.read(1024, samples);
    INFO("中間讀到的狀態 " << static_cast<int>(middle.state) << "、世代 " << middle.generation);
    CHECK_FALSE((middle.state == State::Ok && middle.generation != before.generation));

    OutputMonitorProbe::restartGeneration(monitor);
    const OutputMonitorBlock after = monitor.read(1024, samples);
    CHECK(after.generation != before.generation);
    CHECK(after.state == State::Unavailable);
    CHECK(samples.empty());
}

TEST_CASE("AC-23-3：送出的框數比環形緩衝的讀取位置落後一個回呼時，寫入端蓋過讀的那一段仍被擋下") {
    std::atomic<qint64> rendered{0};
    OutputMonitorImpl monitor(rendered);
    monitor.configure(OutputMonitorImpl::Kind::Pcm, cd(), kRingFrames);
    monitor.addReader();
    // 容量 = 環形緩衝＋2 × 0.5 秒。讀取端從 start 起抄、中途停住；寫入端寫到 start＋容量就開始蓋
    const qint64 capacity = kRingFrames + 2 * 22050;
    const qint64 start = 30000 - 4096;
    const qint64 limit = start + capacity;
    // 音訊執行緒已經從環形緩衝讀走（寫入端看得到空間），但還沒把框數加進送出的框（約 480 框）
    rendered.store(limit - kRingFrames - 380);

    writeUntil(monitor, 0, limit);
    CHECK_FALSE(OutputMonitorProbe::overwritten(monitor, start)); // 剛好寫滿、還沒蓋到

    writeUntil(monitor, limit, limit + 100);
    // 送出的框＋環形緩衝 ≤ start＋容量（只看送出的框會放過），但寫入端已經公告寫到 limit＋100
    CHECK(rendered.load() + kRingFrames <= limit);
    CHECK(OutputMonitorProbe::overwritten(monitor, start));

    // 經 read() 本身：讀 [start, start＋1024) 這一段時，它的槽已經被 limit 之後的寫入蓋過
    std::vector<float> samples;
    rendered.store(start + 1024);
    const OutputMonitorBlock block = monitor.read(1024, samples);
    CHECK(block.state == State::Unavailable);
    CHECK(samples.empty());
}

TEST_CASE("AC-23-3：跳轉的 restart() 改有效範圍時不把覆寫公告調小，讀取端最後才看公告也擋得下") {
    std::atomic<qint64> rendered{0};
    OutputMonitorImpl monitor(rendered);
    monitor.configure(OutputMonitorImpl::Kind::Pcm, cd(), kRingFrames);
    monitor.addReader();
    const qint64 capacity = kRingFrames + 2 * 22050;
    const qint64 start = 30000 - 4096;
    // 讀取端從 start 起抄、停住時寫入端蓋過了；讀取端已檢查完世代與有效起點（都還是舊的），
    // 這時跳轉的第一步改了範圍，讀取端接著才看公告
    writeUntil(monitor, 0, start + capacity + 100);
    const qint64 at = start + capacity - 1000; // 跳轉時送出的框（還在會誤判的區間裡）
    rendered.store(at);
    OutputMonitorProbe::restartRange(monitor, at);
    CHECK(OutputMonitorProbe::overwritten(monitor, start));
}
