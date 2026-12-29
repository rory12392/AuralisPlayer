// DSD 重新調變（US-31，T-223）：DSD → 浮點 PCM → 處理器 → 音量 → 轉換器（調變）→ DSD。
// 這裡是一首的處理鏈、直通的條件、狀態文字與音量；接續、跳轉、開裝置在 test_remodulate_switch.cpp。
#include "dop_test_sink.h"
#include "fake_rate_converter.h"
#include "remodulate_fixture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>

using namespace auralis::test;
using auralis::AudioFormat;
using State = auralis::RateConversionStatus::State;

namespace {

constexpr qsizetype kFrames = 8820; // DSD64 的 0.1 秒

QString chainText(const char* from, const char* pcm, const char* to) {
    return QStringLiteral("DSD%1 → PCM %2 kHz → DSD%3（重新調變）")
        .arg(QLatin1String(from), QLatin1String(pcm), QLatin1String(to));
}

} // namespace

TEST_CASE("AC-31-1：DSD64 轉成 352.8 kHz 浮點 PCM、調變成 DSD256，裝置收到的就是調變出來的位元流") {
    const bool native = GENERATE(true, false);
    CAPTURE(native);
    RemodulateRig rig;
    if (!native) {
        rig.engine->setDsdSink(std::make_shared<StatelessDopSink>());
    }
    const QByteArray dsd = randomDsdBytes(kFrames);
    const auto status = rig.play(dsdOutputFormat(2822400), dsd);
    REQUIRE(status.hasValue());
    CHECK(status.value().outputFormat ==
          (native ? dsdOutputFormat(11289600) : pcmFormat(705600, 24)));
    REQUIRE(waitFinished(*rig.engine));

    // 轉換器收到的：352.8 kHz 浮點，內容是 DSD 解出來的 PCM，一次不超過一個解碼區塊
    CHECK(rig.toPcm->lastRate == 352800);
    CHECK(rig.converter->lastInput == floatPcm(352800));
    CHECK(rig.converter->lastOutput == dsdOutputFormat(11289600));
    const auto pcm = FakeDsdToPcm::expected(dsd, 1);
    CHECK(rig.converter->recorded == static_cast<qint64>(pcm.size()));
    CHECK(rig.received(pcm));
    CHECK(rig.converter->maxInput <= auralis::core::kChunkFrames);

    // 裝置收到的：DSD64 的一框變成 DSD256 的四框，調變之後一個位元都沒有再改
    REQUIRE(rig.sessions().size() == 1);
    const QByteArray modulated = dsdPatternBytes(kFrames * 4);
    QByteArray expected = modulated;
    if (!native) {
        StatelessDopSink dop;
        REQUIRE(dop.open(auralis::DsdFormat{11289600, 2}).hasValue());
        expected.resize(modulated.size() * 2);
        dop.convert(reinterpret_cast<const std::byte*>(modulated.constData()), kFrames * 4,
                    reinterpret_cast<std::byte*>(expected.data()));
    }
    CHECK(rig.backend.capture().captured().left(expected.size()) == expected);
    CHECK(rig.engine->underruns() == 0);
}

TEST_CASE("AC-31-1：不符合條件時照直通播，位元流原封不動") {
    enum class Why { NotHigher, DeviceLimit, ToPcmFails };
    const Why why = GENERATE(Why::NotHigher, Why::DeviceLimit, Why::ToPcmFails);
    CAPTURE(static_cast<int>(why));
    RemodulateRig rig;
    quint32 source = 2822400;
    if (why == Why::NotHigher) {
        source = 11289600; // 調變出來也是 DSD256：不比來源高
    } else if (why == Why::DeviceLimit) {
        rig.backend.caps.dsdRates = {2822400, 5644800};
    } else {
        rig.toPcm->failOpen = true;
    }
    const QByteArray dsd = randomDsdBytes(kFrames);
    const auto status = rig.play(dsdOutputFormat(source), dsd);
    REQUIRE(status.hasValue());
    CHECK(status.value().outputFormat == dsdOutputFormat(source));
    CHECK(status.value().rate.state == State::Dsd);
    CHECK(status.value().rate.intermediateRate == 0);
    CHECK(status.value().bitPerfect);
    CHECK_FALSE(status.value().volumeAvailable);
    REQUIRE(waitFinished(*rig.engine));
    CHECK(rig.backend.capture().captured().left(dsd.size()) == dsd);
    CHECK(rig.converter->processCalls == 0);
    CHECK_FALSE(rig.engine->rateConverterError().has_value());
}

TEST_CASE("AC-31-1：48 kHz 族的 DSD 調變不出整數倍的速率，照直通播，不準備轉換器") {
    RemodulateRig rig;
    rig.converter = std::make_shared<FakeRemodulator>(11289600, 384000);
    rig.chain.setRateConverter(rig.converter);
    const AudioFormat source = dsdOutputFormat(3072000);
    const QByteArray dsd = randomDsdBytes(9600);
    const auto status = rig.play(source, dsd);
    REQUIRE(status.hasValue());
    CHECK(status.value().outputFormat == source);
    CHECK(status.value().rate.state == State::Dsd);
    CHECK(status.value().bitPerfect);
    REQUIRE(waitFinished(*rig.engine));
    CHECK(rig.converter->pcmForDsdCalls >= 1); // 轉換器答應了，是引擎不採用
    CHECK(rig.converter->prepareCalls == 0);
    CHECK(rig.backend.opened == std::vector<AudioFormat>{source});
    CHECK(rig.backend.capture().captured().left(dsd.size()) == dsd);
}

TEST_CASE("AC-31-4：轉換器不收 DSD、沒有 DsdToPcm、輸出方式是轉 PCM 時走原本的路，也不問裝置能力") {
    enum class Why { Off, NoDsdToPcm, ToPcm };
    const Why why = GENERATE(Why::Off, Why::NoDsdToPcm, Why::ToPcm);
    CAPTURE(static_cast<int>(why));
    RemodulateRig rig;
    if (why == Why::Off) {
        rig.converter->accepts = false;
    } else if (why == Why::NoDsdToPcm) {
        rig.engine->setDsdToPcm(nullptr);
    } else {
        rig.engine->setDsdSink(std::make_shared<ToPcmDsdSink>());
    }
    const QByteArray dsd = randomDsdBytes(kFrames);
    const auto status = rig.play(dsdOutputFormat(2822400), dsd);
    REQUIRE(status.hasValue());
    CHECK(status.value().rate.state == State::Dsd);
    REQUIRE(waitFinished(*rig.engine));
    CHECK(rig.backend.asked.empty());
    CHECK(rig.converter->pcmForDsdCalls == 0);
    CHECK(rig.converter->prepareCalls == 0);
    CHECK(rig.toPcm->opens == 0);
    if (why != Why::ToPcm) {
        CHECK(rig.backend.capture().captured().left(dsd.size()) == dsd);
    }
}

TEST_CASE("AC-31-1：會改動訊號的路徑（共享模式）不重新調變，照原本的規則不開") {
    RemodulateRig rig;
    rig.backend.change = QStringLiteral("共享模式");
    const auto status = rig.play(dsdOutputFormat(2822400), randomDsdBytes(100));
    CHECK_FALSE(status.hasValue());
    CHECK(rig.engine->dsdPathRejected());
    CHECK(rig.converter->prepareCalls == 0);
}

TEST_CASE("AC-31-2：狀態寫出三個速率，原因是一項、排在處理器之前，不另外寫 DSD 轉 PCM") {
    RemodulateRig rig;
    auto rg = std::make_shared<RecordingProcessorFactory>(QStringLiteral("ReplayGain 已套用"), 0.5);
    auto eq = std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 0.5);
    rig.chain.add(rg, 100);
    rig.chain.add(eq, 200);
    rig.engine->setVolume(80);
    const QByteArray dsd = randomDsdBytes(kFrames);
    const auto status = rig.play(dsdOutputFormat(2822400), dsd);
    REQUIRE(status.hasValue());
    CHECK(status.value().rate.state == State::DsdRemodulated);
    CHECK(status.value().rate.sourceRate == 2822400);
    CHECK(status.value().rate.intermediateRate == 352800);
    CHECK(status.value().rate.outputRate == 11289600);
    CHECK_FALSE(status.value().bitPerfect);
    CHECK(status.value().volumeAvailable);
    CHECK(status.value().volumeAt == 2);
    CHECK(status.value().reasons == QStringList{chainText("64", "352.8", "256"),
                                                QStringLiteral("等化器"),
                                                QStringLiteral("音量 80%")});
    REQUIRE(waitFinished(*rig.engine));
    // 處理器同「DSD 轉 PCM」：不套用 ReplayGain，等化器拿到中間的 PCM
    CHECK(rg->created == 0);
    CHECK(eq->preparedRate == 352800);
    CHECK(eq->processedFrames == kFrames * 4);
}

TEST_CASE("AC-31-3：音量 50% 時轉換器收到的 PCM 乘上音量的增益，調變出來的 DSD 不再改動") {
    const int percent = GENERATE(50, 0);
    CAPTURE(percent);
    RemodulateRig rig;
    rig.engine->setVolume(percent);
    const QByteArray dsd = randomDsdBytes(kFrames);
    REQUIRE(rig.play(dsdOutputFormat(2822400), dsd).hasValue());
    REQUIRE(waitFinished(*rig.engine));
    std::vector<double> pcm = FakeDsdToPcm::expected(dsd, 1);
    double worst = 0.0;
    REQUIRE(rig.converter->recorded == static_cast<qint64>(pcm.size()));
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        worst = std::max(
            worst, std::abs(rig.converter->input[i] - pcm[i] * auralis::core::volumeGain(percent)));
    }
    CHECK(worst < 1e-12);
    const QByteArray expected = dsdPatternBytes(kFrames * 4);
    CHECK(rig.backend.capture().captured().left(expected.size()) == expected);
}

TEST_CASE("AC-31-3：處理器設定改變時要從目前位置重開（濾波狀態移不回去）") {
    RemodulateRig rig;
    REQUIRE(rig.play(dsdOutputFormat(2822400), randomDsdBytes(88200)).hasValue());
    CHECK(rig.engine->redoNeedsRestart());
    rig.engine->stop();
    rig.converter->accepts = false;
    REQUIRE(rig.play(dsdOutputFormat(2822400), randomDsdBytes(88200)).hasValue());
    CHECK_FALSE(rig.engine->redoNeedsRestart()); // 直通不經處理器
    rig.engine->stop();
}
