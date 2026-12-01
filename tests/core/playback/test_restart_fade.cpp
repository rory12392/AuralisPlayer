// 從目前位置重開之前先淡出（AC-20-3、AC-21-6，M-08 審查修正）：關閉升頻、轉換器出錯、
// 經轉換器時的處理器重做都要關掉裝置再重開，關之前把正在送的聲音淡出、送一段靜音，
// 切斷點不會在有聲音的地方（Capture 的不連續檢查涵蓋重開的交界）。
#include "output_fixture.h"

#include "../audio/fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QtEndian>

#include <cmath>
#include <numbers>

using auralis::test::capsTo192;
using auralis::test::FakeRateConverter;
using auralis::test::RecordingProcessorFactory;

namespace {

enum class Restart { ConverterOff, ConverterError, ProcessorRedo };

/// 1 kHz、振幅 0.5 的正弦（16 位元雙聲道）：相鄰樣本差最多約 0.071 滿刻度。
QByteArray makeSine(int frames) {
    QByteArray data(static_cast<qsizetype>(frames) * 4, Qt::Uninitialized);
    for (int i = 0; i < frames; ++i) {
        const double value = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * i / 44100.0);
        const auto sample = static_cast<qint16>(std::lround(value * 32767.0));
        qToLittleEndian<qint16>(sample, data.data() + static_cast<qsizetype>(i) * 4);
        qToLittleEndian<qint16>(sample, data.data() + static_cast<qsizetype>(i) * 4 + 2);
    }
    return data;
}

} // namespace

TEST_CASE("AC-20-3：從目前位置重開前先淡出再送靜音，切斷點不在有聲音的地方") {
    const Restart restart =
        GENERATE(Restart::ConverterOff, Restart::ConverterError, Restart::ProcessorRedo);
    Fixture f;
    f.device("a").caps = capsTo192();
    f.device("a").continuityThreshold = 0.1;
    const QString path = QStringLiteral("sine.mem");
    f.sourceFactory->tracks[path] = {cd(), makeSine(44100 * 4)};
    auto converter = std::make_shared<FakeRateConverter>(16, 176400);
    f.processors.setRateConverter(converter);
    f.processors.add(std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 1.0),
                     200);
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    f.service.playFrom({TrackRef{path, 0}}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 500; }));
    const auto sessions = [&] {
        return f.factory->last->capture().sessions();
    };
    REQUIRE(sessions().size() == 1);
    switch (restart) {
    case Restart::ConverterOff:
        f.processors.setRateConverter(nullptr);
        break;
    case Restart::ConverterError:
        converter->failAfter = converter->processCalls.load() + 1;
        break;
    case Restart::ProcessorRedo:
        f.processors.requestRedo();
        break;
    }
    REQUIRE(f.drive([&] { return sessions().size() == 2; }));
    f.service.stop();
    const auto all = sessions();
    REQUIRE(all.size() == 2);
    // 關裝置前最後送的是數位靜音（淡出之後），不是正弦的中間
    const QByteArray& first = all[0].data;
    const qsizetype tailBytes = 176400 / 200 * 8; // 5 毫秒
    REQUIRE(first.size() > tailBytes);
    bool silentTail = true;
    for (qsizetype i = first.size() - tailBytes; i < first.size(); ++i) {
        silentTail = silentTail && first[i] == 0;
    }
    CHECK(silentTail);
    // 整段（含淡出與關裝置的交界）沒有超過門檻的跳變
    CHECK(f.factory->last->capture().continuity().pcmJumps() == 0);
}
