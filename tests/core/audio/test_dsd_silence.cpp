// DSD 曲目的靜音（AC-04-6）：換格式排空與欠載時，引擎補的是包裝器轉換過的 DSD 靜音（0x69），
// 不是 0；PCM 路徑維持 0。用 Capture 後端與測試用的 DoP 包裝器逐框檢查。
// 同一個會欠載的音源也拿來測輸出串流關閉時寫進日誌的欠載次數（T-159）。
#include "dop_test_sink.h"
#include "engine_helpers.h"
#include "signal_writer.h"

#include <auralis/dsd.h>

#include <catch2/catch_test_macros.hpp>

#include <QRegularExpression>
#include <QtEndian>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <vector>

using auralis::AudioFormat;
using auralis::Result;
using auralis::core::CaptureBackend;
using auralis::core::EngineTrack;
using auralis::core::NextTrackProvider;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::cd;
using auralis::test::fastCapture;
using auralis::test::MemorySource;
using auralis::test::StatelessDopSink;

namespace {

/// 換格式時送的靜音下限（毫秒），和引擎的設定相同。
constexpr int kSilenceMs = 50;
constexpr quint8 kDsdSilence = 0x69;

AudioFormat dsd64() {
    AudioFormat format;
    format.dsdRate = 2822400;
    format.bits = 1;
    format.container = 32;
    format.channels = 2;
    return format;
}

/// 隨機的 DSD 位元流，刻意不含靜音碼 0x69，檢查時才分得出哪些是引擎補的靜音。
QByteArray dsdNoise(qint64 frames, unsigned seed) {
    QByteArray data(static_cast<qsizetype>(frames * 8), Qt::Uninitialized);
    std::mt19937 random(seed);
    for (char& byte : data) {
        quint8 value = static_cast<quint8>(random() & 0xFF);
        byte = static_cast<char>(value == kDsdSilence ? 0x96 : value);
    }
    return data;
}

/// 把 DoP 樣本框拆回每個聲道的 DSD 位元組；任何一框不是合法的 DoP 封包時 problem 不是空的。
struct DopParse {
    QString problem;
    QByteArray channel[2];
};

DopParse parseDop(const QByteArray& data, bool strictAlternation) {
    DopParse parsed;
    const qsizetype frames = data.size() / 8;
    quint32 previous = 0;
    for (qsizetype i = 0; i < frames && parsed.problem.isEmpty(); ++i) {
        quint32 marker = 0;
        for (int ch = 0; ch < 2; ++ch) {
            const auto sample = qFromLittleEndian<quint32>(data.constData() + (i * 2 + ch) * 4);
            const quint32 mark = sample >> 24;
            if ((mark != 0x05 && mark != 0xFA) || (sample & 0xFF) != 0 ||
                (ch == 1 && mark != marker)) {
                parsed.problem = QStringLiteral("第 %1 框不是 DoP 封包（0x%2）")
                                     .arg(i)
                                     .arg(sample, 8, 16, QLatin1Char('0'));
                break;
            }
            marker = mark;
            parsed.channel[ch].append(static_cast<char>((sample >> 16) & 0xFF));
            parsed.channel[ch].append(static_cast<char>((sample >> 8) & 0xFF));
        }
        if (parsed.problem.isEmpty() && strictAlternation && i > 0 && marker == previous) {
            parsed.problem = QStringLiteral("第 %1 框的標記沒有交替").arg(i);
        }
        previous = marker;
    }
    return parsed;
}

/// 輸入（以 4 位元組為單位交錯的兩個聲道）拆成各聲道的位元組。
QByteArray channelOf(const QByteArray& dsd, int ch) {
    QByteArray out;
    for (qsizetype at = ch * 4; at < dsd.size(); at += 8) {
        out.append(dsd.mid(at, 4));
    }
    return out;
}

bool allSilence(const QByteArray& bytes) {
    return std::all_of(bytes.begin(), bytes.end(),
                       [](char byte) { return static_cast<quint8>(byte) == kDsdSilence; });
}

QByteArray withoutSilence(QByteArray bytes) {
    bytes.removeIf([](char byte) { return static_cast<quint8>(byte) == kDsdSilence; });
    return bytes;
}

class OneNext final : public NextTrackProvider {
public:
    explicit OneNext(EngineTrack track) { m_track.push_back(std::move(track)); }
    std::optional<EngineTrack> nextTrack() override {
        if (m_track.empty()) {
            return std::nullopt;
        }
        EngineTrack track = std::move(m_track.front());
        m_track.pop_front();
        return track;
    }

private:
    std::deque<EngineTrack> m_track;
};

/// 開關打開後，下一次 read() 停住直到放行：讓緩衝讀空、造成欠載。
class GatedSource final : public auralis::IAudioSource {
public:
    GatedSource(AudioFormat format, QByteArray data) : m_inner(format, std::move(data)) {}
    AudioFormat format() const override { return m_inner.format(); }
    qint64 lengthFrames() const override { return m_inner.lengthFrames(); }
    Result<qint64> read(std::byte* dest, qint64 maxFrames) override {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (armed.load() && !released.load() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return m_inner.read(dest, maxFrames);
    }
    Result<qint64> seek(qint64 frame) override { return m_inner.seek(frame); }

    std::atomic<bool> armed{false};
    std::atomic<bool> released{false};

private:
    MemorySource m_inner;
};

} // namespace

TEST_CASE("AC-04-6：從 DSD 換到 PCM，DoP 裝置關閉前送的都是 DoP 靜音封包（≥ 50 ms，不是 0）") {
    const QByteArray a = dsdNoise(8000, 471);
    const QByteArray b = auralis::test::makeNoise(cd(), 4410, 472);
    OneNext provider(EngineTrack{std::make_unique<MemorySource>(cd(), b), 0, -1, 2});
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<StatelessDopSink>());
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    REQUIRE(engine.play(EngineTrack{std::make_unique<MemorySource>(dsd64(), a), 0, -1, 1}, capture)
                .hasValue());
    REQUIRE(auralis::test::waitFinished(engine));
    CHECK_FALSE(engine.decodeError().has_value());
    const auto sessions = capture.sessions();
    REQUIRE(sessions.size() == 2);

    // DoP 段：曲目之後到關閉的每一框都是 DoP 封包、標記一路交替，內容全是靜音碼
    const QByteArray& dop = sessions[0].data;
    REQUIRE(dop.size() > a.size() * 2);
    const DopParse parsed = parseDop(dop, true);
    INFO(parsed.problem.toStdString());
    REQUIRE(parsed.problem.isEmpty());
    for (int ch = 0; ch < 2; ++ch) {
        const QByteArray input = channelOf(a, ch);
        CHECK(parsed.channel[ch].left(input.size()) == input);
        CHECK(allSilence(parsed.channel[ch].mid(input.size())));
    }
    const qsizetype tailFrames = (dop.size() - a.size() * 2) / 8;
    CHECK(tailFrames >= 176400LL * kSilenceMs / 1000);

    // PCM 段：開頭仍是數位靜音 0
    const qsizetype at = sessions[1].data.indexOf(b);
    REQUIRE(at >= 0);
    CHECK(at >= 44100LL * kSilenceMs / 1000 * 4);
    CHECK(std::all_of(sessions[1].data.begin(), sessions[1].data.begin() + at,
                      [](char byte) { return byte == 0; }));
}

TEST_CASE("AC-04-6：DSD 曲目欠載與播完時，補的是 DoP 靜音封包，不是 0") {
    const QByteArray a = dsdNoise(88200, 481); // DSD64 一秒
    auto gated = std::make_unique<GatedSource>(dsd64(), a);
    GatedSource* gate = gated.get();
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<StatelessDopSink>());
    CaptureBackend capture(fastCapture());
    REQUIRE(engine.play(std::move(gated), capture).hasValue());
    gate->armed.store(true);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (engine.underruns() == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(engine.underruns() > 0);
    gate->released.store(true);
    REQUIRE(auralis::test::waitFinished(engine));

    // 每一框都是 DoP 封包（欠載補的那段也是）；拿掉靜音碼之後就是原本的曲目
    const DopParse parsed = parseDop(capture.captured(), false);
    INFO(parsed.problem.toStdString());
    REQUIRE(parsed.problem.isEmpty());
    for (int ch = 0; ch < 2; ++ch) {
        const QByteArray input = channelOf(a, ch);
        CHECK(parsed.channel[ch].size() > input.size());
        CHECK(withoutSilence(parsed.channel[ch]) == input);
    }
}

namespace {

/// 引擎寫的輸出串流日誌（類別 auralis.engine）。
struct StreamLog {
    QtMsgType type = QtDebugMsg;
    QString message;
};

std::mutex g_streamLogMutex;
std::vector<StreamLog> g_streamLogs;

void collectStreamLog(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    if (context.category && std::strcmp(context.category, "auralis.engine") == 0) {
        const std::lock_guard lock(g_streamLogMutex);
        g_streamLogs.push_back({type, message});
    }
}

/// 測試期間收下引擎的日誌。
struct StreamLogCapture {
    QtMessageHandler previous;
    StreamLogCapture() {
        {
            const std::lock_guard lock(g_streamLogMutex);
            g_streamLogs.clear();
        }
        previous = qInstallMessageHandler(collectStreamLog);
    }
    ~StreamLogCapture() { qInstallMessageHandler(previous); }
    StreamLogCapture(const StreamLogCapture&) = delete;
    StreamLogCapture& operator=(const StreamLogCapture&) = delete;
    std::vector<StreamLog> logs() const {
        const std::lock_guard lock(g_streamLogMutex);
        return g_streamLogs;
    }
};

/// 日誌裡「欠載 N 次」的 N；沒有時 -1。
qint64 underrunsIn(const QString& message) {
    static const QRegularExpression pattern(QStringLiteral("欠載 (\\d+) 次"));
    const auto match = pattern.match(message);
    return match.hasMatch() ? match.captured(1).toLongLong() : -1;
}

AudioFormat pcm48k() {
    AudioFormat format = cd();
    format.rate = 48000;
    return format;
}

} // namespace

TEST_CASE("AC-27-5：輸出串流關閉時寫一筆這段的欠載次數（增量），有欠載時是警告") {
    const StreamLogCapture logCapture;
    const QByteArray a = auralis::test::makeNoise(cd(), 44100, 491);
    const QByteArray b = auralis::test::makeNoise(pcm48k(), 4800, 492);
    auto gated = std::make_unique<GatedSource>(cd(), a);
    GatedSource* gate = gated.get();
    OneNext provider(EngineTrack{std::make_unique<MemorySource>(pcm48k(), b), 0, -1, 2});
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    REQUIRE(engine.play(EngineTrack{std::move(gated), 0, -1, 1}, capture).hasValue());
    gate->armed.store(true);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (engine.underruns() == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(engine.underruns() > 0);
    gate->released.store(true);
    REQUIRE(auralis::test::waitFinished(engine));
    REQUIRE(capture.sessions().size() == 2);

    // 換格式關掉第一段、停止關掉第二段：各一筆，次數是那一段自己的（第二段沒有欠載）
    const auto logs = logCapture.logs();
    REQUIRE(logs.size() == 2);
    for (const auto& log : logs) {
        INFO(log.message.toStdString());
        CHECK(log.message.contains(QStringLiteral("Capture")));
    }
    CHECK(logs[0].message.contains(QStringLiteral("44100 Hz")));
    CHECK(logs[1].message.contains(QStringLiteral("48000 Hz")));
    CHECK(underrunsIn(logs[0].message) > 0);
    CHECK(underrunsIn(logs[1].message) == 0);
    CHECK(underrunsIn(logs[0].message) + underrunsIn(logs[1].message) == engine.underruns());
    CHECK(logs[0].type == QtWarningMsg);
    CHECK(logs[1].type == QtInfoMsg);
}

TEST_CASE("AC-27-5：沒有送過資料的串流不寫日誌；正常停止與引擎解構各寫一筆欠載 0 次") {
    const StreamLogCapture logCapture;
    const QByteArray a = auralis::test::makeNoise(cd(), 44100, 493);
    ProcessorChainImpl chain;
    {
        // 後端要比引擎活得久（引擎解構時停止並關閉它）
        CaptureBackend capture(fastCapture());
        PlaybackEngine engine(chain);
        // 開了裝置但在啟動後端前取消：沒有送過資料，不算一段串流
        REQUIRE_FALSE(engine
                          .play(EngineTrack{std::make_unique<MemorySource>(cd(), a), 0, -1, 1},
                                capture, [] { return true; })
                          .hasValue());
        CHECK(logCapture.logs().empty());

        REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), a), capture).hasValue());
        engine.stop();
        // 已經停了：再停不會重寫
        engine.stop();
        REQUIRE(logCapture.logs().size() == 1);

        // 播放中結束程式（引擎解構）也寫
        REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), a), capture).hasValue());
    }
    const auto logs = logCapture.logs();
    REQUIRE(logs.size() == 2);
    for (const auto& log : logs) {
        INFO(log.message.toStdString());
        CHECK(log.type == QtInfoMsg);
        CHECK(underrunsIn(log.message) == 0);
    }
}
