// 流暢度量測的計算（AC-37-8，T-241）：掉幀比例、百分位、中位數，用寫死的時間序列驗。
#include "smoothness_stats.h"

#include <QJsonArray>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using auralis::app::frameStats;
using auralis::app::FrameStats;
using auralis::app::median;
using auralis::app::percentile;
using auralis::app::responseJson;
using auralis::app::scrollJson;
using auralis::app::smoothnessErrors;
using Catch::Approx;

namespace {

constexpr qint64 kMs = 1'000'000;

} // namespace

TEST_CASE("AC-37-8：每一幀都準時時沒有掉幀") {
    // 100 Hz，一格 10 毫秒；14 毫秒還在 1.5 倍以內
    const FrameStats stats = frameStats({10 * kMs, 10 * kMs, 14 * kMs, 6 * kMs}, 100.0);
    CHECK(stats.frames == 4);
    CHECK(stats.missed == 0);
    CHECK(stats.droppedPercent == 0.0);
    CHECK(stats.meanMs == Approx(10.0));
    CHECK(stats.maxMs == Approx(14.0));
    CHECK(stats.seconds == Approx(0.04));
}

TEST_CASE("AC-37-8：間隔超過更新週期 1.5 倍算掉幀，漏掉幾格算幾格") {
    // 剛好 1.5 倍不算；16 毫秒漏 1 格、20 毫秒漏 1 格、50 毫秒漏 4 格
    const FrameStats stats =
        frameStats({10 * kMs, 15 * kMs, 16 * kMs, 20 * kMs, 50 * kMs, 10 * kMs}, 100.0);
    CHECK(stats.frames == 6);
    CHECK(stats.missed == 6);
    CHECK(stats.droppedPercent == Approx(50.0));
    CHECK(stats.maxMs == Approx(50.0));
}

TEST_CASE("AC-37-8：掉幀的門檻跟著螢幕更新率") {
    const std::vector<qint64> intervals(10, 16'666'667);
    CHECK(frameStats(intervals, 60.0).missed == 0);
    // 120 Hz 的螢幕上每一幀都漏一格
    CHECK(frameStats(intervals, 120.0).missed == 10);
    CHECK(frameStats(intervals, 120.0).droppedPercent == Approx(50.0));
}

TEST_CASE("AC-37-8：沒有資料或更新率不對時不除以零") {
    CHECK(frameStats({}, 60.0).frames == 0);
    CHECK(frameStats({}, 60.0).droppedPercent == 0.0);
    CHECK(frameStats({10 * kMs}, 0.0).frames == 0);
    CHECK(percentile({}, 99) == 0.0);
    CHECK(median({}) == 0.0);
}

TEST_CASE("AC-37-8：百分位用最近排名法，中位數不受順序影響") {
    std::vector<double> values;
    for (int i = 100; i >= 1; --i) {
        values.push_back(i);
    }
    CHECK(percentile(values, 99) == 99.0);
    CHECK(percentile(values, 100) == 100.0);
    CHECK(percentile(values, 0) == 1.0);
    CHECK(percentile({7.0}, 99) == 7.0);
    CHECK(median({9.0, 1.0, 5.0}) == 5.0);
    CHECK(median({4.0, 1.0, 3.0, 2.0}) == Approx(2.5));

    std::vector<qint64> intervals(99, 10 * kMs);
    intervals.push_back(80 * kMs);
    CHECK(frameStats(intervals, 100.0).p99Ms == Approx(10.0));
    CHECK(frameStats(intervals, 100.0).maxMs == Approx(80.0));
}

TEST_CASE("AC-37-8：回應時間不算暖機那次，照中位數判定、最大值照實列出") {
    const QJsonObject json = responseJson(400.0, {20.0, 30.0, 250.0, 10.0, 40.0}, 100.0);
    CHECK(json.value("warmupMs").toDouble() == Approx(400.0));
    CHECK(json.value("medianMs").toDouble() == Approx(30.0));
    CHECK(json.value("maxMs").toDouble() == Approx(250.0));
    CHECK(json.value("samplesMs").toArray().size() == 5);
    CHECK(json.value("passed").toBool());
    CHECK_FALSE(responseJson(1.0, {101.0}, 100.0).value("passed").toBool(true));
    // 沒有門檻的項目不判定；一次都沒量到不算通過
    CHECK_FALSE(responseJson(1.0, {101.0}, 0.0).contains("passed"));
    CHECK_FALSE(responseJson(1.0, {}, 100.0).value("passed").toBool(true));
}

TEST_CASE("AC-37-8：沒達標、量不到與欠載都列進錯誤，達標的不列") {
    const auto item = [](const char* name, QJsonObject json) {
        json.insert("name", name);
        return json;
    };
    const QJsonObject good{{"part", "keys"},
                           {"items", QJsonArray{item("快", responseJson(1.0, {20.0}, 100.0)),
                                                item("不判定", responseJson(1.0, {500.0}, 0.0))}},
                           {"playback", QJsonObject{{"underruns", 0}}}};
    CHECK(smoothnessErrors(good).isEmpty());

    FrameStats dropped;
    dropped.droppedPercent = 2.5;
    const QJsonObject bad{
        {"part", "keys"},
        {"error", "視窗沒有拿到焦點"},
        {"items", QJsonArray{item("慢", responseJson(1.0, {120.0}, 100.0)),
                             item("卡", scrollJson({dropped, dropped})),
                             QJsonObject{{"name", "沒回應"}, {"error", "1 次等不到"}}}},
        {"playback", QJsonObject{{"underruns", 3}}}};
    const QStringList errors = smoothnessErrors(bad);
    REQUIRE(errors.size() == 5);
    CHECK(errors[0].contains("視窗沒有拿到焦點"));
    CHECK(errors[1].contains("慢：中位數 120.0 ms，超過 100 ms"));
    CHECK(errors[2].contains("卡：掉幀 2.50%，沒有低於 1%"));
    CHECK(errors[3].contains("沒回應：1 次等不到"));
    CHECK(errors[4].contains("播放欠載 3 次"));
}

TEST_CASE("AC-37-8：捲動不算暖機那次，掉幀比例的中位數低於 1% 才通過") {
    const auto run = [](double dropped) {
        FrameStats stats;
        stats.frames = 100;
        stats.droppedPercent = dropped;
        return stats;
    };
    const QJsonObject good = scrollJson({run(30), run(0.2), run(5), run(0.4)});
    CHECK(good.value("medianDroppedPercent").toDouble() == Approx(0.4));
    CHECK(good.value("maxDroppedPercent").toDouble() == Approx(5.0));
    CHECK(good.value("runs").toArray().size() == 3);
    CHECK(good.value("warmup").toObject().value("droppedPercent").toDouble() == Approx(30.0));
    CHECK(good.value("passed").toBool());
    // 目標是「低於 1%」，剛好 1% 不算
    CHECK_FALSE(scrollJson({run(0), run(1.0)}).value("passed").toBool(true));
    CHECK_FALSE(scrollJson({run(0)}).value("passed").toBool(true));
}
