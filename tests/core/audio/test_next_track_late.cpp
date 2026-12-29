// 下一首晚到（T-229，P-186）：解到結尾、緩衝也播空了才有答案。要換格式、經轉換器、最後沒有下一首時
// 都照常接續或結束；等待中改處理器設定照常重做。何時有答案由測試的 Gate 決定。
#include "fake_rate_converter.h"
#include "stall_source.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>

using auralis::AudioFormat;
using auralis::IProcessor;
using auralis::test::capsTo192;
using auralis::test::cd;
using auralis::test::FakeRateConverter;
using auralis::test::Gate;
using auralis::test::noiseTrack;
using auralis::test::pcmFormat;
using auralis::test::StallRig;
using auralis::test::StallTrack;
using auralis::test::startsWithThenSilence;
using auralis::test::waitFinished;
using auralis::test::waitUntil;
using auralis::test::worstRepeatError;

namespace {

/// 第一首要比緩衝（約 0.74 秒）長：比較短的時候 play() 會等到下一首，不會播空。
constexpr double kFirstSeconds = 1.5;
constexpr qint64 kLatency = 31;
/// 轉換後的一個樣本框（24-in-32、雙聲道）。
constexpr int kConvertedBytes = 8;

/// 等到目前這首送完 frames 個輸出框、緩衝播空，還在等下一首的答案。
void waitStarved(const StallRig& rig, const Gate& gate, qint64 frames) {
    REQUIRE(waitUntil([&] { return gate.entered.load(); }));
    REQUIRE(waitUntil([&] { return rig.engine->renderedFrames() == frames; }));
    REQUIRE(waitUntil([&] { return rig.engine->underruns() > 0; }));
    CHECK_FALSE(rig.engine->isFinished());
    CHECK_FALSE(rig.engine->position().ended);
    CHECK(rig.engine->position().token == 1);
}

/// 拿掉第 frames 框之後因為播空而補的靜音，前後接起來。
QByteArray withoutGap(const QByteArray& captured, qint64 frames) {
    const qsizetype cut = frames * kConvertedBytes;
    qsizetype at = cut;
    while (at < captured.size() && captured[at] == 0) {
        ++at;
    }
    return captured.left(cut) + captured.mid(at - at % kConvertedBytes);
}

/// 作用時全部變成 0（只剩抖動）；測試執行緒隨時可以改。
class MuteFactory final : public auralis::IProcessorFactory {
public:
    QString name() const override { return QStringLiteral("mute"); }
    std::unique_ptr<IProcessor> create() override { return std::make_unique<Mute>(active); }
    std::atomic<bool> active{false};

private:
    class Mute final : public IProcessor {
    public:
        explicit Mute(std::atomic<bool>& active) : m_active(active) {}
        void prepare(const AudioFormat&) override {}
        bool isActive() const noexcept override { return m_active.load(); }
        QString reason() const override { return QStringLiteral("測試處理器"); }
        void process(double* samples, qint64 frames, int channels) noexcept override {
            std::fill_n(samples, frames * channels, 0.0);
        }

    private:
        std::atomic<bool>& m_active;
    };
};

/// 16 位元樣本裡最大的絕對值。
int peak16(const QByteArray& data) {
    int peak = 0;
    for (qsizetype i = 0; i + 2 <= data.size(); i += 2) {
        qint16 value = 0;
        std::memcpy(&value, data.constData() + i, 2);
        peak = std::max(peak, std::abs(static_cast<int>(value)));
    }
    return peak;
}

} // namespace

TEST_CASE("AC-05-3（T-229）：下一首晚到而且格式不同，好了才換裝置，兩首都完整") {
    Gate gate;
    StallRig rig;
    const StallTrack first = noiseTrack(1, kFirstSeconds);
    StallTrack next = noiseTrack(2, 0.5, pcmFormat(48000, 24));
    next.openGate = &gate;
    rig.provider.offer(1, next);
    rig.play(first);
    waitStarved(rig, gate, StallRig::framesOf(first));
    CHECK(rig.backend.sessions().size() == 1); // 還不知道格式，不先關裝置
    gate.release();
    REQUIRE(waitFinished(*rig.engine));
    CHECK_FALSE(gate.expired);
    CHECK_FALSE(rig.engine->decodeError().has_value());
    rig.engine.reset();
    CHECK(rig.provider.asked() == std::vector<quint64>{1, 2});
    CHECK(rig.count.balanced());
    const auto sessions = rig.backend.sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(startsWithThenSilence(sessions[0].data, first.data));
    CHECK(sessions[1].format == next.format);
    // 新裝置先送 50 毫秒靜音再接下一首
    const qsizetype silence = 48000 / 20 * next.format.bytesPerFrame();
    CHECK(sessions[1].data.left(silence).count('\0') == silence);
    CHECK(startsWithThenSilence(sessions[1].data.mid(silence), next.data));
}

TEST_CASE("AC-20-4（T-229）：經轉換器時下一首晚到，有答案才決定保留濾波狀態或推出曲尾") {
    // 同輸出格式：同一條濾波狀態接續；另一族：推出曲尾、重開裝置
    const bool sameOutput = GENERATE(true, false);
    CAPTURE(sameOutput);
    Gate gate;
    StallRig rig;
    auto converter = std::make_shared<FakeRateConverter>(kLatency, 192000);
    rig.chain.setRateConverter(converter);
    rig.backend.setDeviceCaps(capsTo192());
    const StallTrack first = noiseTrack(1, kFirstSeconds);
    StallTrack next = noiseTrack(2, 0.25, sameOutput ? cd() : pcmFormat(48000, 16));
    next.openGate = &gate;
    rig.provider.offer(1, next);
    rig.play(first);
    // 4 倍；曲尾的 31 框還在轉換器裡
    const qint64 sent = StallRig::framesOf(first) * 4;
    waitStarved(rig, gate, sent);
    CHECK(converter->drainCalls == 0);
    gate.release();
    REQUIRE(waitFinished(*rig.engine));
    CHECK_FALSE(gate.expired);
    CHECK_FALSE(rig.engine->rateConverterError().has_value());
    rig.engine.reset();
    CHECK(rig.count.balanced());
    CHECK(converter->resetCalls == 0);

    const qint64 nextFrames = StallRig::framesOf(next) * 4;
    const auto sessions = rig.backend.sessions();
    REQUIRE(sessions.size() == (sameOutput ? 1 : 2));
    const QByteArray head = withoutGap(sessions[0].data, sent);
    if (sameOutput) {
        CHECK(converter->prepareCalls == 1);
        const qint64 total = kLatency + sent + nextFrames;
        REQUIRE(head.size() >= total * kConvertedBytes);
        CHECK(worstRepeatError(first.data + next.data, 2, 4, kLatency, head, total) <= 1);
    } else {
        CHECK(converter->prepareCalls == 2);
        REQUIRE(head.size() >= (kLatency + sent) * kConvertedBytes);
        CHECK(worstRepeatError(first.data, 2, 4, kLatency, head, kLatency + sent) <= 1);
        CHECK(sessions[1].format.rate == 192000);
        const QByteArray tail = sessions[1].data.mid(192000 / 20 * kConvertedBytes);
        REQUIRE(tail.size() >= (kLatency + nextFrames) * kConvertedBytes);
        CHECK(worstRepeatError(next.data, 2, 4, kLatency, tail, kLatency + nextFrames) <= 1);
    }
}

TEST_CASE("AC-05-1（T-229）：晚到的答案是沒有下一首，這時才算播完；經轉換器時曲尾照常推出") {
    const bool convert = GENERATE(false, true);
    CAPTURE(convert);
    Gate gate;
    StallRig rig;
    auto converter = std::make_shared<FakeRateConverter>(kLatency, 192000);
    if (convert) {
        rig.chain.setRateConverter(converter);
        rig.backend.setDeviceCaps(capsTo192());
    }
    rig.provider.emptyGate = &gate;
    const StallTrack first = noiseTrack(1, kFirstSeconds);
    rig.play(first);
    const qint64 sent = StallRig::framesOf(first) * (convert ? 4 : 1);
    waitStarved(rig, gate, sent);
    CHECK(converter->drainCalls == 0);
    gate.release();
    REQUIRE(waitFinished(*rig.engine));
    CHECK_FALSE(gate.expired);
    CHECK_FALSE(rig.engine->decodeError().has_value());
    rig.engine.reset();
    CHECK(rig.provider.asked() == std::vector<quint64>{1});
    CHECK(rig.count.balanced());
    REQUIRE(rig.backend.sessions().size() == 1);
    if (convert) {
        const QByteArray whole = withoutGap(rig.backend.captured(), sent);
        REQUIRE(whole.size() >= (kLatency + sent) * kConvertedBytes);
        CHECK(worstRepeatError(first.data, 2, 4, kLatency, whole, kLatency + sent) <= 1);
    } else {
        CHECK(startsWithThenSilence(rig.backend.captured(), first.data));
    }
}

TEST_CASE("AC-21-6（T-229）：等下一首的時候改處理器設定，緩衝照常重做，好了照常接上") {
    Gate gate;
    // 半速：從解完到播完有 1 秒以上，電腦忙時也來得及在播完之前重做
    StallRig rig(0.5);
    const auto mute = std::make_shared<MuteFactory>();
    rig.chain.add(mute, 200);
    const StallTrack first = noiseTrack(1, kFirstSeconds);
    StallTrack next = noiseTrack(2, 0.25);
    next.openGate = &gate;
    rig.provider.offer(1, next);
    rig.play(first);
    const qint64 length = StallRig::framesOf(first);
    // 剩下的比緩衝（約 0.74 秒）少：目前這首已經解完，在等下一首
    REQUIRE(waitUntil([&] { return rig.engine->renderedFrames() > length - 44100 * 6 / 10; }));
    REQUIRE(gate.entered);
    mute->active = true;
    rig.chain.requestRedo();
    REQUIRE(waitUntil([&] { return rig.engine->renderedFrames() >= length; }));
    CHECK(rig.engine->position().token == 1);
    CHECK_FALSE(rig.engine->isFinished());
    CHECK_FALSE(gate.expired);
    gate.release();
    REQUIRE(waitFinished(*rig.engine));
    CHECK(rig.engine->renderedFrames() == length + StallRig::framesOf(next)); // 沒掉也沒重複樣本
    rig.engine.reset();
    CHECK(rig.provider.asked() == std::vector<quint64>{1, 2}); // 重做之後不重問
    CHECK(rig.count.balanced());
    const QByteArray captured = rig.backend.captured();
    // 改之前送出的原樣；重做之後只剩抖動（最多 1 個最低位元）
    const qsizetype untouched = first.data.size() * 4 / 10;
    CHECK(captured.left(untouched) == first.data.left(untouched));
    CHECK(peak16(captured.mid(first.data.size() - 4096, 4096)) <= 1);
}
