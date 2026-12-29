// DSD 重新調變的接續、撤回、跳轉、開裝置與出錯（US-31，T-223）。
// 一首的處理鏈與狀態文字在 test_remodulate.cpp。
#include "fake_rate_converter.h"
#include "remodulate_fixture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstring>
#include <mutex>

using namespace auralis::test;
using auralis::AudioFormat;
using State = auralis::RateConversionStatus::State;

namespace {

const AudioFormat kDsd64 = dsdOutputFormat(2822400);
const AudioFormat kDsd128 = dsdOutputFormat(5644800);
const AudioFormat kDsd256 = dsdOutputFormat(11289600);
const AudioFormat kDsd512 = dsdOutputFormat(22579200);

/// 換格式時開頭送的 50 毫秒靜音有幾個位元組。
qsizetype leadBytes(const AudioFormat& format) {
    const qint64 fps = format.rate > 0 ? format.rate : format.dsdRate / 32;
    return static_cast<qsizetype>(fps * 50 / 1000 * format.bytesPerFrame());
}

/// data 的開頭是 50 毫秒靜音，接著就是 body。
bool leadThen(const auralis::core::CaptureBackend::Session& session, const QByteArray& body) {
    const qsizetype lead = leadBytes(session.format);
    const char silence = session.format.dsdRate != 0 ? '\x69' : '\0';
    return session.data.left(lead) == QByteArray(lead, silence) &&
           session.data.mid(lead, body.size()) == body;
}

std::mutex g_logMutex;
QStringList g_warnings;

void collectWarning(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    if (type == QtWarningMsg && context.category &&
        std::strcmp(context.category, "auralis.engine") == 0) {
        const std::lock_guard lock(g_logMutex);
        g_warnings.append(message);
    }
}

} // namespace

TEST_CASE("AC-31-1：同速率的 DSD 接續時保留濾波與調變的狀態，交界沒有靜音也不重開裝置") {
    RemodulateRig rig;
    const QByteArray a = randomDsdBytes(8821, 1); // 不是整數個解碼區塊
    const QByteArray b = randomDsdBytes(8820, 2);
    rig.next.add(kDsd64, b, 2);
    REQUIRE(rig.play(kDsd64, a).hasValue());
    REQUIRE(waitFinished(*rig.engine));
    REQUIRE(rig.sessions().size() == 1);
    const QByteArray expected = dsdPatternBytes((8821 + 8820) * 4);
    CHECK(rig.backend.capture().captured().left(expected.size()) == expected);
    // 兩首的位元流連起來轉換，和一次轉完整段相同
    CHECK(rig.received(FakeDsdToPcm::expected(a + b, 1)));
    CHECK(rig.converter->prepareCalls == 1);
    CHECK(rig.toPcm->opens == 1);
    CHECK(rig.engine->underruns() == 0);
}

TEST_CASE("AC-31-1：不同速率的 DSD、DSD 與 PCM 互接時重開裝置，兩段各自完整、濾波狀態重新開始") {
    enum class Join {
        Dsd64To128,       // 都重新調變成 DSD256
        Dsd64To512,       // 第二首直通
        Dsd512To64,       // 第一首直通
        DsdToPcm,         // 第二首是一般 PCM
        PcmToDsd,         // 第一首是一般 PCM
        DsdToModulatedPcm // 第二首是 PCM，也調變成 DSD256
    };
    const Join join = GENERATE(Join::Dsd64To128, Join::Dsd64To512, Join::Dsd512To64, Join::DsdToPcm,
                               Join::PcmToDsd, Join::DsdToModulatedPcm);
    CAPTURE(static_cast<int>(join));
    RemodulateRig rig;
    const QByteArray dsd = randomDsdBytes(8820, 3);
    const QByteArray other = randomDsdBytes(17640, 4);
    const QByteArray pcm = makeNoise(cd(), 4410, 5);
    struct Side {
        AudioFormat source;
        QByteArray data;
        AudioFormat device;
        QByteArray out;
        State state;
    };
    const Side remodulated{kDsd64, dsd, kDsd256, dsdPatternBytes(8820 * 4), State::DsdRemodulated};
    const Side direct{kDsd512, other, kDsd512, other, State::Dsd};
    const Side plain{cd(), pcm, cd(), pcm, State::NotHigher};
    Side first = remodulated;
    Side second = remodulated;
    switch (join) {
    case Join::Dsd64To128:
        second = {kDsd128, other, kDsd256, dsdPatternBytes(17640 * 2), State::DsdRemodulated};
        break;
    case Join::Dsd64To512:
        second = direct;
        break;
    case Join::Dsd512To64:
        first = direct;
        break;
    case Join::DsdToPcm:
        second = plain;
        break;
    case Join::PcmToDsd:
        first = plain;
        break;
    case Join::DsdToModulatedPcm:
        rig.converter->pcmToDsd = true;
        second = {cd(), pcm, kDsd256, dsdPatternBytes(4410 * 8), State::ToDsd};
        break;
    }
    // 44.1 kHz 的裝置能力只留一種，PCM 曲目的狀態固定是「裝置沒有更高的」
    rig.backend.caps.rates = {44100};
    rig.next.add(second.source, second.data, 2);
    const auto status = rig.play(first.source, first.data);
    REQUIRE(status.hasValue());
    CHECK(status.value().rate.state == first.state);
    REQUIRE(rig.waitFor([&] { return rig.engine->position().token == 2; }));
    CHECK(rig.engine->status().rate.state == second.state);
    CHECK(rig.engine->status().sourceFormat == second.source);
    REQUIRE(waitFinished(*rig.engine));

    const auto sessions = rig.sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(sessions[0].format == first.device);
    CHECK(sessions[0].data.left(first.out.size()) == first.out);
    CHECK(sessions[1].format == second.device);
    CHECK(leadThen(sessions[1], second.out));
    if (join == Join::Dsd64To128) {
        // 第二首從靜音的歷史開始，沒有帶著上一首
        const auto a = FakeDsdToPcm::expected(dsd, 1);
        CHECK(rig.received(a));
        CHECK(rig.received(FakeDsdToPcm::expected(other, 2), static_cast<qint64>(a.size())));
    }
}

TEST_CASE("AC-31-1：撤回還沒接上的下一首，改接同速率的 DSD 時照樣無縫") {
    auto options = fastCapture();
    options.speed = 1.0;
    RemodulateRig rig(options);
    const QByteArray a = randomDsdBytes(88200, 6); // 1 秒
    const QByteArray b = randomDsdBytes(8820, 7);
    rig.next.add(cd(), makeNoise(cd(), 4410, 8), 2);
    rig.next.add(kDsd64, b, 3);
    rig.backend.hold();
    REQUIRE(rig.play(kDsd64, a).hasValue());
    // 裝置還沒要資料，只解得到半秒：第一個下一首（PCM）已經拿走、還沒接上
    REQUIRE(rig.waitFor([&] { return rig.next.handed == 1; }));
    CHECK(rig.converter->drainCalls == 0);
    rig.engine->invalidateNextTrack();
    rig.backend.release();
    REQUIRE(rig.waitFor([&] { return rig.engine->position().token == 3; }));
    REQUIRE(waitFinished(*rig.engine));
    REQUIRE(rig.sessions().size() == 1);
    const QByteArray expected = dsdPatternBytes((88200 + 8820) * 4);
    CHECK(rig.backend.capture().captured().left(expected.size()) == expected);
    CHECK(rig.converter->resetCalls == 0);
}

TEST_CASE("AC-31-1：曲尾已經 drain、等著重開時撤回下一首，濾波狀態重設後接同速率的 DSD") {
    auto options = fastCapture();
    options.speed = 1.0;
    RemodulateRig rig(options);
    const QByteArray a = randomDsdBytes(8820, 19); // 0.1 秒：裝置還沒要資料就解得完
    const QByteArray b = randomDsdBytes(8820, 20);
    rig.next.add(cd(), makeNoise(cd(), 4410, 21), 2);
    rig.next.add(kDsd64, b, 3);
    rig.backend.hold();
    rig.converter->holdDrain = true;
    REQUIRE(rig.play(kDsd64, a).hasValue());
    // 下一首是 PCM，要重開裝置：轉換器正在 drain 時撤回，drain 完才輪到處理撤回
    REQUIRE(rig.waitFor([&] { return rig.converter->drainCalls == 1; }));
    rig.engine->invalidateNextTrack();
    rig.converter->holdDrain = false;
    REQUIRE(rig.waitFor([&] { return rig.converter->resetCalls == 1; }));
    rig.backend.release();
    REQUIRE(rig.waitFor([&] { return rig.engine->position().token == 3; }));
    REQUIRE(waitFinished(*rig.engine));
    REQUIRE(rig.sessions().size() == 1);
    CHECK(rig.toPcm->opens == 2);
    // 第二首從靜音的歷史開始，沒有帶著上一首
    const auto first = FakeDsdToPcm::expected(a, 1);
    CHECK(rig.received(first));
    CHECK(rig.received(FakeDsdToPcm::expected(b, 1), static_cast<qint64>(first.size())));
    const QByteArray expected = dsdPatternBytes(2 * 8820 * 4);
    CHECK(rig.backend.capture().captured().left(expected.size()) == expected);
}

TEST_CASE("AC-31-3：跳轉時轉換器與 DSD 轉 PCM 的歷史一起重設，新位置從靜音的歷史開始") {
    RemodulateRig rig;
    rig.chain.add(std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 1.0), 200);
    const QByteArray dsd = randomDsdBytes(88200 * 2, 9);
    REQUIRE(rig.play(kDsd64, dsd).hasValue());
    REQUIRE(rig.engine->seek(88200));
    CHECK(rig.engine->position().frames == 88200 * 4);
    REQUIRE(rig.waitFor([&] { return rig.converter->resetCalls == 1; }));
    REQUIRE(rig.waitFor([&] { return rig.engine->position().frames > 88200 * 4 + 1000; }));
    CHECK(rig.toPcm->opens == 2);
    const qint64 from = rig.converter->recordedAtReset;
    REQUIRE(rig.waitFor([&] { return rig.converter->recorded > from + 8000; }));
    REQUIRE(waitFinished(*rig.engine));
    CHECK(rig.received(FakeDsdToPcm::expected(dsd.mid(qsizetype{88200} * 8), 1), from));
    CHECK(rig.sessions().size() == 1);
}

TEST_CASE("AC-32-6：重新調變的狀態跟著正在聽到的曲目換，不是解碼到的那首") {
    auto options = fastCapture();
    options.speed = 1.0;
    RemodulateRig rig(options);
    rig.engine->setDecodeAheadMs(1000);
    rig.next.add(kDsd512, randomDsdBytes(705600 / 4, 10), 2);
    rig.backend.hold();
    REQUIRE(rig.play(kDsd64, randomDsdBytes(44100, 11)).hasValue()); // 0.5 秒
    // 裝置還沒要資料，第一首已經解完、下一首的轉換方式也決定了：狀態仍是第一首的
    REQUIRE(rig.waitFor([&] { return rig.converter->drainCalls == 1; }));
    int first = 0;
    int second = 0;
    int bad = 0;
    // 播完之後位置與狀態停在最後一首，所以取樣幾次和電腦快慢無關
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (second < 20 && std::chrono::steady_clock::now() < deadline) {
        if (first == 20) {
            rig.backend.release();
        }
        const quint64 token = rig.engine->position().token;
        const auto status = rig.engine->status();
        if (token == 0 || rig.engine->position().token != token) {
            continue;
        }
        const bool remodulated = status.rate.state == State::DsdRemodulated &&
                                 status.reasons.size() == 1 && status.sourceFormat == kDsd64;
        const bool direct =
            status.rate.state == State::Dsd && status.bitPerfect && status.sourceFormat == kDsd512;
        bad += (token == 1 ? remodulated : direct) ? 0 : 1;
        ++(token == 1 ? first : second);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    rig.engine->stop();
    CHECK(first >= 20);
    CHECK(second == 20);
    CHECK(bad == 0);
}

TEST_CASE("AC-31-1：重新調變準備失敗時，這次播放之後的 DSD 直接直通、無縫接上，下次播放再試") {
    RemodulateRig rig;
    rig.toPcm->failOpen = true;
    const QByteArray a = randomDsdBytes(8820, 22);
    const QByteArray b = randomDsdBytes(8820, 23);
    rig.next.add(kDsd64, b, 2);
    const auto status = rig.play(kDsd64, a);
    REQUIRE(status.hasValue());
    CHECK(status.value().rate.state == State::Dsd);
    REQUIRE(waitFinished(*rig.engine));
    CHECK(rig.backend.opened == std::vector<AudioFormat>{kDsd64});
    REQUIRE(rig.sessions().size() == 1);
    CHECK(rig.backend.capture().captured().left(a.size() + b.size()) == a + b);
    CHECK(rig.toPcm->opens == 1);

    rig.toPcm->failOpen = false;
    const auto again = rig.play(kDsd64, a);
    REQUIRE(again.hasValue());
    CHECK(again.value().rate.state == State::DsdRemodulated);
    rig.engine->stop();
}

TEST_CASE("AC-31-1：開了才知道能力的裝置，先以直通開，再以調變後的格式重開一次；下一首不再重開") {
    RemodulateRig rig;
    rig.backend.capsOnlyWhenOpen = true;
    const QByteArray a = randomDsdBytes(8820, 12);
    const QByteArray b = randomDsdBytes(8820, 13);
    rig.next.add(kDsd64, b, 2);
    const auto status = rig.play(kDsd64, a);
    REQUIRE(status.hasValue());
    CHECK(status.value().rate.state == State::DsdRemodulated);
    REQUIRE(waitFinished(*rig.engine));
    CHECK(rig.backend.asked == std::vector<bool>{false, true});
    CHECK(rig.backend.opened == std::vector<AudioFormat>{kDsd64, kDsd256});
    REQUIRE(rig.sessions().size() == 2);
    CHECK(rig.sessions()[0].data.isEmpty());
    const QByteArray expected = dsdPatternBytes(2 * 8820 * 4);
    CHECK(rig.sessions()[1].data.left(expected.size()) == expected);
}

TEST_CASE("AC-31-1：開了之後知道裝置沒有更高的 DSD 速率時不重開，照直通播") {
    RemodulateRig rig;
    rig.backend.capsOnlyWhenOpen = true;
    rig.backend.caps.dsdRates = {2822400};
    const QByteArray dsd = randomDsdBytes(8820, 14);
    const auto status = rig.play(kDsd64, dsd);
    REQUIRE(status.hasValue());
    CHECK(status.value().rate.state == State::Dsd);
    REQUIRE(waitFinished(*rig.engine));
    CHECK(rig.backend.opened == std::vector<AudioFormat>{kDsd64});
    CHECK(rig.backend.capture().captured().left(dsd.size()) == dsd);
}

TEST_CASE("AC-31-1：裝置開不了調變後的格式時這次播放改回直通並寫日誌，不跳過這首") {
    RemodulateRig rig;
    rig.backend.rejectDsdRate = 11289600;
    const QByteArray a = randomDsdBytes(8820, 15);
    const QByteArray b = randomDsdBytes(8820, 16);
    rig.next.add(kDsd64, b, 2);
    {
        const std::lock_guard lock(g_logMutex);
        g_warnings.clear();
    }
    const auto previous = qInstallMessageHandler(collectWarning);
    const auto status = rig.play(kDsd64, a);
    qInstallMessageHandler(previous);
    REQUIRE(status.hasValue());
    CHECK(status.value().rate.state == State::Dsd);
    CHECK(status.value().bitPerfect);
    CHECK_FALSE(status.value().volumeAvailable);
    CHECK_FALSE(rig.engine->dsdPathRejected());
    REQUIRE(waitFinished(*rig.engine));
    // 下一首不再試開不了的格式，照直通無縫接上
    CHECK(rig.backend.opened == std::vector<AudioFormat>{kDsd256, kDsd64});
    REQUIRE(rig.sessions().size() == 1);
    CHECK(rig.backend.capture().captured().left(a.size() + b.size()) == a + b);
    const std::lock_guard lock(g_logMutex);
    REQUIRE(g_warnings.size() == 1);
    CHECK(g_warnings.front().contains(QStringLiteral("直通")));
}

TEST_CASE("AC-20-7：重新調變時轉換器準備失敗或處理出錯，回報給上層，不再送出") {
    const bool prepare = GENERATE(true, false);
    CAPTURE(prepare);
    RemodulateRig rig;
    rig.converter->failPrepare = prepare;
    rig.converter->failAfter = prepare ? -1 : 20;
    REQUIRE(rig.play(kDsd64, randomDsdBytes(88200, 17)).hasValue());
    REQUIRE(rig.waitFor([&] { return rig.engine->rateConverterError().has_value(); }));
    CHECK(*rig.engine->rateConverterError() ==
          (prepare ? QStringLiteral("假的準備失敗") : QStringLiteral("假的調變錯誤")));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK_FALSE(rig.engine->isFinished());
    CHECK(rig.engine->underruns() == 0); // 等上層重開時補的靜音不算欠載
    rig.engine->stop();
}

TEST_CASE("AC-31-1：解碼超前很短、一個 DSD 區塊轉出很多資料時，開始播放不會卡住") {
    RemodulateRig rig;
    rig.converter = std::make_shared<FakeRemodulator>(22579200); // DSD64 → DSD512
    rig.chain.setRateConverter(rig.converter);
    rig.engine->setDecodeAheadMs(1);
    const QByteArray dsd = randomDsdBytes(44100, 18);
    REQUIRE(rig.play(kDsd64, dsd).hasValue());
    REQUIRE(waitFinished(*rig.engine));
    const QByteArray expected = dsdPatternBytes(qint64{44100} * 8);
    CHECK(rig.backend.capture().captured().left(expected.size()) == expected);
}
