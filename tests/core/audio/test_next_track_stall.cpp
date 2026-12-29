// 硬碟停頓時接續不斷音（T-229，P-186）：下一首的開檔、跳到起點、關上一首各停 2 秒，1 倍速、
// 解碼超前 500 毫秒（緩衝約 0.74 秒）照樣沒有欠載、逐位元相同。讀檔（read）停住不在這裡：
// 那要靠從記憶體播放。
#include "signal_writer.h"
#include "stall_source.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using auralis::AudioFormat;
using auralis::core::CaptureBackend;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::cd;
using auralis::test::makeNoise;
using auralis::test::openStalled;
using auralis::test::SourceCount;
using auralis::test::StallProvider;
using auralis::test::StallTrack;
using auralis::test::startsWithThenSilence;
using auralis::test::waitFinished;

namespace {

constexpr int kStallMs = 2000;

enum class Stall { Open, Seek, Close, All };

/// 下一首從這裡開始播：起點不是 0 才會跳轉。
constexpr qint64 kStartFrame = 4410;

/// 上一首的長度：下一首一開始播就去準備，這段時間要夠它停完（全部一起停時是開檔加跳轉）。
/// 開檔會停的要比 5 秒長很多：以前剩 5 秒才開檔，更短的話在啟動裝置之前就開好了，測不到。
double firstSeconds(Stall stall) {
    return stall == Stall::Open || stall == Stall::All ? 7.0 : 3.0;
}

void applyStall(StallTrack& first, StallTrack& second, Stall stall) {
    const auto on = [stall](Stall kind) {
        return stall == kind || stall == Stall::All ? kStallMs : 0;
    };
    first.closeMs = on(Stall::Close);
    second.openMs = on(Stall::Open);
    second.seekMs = on(Stall::Seek);
}

/// 依序播 first、second（1 倍速）；回傳欠載次數，內容留在 capture。
qint64 playBoth(const StallTrack& first, const StallTrack& second, CaptureBackend& capture) {
    SourceCount count;
    qint64 underruns = -1;
    {
        StallProvider provider(count);
        provider.offer(first.token, second);
        ProcessorChainImpl chain;
        PlaybackEngine engine(chain);
        engine.setDecodeAheadMs(500);
        engine.setNextTrackProvider(&provider);
        REQUIRE(engine.play(openStalled(first, count), capture));
        CHECK(waitFinished(engine));
        CHECK_FALSE(engine.decodeError().has_value());
        CHECK(provider.asked() == std::vector<quint64>{first.token, second.token});
        underruns = engine.underruns();
    }
    CHECK(count.opened == 2);
    CHECK(count.balanced());
    return underruns;
}

} // namespace

TEST_CASE("AC-05-1（T-229）：下一首的開檔、跳轉、關上一首停 2 秒，同格式接續沒有欠載、逐位元相同") {
    const Stall stall = GENERATE(Stall::Open, Stall::Seek, Stall::Close, Stall::All);
    CAPTURE(static_cast<int>(stall));
    StallTrack first;
    first.token = 1;
    first.data = makeNoise(cd(), static_cast<int>(44100 * firstSeconds(stall)), 11);
    StallTrack second;
    second.token = 2;
    second.startFrame = kStartFrame;
    second.data = makeNoise(cd(), 44100 * 3, 12);
    applyStall(first, second, stall);
    CaptureBackend capture;
    CHECK(playBoth(first, second, capture) == 0);
    REQUIRE(capture.sessions().size() == 1);
    CHECK(startsWithThenSilence(capture.captured(),
                                first.data + second.data.mid(kStartFrame * cd().bytesPerFrame())));
}

TEST_CASE("AC-05-3（T-229）：下一首的開檔、跳轉、關上一首停 2 秒，換格式接續沒有欠載、逐位元相同") {
    const Stall stall = GENERATE(Stall::Open, Stall::Seek, Stall::Close, Stall::All);
    CAPTURE(static_cast<int>(stall));
    AudioFormat other = cd();
    other.rate = 48000;
    StallTrack first;
    first.token = 1;
    first.data = makeNoise(cd(), static_cast<int>(44100 * firstSeconds(stall)), 13);
    StallTrack second;
    second.token = 2;
    second.format = other;
    second.startFrame = kStartFrame;
    second.data = makeNoise(other, 48000 * 3, 14);
    applyStall(first, second, stall);
    CaptureBackend capture;
    CHECK(playBoth(first, second, capture) == 0);
    const auto sessions = capture.sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(startsWithThenSilence(sessions[0].data, first.data));
    // 新裝置先送 50 毫秒靜音再接下一首
    const QByteArray expected = second.data.mid(kStartFrame * other.bytesPerFrame());
    const qsizetype silence = 48000 / 20 * other.bytesPerFrame();
    CHECK(sessions[1].data.left(silence).count('\0') == silence);
    CHECK(startsWithThenSilence(sessions[1].data.mid(silence), expected));
}

TEST_CASE("AC-07-2（T-229）：同一個檔的相鄰兩軌，開檔、跳轉、關上一軌停 2 秒，等於整段、沒有欠載") {
    const Stall stall = GENERATE(Stall::Open, Stall::Seek, Stall::Close, Stall::All);
    CAPTURE(static_cast<int>(stall));
    const qint64 border = static_cast<qint64>(44100 * firstSeconds(stall));
    const qint64 end = border + 44100 * 3;
    const QByteArray album = makeNoise(cd(), static_cast<int>(end + 44100), 15);
    StallTrack first;
    first.token = 1;
    first.data = album;
    first.endFrame = border;
    StallTrack second;
    second.token = 2;
    second.data = album;
    second.startFrame = border;
    second.endFrame = end;
    applyStall(first, second, stall);
    CaptureBackend capture;
    CHECK(playBoth(first, second, capture) == 0);
    REQUIRE(capture.sessions().size() == 1);
    CHECK(startsWithThenSilence(capture.captured(), album.left(end * cd().bytesPerFrame())));
}
