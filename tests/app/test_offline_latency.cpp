// 離線算圖（T-147）在長延遲的轉換器下（US-27 AC-27-4，T-149）：
// 延遲 0.1、0.7、2 秒、705.6 kHz 輸出，輸出的框數＝輸入 × 比率 ＋ latencyFrames
// （曲尾照 drain 寫完尾巴），比延遲還短的輸入也算得完。
#include "core/audio/engine_helpers.h"
#include "core/audio/fake_delay_converter.h"
#include "core/audio/fake_rate_converter.h"
#include "offline_render.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QDir>
#include <QFile>

using auralis::app::renderTrack;
using auralis::core::EngineTrack;
using auralis::core::ProcessorChainImpl;
using auralis::test::cd;
using auralis::test::FakeDelayConverter;
using auralis::test::latencyFrames;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::worstRepeatError;

TEST_CASE("AC-27-4：離線算圖的輸出框數是輸入 × 比率 ＋ latencyFrames，尾巴整段寫完") {
    const double seconds = GENERATE(0.1, 0.7, 2.0);
    const int inputFrames = GENERATE(44100, 44100 / 5);
    INFO("延遲 " << seconds << " 秒、輸入 " << inputFrames << " 框");
    const qint64 latency = latencyFrames(seconds, 705600);
    const QString dir = QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/t-149/offline");
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    const QString out = QDir::toNativeSeparators(dir + QStringLiteral("/out.wav"));
    const QByteArray pcm = makeNoise(cd(), inputFrames, 1498);
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<FakeDelayConverter>(latency, 16));
    EngineTrack track;
    track.source = std::make_unique<MemorySource>(cd(), pcm);

    const auto rendered = renderTrack(std::move(track), chain, 100, out);
    REQUIRE(rendered);
    REQUIRE(rendered.value().status.outputFormat.rate == 705600);
    const qint64 frames = qint64{inputFrames} * 16 + latency;
    CHECK(rendered.value().frames == frames);
    // WAV 的 data 在檔尾（標頭之後）：內容是延遲的 0 ＋ 16 倍重複
    QFile file(out);
    REQUIRE(file.open(QIODevice::ReadOnly));
    const QByteArray bytes = file.readAll();
    REQUIRE(bytes.size() >= frames * 8);
    CHECK(worstRepeatError(pcm, 2, 16, latency, bytes.right(frames * 8), frames) <= 1);
}
