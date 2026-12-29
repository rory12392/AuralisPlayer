// 日誌的寫檔執行緒（US-32，T-259）：順序、佇列滿、等寫完、停止與停止的時限。
#include "gated_sink.h"

#include <catch2/catch_test_macros.hpp>

#include <QRegularExpression>

using namespace std::chrono_literals;
using auralis::core::LogWriter;
using auralis::test::GatedSink;
using auralis::test::waitUntil;

TEST_CASE("US-32（T-259）：多條執行緒同時記，每條自己的各行順序不變，一行都不少") {
    constexpr int kThreads = 4;
    constexpr int kLines = 2000;
    const auto out = GatedSink::create(false);
    LogWriter writer(out->sink());
    writer.start();
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&writer, t] {
            for (int i = 0; i < kLines; ++i) {
                writer.push(QByteArray::number(t) + ' ' + QByteArray::number(i) + '\n', false);
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    REQUIRE(writer.stop(10s));

    const QStringList lines = out->lines();
    CHECK(lines.size() == kThreads * kLines);
    std::vector<int> next(kThreads, 0);
    int outOfOrder = 0;
    for (const QString& line : lines) {
        const QStringList parts = line.split(QLatin1Char(' '));
        int& expected = next.at(static_cast<size_t>(parts.at(0).toInt()));
        outOfOrder += parts.at(1).toInt() == expected ? 0 : 1;
        ++expected;
    }
    CHECK(outOfOrder == 0);
}

TEST_CASE("US-32（T-259）：佇列滿了丟掉新的一般訊息，在丟掉的位置補一行寫略過幾行；警告不丟") {
    const auto out = GatedSink::create(true);
    LogWriter writer(out->sink(), 10); // 只放得下兩行
    writer.start();
    writer.push("first\n", false);
    REQUIRE(waitUntil([&] { return out->gate.entered.load(); })); // first 已經離開佇列
    for (const char* line : {"in0\n", "in1\n", "in2\n", "in3\n", "in4\n"}) {
        writer.push(line, false); // 前兩行放得下（8 位元組），後三行丟掉
    }
    writer.push("warn0\n", true);
    writer.push("in5\n", false);
    writer.push("warn1\n", true);
    writer.push("warn2\n", true);
    writer.push("in6\n", false);
    writer.push("in7\n", false);
    out->gate.release();
    REQUIRE(writer.stop(10s));

    CHECK_FALSE(out->gate.expired.load());
    QStringList lines = out->lines();
    // 略過的那行照一般格式：時間 [等級] 執行緒 分類: 內容
    static const QRegularExpression note(QStringLiteral(
        "^\\d{4}-\\d\\d-\\d\\dT\\d\\d:\\d\\d:\\d\\d\\.\\d{3} \\[WARN\\] \\d+ auralis\\.log: "));
    for (QString& line : lines) {
        line.remove(note);
    }
    CHECK(lines == QStringList{QStringLiteral("first"), QStringLiteral("in0"),
                               QStringLiteral("in1"), QStringLiteral("日誌來不及寫，略過 3 行"),
                               QStringLiteral("warn0"), QStringLiteral("日誌來不及寫，略過 1 行"),
                               QStringLiteral("warn1"), QStringLiteral("warn2"),
                               QStringLiteral("日誌來不及寫，略過 2 行")});
}

TEST_CASE("US-32（T-259）：等寫完：寫檔停住時到時限回 false，放行後回 true") {
    const auto out = GatedSink::create(true);
    LogWriter writer(out->sink());
    writer.start();
    CHECK(writer.waitWritten(0ms)); // 沒有排入的
    writer.push("a\n", false);
    REQUIRE(waitUntil([&] { return out->gate.entered.load(); }));
    writer.push("b\n", false);
    CHECK_FALSE(writer.waitWritten(50ms));
    CHECK(out->lines().isEmpty());
    out->gate.release();
    CHECK(writer.waitWritten(10s));
    CHECK(out->lines() == QStringList{QStringLiteral("a"), QStringLiteral("b")});
    CHECK_FALSE(out->gate.expired.load());
}

TEST_CASE("US-32（T-259）：停止時寫完佇列裡的，之後的不收；沒啟動前排入的也會寫") {
    const auto out = GatedSink::create(true);
    LogWriter writer(out->sink());
    for (int i = 0; i < 500; ++i) {
        REQUIRE(writer.push(QByteArray::number(i) + '\n', false));
    }
    writer.start();
    std::thread release([&] {
        waitUntil([&] { return out->gate.entered.load(); });
        out->gate.release();
    });
    CHECK(writer.stop(10s));
    release.join();
    CHECK(out->lines().size() == 500);
    CHECK_FALSE(writer.push("late\n", true));
    CHECK(out->lines().size() == 500);
}

TEST_CASE("US-32（T-259）：寫檔停住時，停止等到時限就放棄；寫檔返回後執行緒自己結束") {
    auto out = GatedSink::create(true);
    const std::weak_ptr<GatedSink> alive = out;
    {
        LogWriter writer(out->sink());
        writer.start();
        writer.push("a\n", false);
        REQUIRE(waitUntil([&] { return out->gate.entered.load(); }));
        writer.push("b\n", true);
        CHECK_FALSE(writer.stop(50ms));
        CHECK_FALSE(out->gate.expired.load()); // 沒有等到寫檔返回
    }
    out->gate.release();
    REQUIRE(waitUntil([&] { return out.use_count() == 1; })); // sink 已釋放
    CHECK(out->lines() == QStringList{QStringLiteral("a")});  // 放棄之後不再寫
    out.reset();
    CHECK(alive.expired());
}
