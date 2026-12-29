#pragma once

// DSD 重新調變（US-31，T-223）的測試共用：假的 DSD → 浮點 PCM、收 DSD 來源的假調變器、
// 能力與開裝置的結果可以設定的輸出後端，以及組好的引擎。

#include "engine_helpers.h"
#include "fake_dsd_converter.h"
#include "signal_writer.h"

#include "audio/next_track.h"
#include "audio/processor_chain_impl.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace auralis::test {

inline AudioFormat floatPcm(quint32 rate, quint16 channels = 2) {
    return AudioFormat{rate, 32, 32, channels, true, 0};
}

/// 沒有規律的 DSD 位元流（雙聲道）。
inline QByteArray randomDsdBytes(qsizetype frames, quint32 seed = 777) {
    QByteArray dsd(frames * 8, Qt::Uninitialized);
    quint32 state = seed;
    for (char& byte : dsd) {
        state = state * 1664525u + 1013904223u;
        byte = static_cast<char>(state >> 24);
    }
    return dsd;
}

/// 假的 DSD → PCM：每 bytesPer 個位元組（一個聲道）出一個樣本，值是這一組與上一組裡
/// 1 的比例的平均。上一組就是它的濾波歷史，開啟時是靜音碼 0x69（一半 1，值是 0）。
class FakeDsdToPcm final : public DsdToPcm {
public:
    static double level(const quint8* bytes, int count) {
        int ones = 0;
        for (int i = 0; i < count; ++i) {
            ones += std::popcount(bytes[i]);
        }
        return static_cast<double>(ones - 4 * count) / (4.0 * count);
    }
    /// 從歷史是靜音開始轉整段（雙聲道）；測試用它獨立算期望值。
    static std::vector<double> expected(const QByteArray& dsd, int bytesPer) {
        std::vector<double> out;
        double previous[2] = {};
        const auto* bytes = reinterpret_cast<const quint8*>(dsd.constData());
        for (qsizetype frame = 0; frame < dsd.size() / 8; ++frame) {
            for (int at = 0; at < 4; at += bytesPer) {
                for (int ch = 0; ch < 2; ++ch) {
                    const double now = level(bytes + frame * 8 + ch * 4 + at, bytesPer);
                    out.push_back((previous[ch] + now) / 2.0);
                    previous[ch] = now;
                }
            }
        }
        return out;
    }

    Result<bool> open(const DsdFormat& format, quint32 pcmRate) override {
        ++opens;
        if (failOpen) {
            return Error{QStringLiteral("假的 DSD 轉 PCM 開不了"), 0, QStringLiteral("open")};
        }
        lastRate = pcmRate;
        m_bytesPer = static_cast<int>(format.dsdRate / pcmRate / 8);
        m_channels = format.channels;
        m_previous[0] = m_previous[1] = 0.0;
        return true;
    }
    qint64 maxOutputFrames(qint64 dsdFrames) const noexcept override {
        return dsdFrames * 4 / m_bytesPer;
    }
    qint64 convert(const std::byte* dsd, qint64 dsdFrames, double* out) noexcept override {
        const auto* bytes = reinterpret_cast<const quint8*>(dsd);
        for (qint64 frame = 0; frame < dsdFrames; ++frame) {
            for (int at = 0; at < 4; at += m_bytesPer) {
                for (int ch = 0; ch < m_channels; ++ch) {
                    const double now =
                        level(bytes + (frame * m_channels + ch) * 4 + at, m_bytesPer);
                    *out++ = (m_previous[ch] + now) / 2.0;
                    m_previous[ch] = now;
                }
            }
        }
        return dsdFrames * 4 / m_bytesPer;
    }

    std::atomic<int> opens{0};
    std::atomic<quint32> lastRate{0};
    bool failOpen = false;

private:
    int m_bytesPer = 1;
    int m_channels = 2;
    double m_previous[2] = {};
};

/// 收 DSD 解出來的 PCM 的假調變器：DSD 來源要 pcmRate 的浮點 PCM，輸出固定的 dsdRate；
/// 位元流只看輸出框序號（dsdPattern），送到裝置之後能逐位元比對。記下收到的 PCM。
class FakeRemodulator final : public RateConverter {
public:
    explicit FakeRemodulator(quint32 dsdRate = 11289600, quint32 pcmRate = 352800)
        : m_dsdRate(dsdRate), m_pcmRate(pcmRate) {}

    QString name() const override { return QStringLiteral("假的重新調變"); }
    bool acceptsDsdSource() const noexcept override { return accepts; }
    std::optional<AudioFormat> pcmForDsdSource(const DsdFormat& dsd,
                                               const DeviceCaps& caps) override {
        ++pcmForDsdCalls;
        lastCaps = caps;
        if (!caps.dsdRates.contains(m_dsdRate)) {
            return std::nullopt;
        }
        return floatPcm(m_pcmRate, dsd.channels);
    }
    std::optional<AudioFormat> outputFormat(const AudioFormat& source,
                                            const DeviceCaps& caps) override {
        // 一般 PCM 曲目（整數）只有 pcmToDsd 時才調變
        if ((!source.isFloat && !pcmToDsd) || !caps.dsdRates.contains(m_dsdRate)) {
            return std::nullopt;
        }
        return dsdOutputFormat(m_dsdRate, source.channels);
    }
    Result<bool> prepare(const AudioFormat& from, const AudioFormat& output) override {
        ++prepareCalls;
        if (failPrepare) {
            return Error{QStringLiteral("假的準備失敗"), 0, QStringLiteral("prepare")};
        }
        lastInput = from;
        lastOutput = output;
        m_in = from.rate;
        m_out = output.dsdRate / 32;
        m_channels = from.channels;
        m_consumed = 0;
        m_frame = 0;
        return true;
    }
    RateConvertResult process(const double* in, qint64 inFrames, double* out,
                              qint64 outCapacity) noexcept override {
        thread.store(GetCurrentThreadId());
        if (failAfter >= 0 && processCalls.load() >= failAfter) {
            return {0, 0, -1};
        }
        ++processCalls;
        maxInput = std::max(maxInput.load(), inFrames);
        const qint64 before = m_consumed * m_out / m_in;
        qint64 produced = (m_consumed + inFrames) * m_out / m_in - before;
        if (produced > outCapacity) {
            return {0, 0, -1};
        }
        m_consumed += inFrames;
        for (qint64 i = 0; i < inFrames * m_channels; ++i) {
            const qint64 at = recorded.load();
            if (at < static_cast<qint64>(input.size())) {
                input[static_cast<std::size_t>(at)] = in[i];
                recorded = at + 1;
            }
        }
        auto* bytes = reinterpret_cast<quint8*>(out);
        for (qint64 f = 0; f < produced; ++f, ++m_frame) {
            for (int ch = 0; ch < m_channels; ++ch) {
                for (int b = 0; b < 4; ++b) {
                    *bytes++ = dsdPattern(m_frame, ch, b);
                }
            }
        }
        return {inFrames, produced, 0};
    }
    qint64 latencyFrames() const noexcept override { return 0; }
    RateConvertResult drain(double*, qint64) noexcept override {
        ++drainCalls;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (holdDrain && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return {0, 0, 0};
    }
    void reset() noexcept override {
        ++resetCalls;
        recordedAtReset = recorded.load();
    }
    QString lastError() const override { return QStringLiteral("假的調變錯誤"); }

    /// 收到的樣本（交錯）；先配好，播放中不配置。
    std::vector<double> input = std::vector<double>(4000000);
    std::atomic<qint64> recorded{0};
    std::atomic<qint64> recordedAtReset{-1};
    std::atomic<qint64> maxInput{0};
    std::atomic<int> pcmForDsdCalls{0};
    std::atomic<int> prepareCalls{0};
    std::atomic<int> processCalls{0};
    std::atomic<int> drainCalls{0};
    std::atomic<int> resetCalls{0};
    /// drain 停在裡面，直到測試放行。
    std::atomic<bool> holdDrain{false};
    std::atomic<int> failAfter{-1};
    std::atomic<unsigned long> thread{0};
    bool accepts = true;
    bool pcmToDsd = false;
    bool failPrepare = false;
    AudioFormat lastInput;
    AudioFormat lastOutput;
    DeviceCaps lastCaps;

private:
    quint32 m_dsdRate;
    quint32 m_pcmRate;
    qint64 m_in = 1;
    qint64 m_out = 1;
    int m_channels = 2;
    qint64 m_consumed = 0;
    qint64 m_frame = 0;
};

/// 收 44.1–768 kHz 與 DSD64–DSD512 的裝置。
inline DeviceCaps dsdCaps() {
    DeviceCaps caps;
    caps.rates = {44100,  48000,  88200,  96000,  176400, 192000,
                  352800, 384000, 705600, 768000, 1411200};
    caps.maxBits = 24;
    caps.dsdRates = {2822400, 5644800, 11289600, 22579200};
    return caps;
}

/// Capture 加上可以設定的能力與開裝置的結果；記下問能力與開裝置的經過。
class DsdBackend final : public IOutputBackend, public DeviceCapsSource {
public:
    explicit DsdBackend(core::CaptureBackend::Options options = fastCapture())
        : m_capture(options) {}

    QString name() const override { return QStringLiteral("DSD 裝置"); }
    Result<AudioFormat> open(const AudioFormat& requested) override {
        opened.push_back(requested);
        if (requested.dsdRate != 0 && requested.dsdRate == rejectDsdRate) {
            m_kind = rejectKind;
            return Error{QStringLiteral("裝置不收這個 DSD 速率"), 0, QStringLiteral("open")};
        }
        if (requested.dsdRate != 0 && requested.dsdRate == rejectSourceRate) {
            m_kind = OutputErrorKind::FormatNotSupported;
            return Error{QStringLiteral("裝置不收來源的 DSD 速率"), 0, QStringLiteral("open")};
        }
        m_kind = OutputErrorKind::Other;
        auto result = m_capture.open(requested);
        m_open = result.hasValue();
        return result;
    }
    Result<bool> start(IRenderSource& source) override {
        const std::lock_guard lock(m_startMutex);
        if (m_held) {
            m_pending = &source;
            return true;
        }
        return m_capture.start(source);
    }
    void stop() noexcept override {
        const std::lock_guard lock(m_startMutex);
        m_pending = nullptr;
        m_capture.stop();
    }
    /// 裝置開了也先不要資料，直到 release()：測試在這段時間等引擎解到要的地方，和電腦忙不忙無關。
    void hold() {
        const std::lock_guard lock(m_startMutex);
        m_held = true;
    }
    void release() {
        const std::lock_guard lock(m_startMutex);
        m_held = false;
        if (m_pending != nullptr) {
            (void)m_capture.start(*std::exchange(m_pending, nullptr));
        }
    }
    void close() noexcept override {
        m_capture.close();
        m_open = false;
    }
    OutputErrorKind lastErrorKind() const noexcept override { return m_kind; }
    std::optional<OutputError> playbackError() const override { return std::nullopt; }
    QString signalChange() const override { return change; }
    DeviceCaps deviceCaps(quint16) override {
        asked.push_back(m_open);
        return m_open || !capsOnlyWhenOpen ? caps : DeviceCaps{};
    }

    const core::CaptureBackend& capture() const { return m_capture; }

    DeviceCaps caps = dsdCaps();
    /// 像 ASIO：開了才知道能力。
    bool capsOnlyWhenOpen = false;
    /// 以這個 DSD 速率開時失敗，種類是 rejectKind。
    quint32 rejectDsdRate = 0;
    OutputErrorKind rejectKind = OutputErrorKind::FormatNotSupported;
    /// 同上，另一個速率（來源的）；種類固定是格式不支援，訊息不同。
    quint32 rejectSourceRate = 0;
    QString change;
    /// 每次問能力時裝置是不是開著。
    std::vector<bool> asked;
    std::vector<AudioFormat> opened;

private:
    core::CaptureBackend m_capture;
    std::mutex m_startMutex;
    bool m_held = false;
    IRenderSource* m_pending = nullptr;
    bool m_open = false;
    OutputErrorKind m_kind = OutputErrorKind::Other;
};

class QueuedTracks final : public core::NextTrackProvider {
public:
    void add(const AudioFormat& format, QByteArray data, quint64 token) {
        m_tracks.push_back(core::EngineTrack{
            std::make_unique<MemorySource>(format, std::move(data)), 0, -1, token});
    }
    std::optional<core::EngineTrack> nextTrack() override {
        if (m_tracks.empty()) {
            return std::nullopt;
        }
        core::EngineTrack track = std::move(m_tracks.front());
        m_tracks.pop_front();
        ++handed;
        return track;
    }

    /// 引擎已經拿走幾首。
    std::atomic<int> handed{0};

private:
    std::deque<core::EngineTrack> m_tracks;
};

/// 組好的引擎：原生 DSD 包裝器、假的 DSD → PCM、假調變器。
struct RemodulateRig {
    explicit RemodulateRig(core::CaptureBackend::Options options = fastCapture())
        : backend(options) {
        chain.setRateConverter(converter);
        engine = std::make_unique<core::PlaybackEngine>(chain);
        engine->setDsdSink(std::make_shared<PassthroughDsdSink>());
        engine->setDsdToPcm(toPcm);
        engine->setNextTrackProvider(&next);
    }
    Result<core::PlaybackEngine::Status> play(const AudioFormat& format, const QByteArray& data) {
        return engine->play(
            core::EngineTrack{std::make_unique<MemorySource>(format, data), 0, -1, 1}, backend);
    }
    bool waitFor(const std::function<bool()>& condition, int timeoutMs = 20000) const {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (!condition() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return condition();
    }
    QList<core::CaptureBackend::Session> sessions() const { return backend.capture().sessions(); }
    /// 轉換器收到的 PCM 從第 from 個樣本起和 expected 相同。
    bool received(const std::vector<double>& expected, qint64 from = 0) const {
        return converter->recorded - from >= static_cast<qint64>(expected.size()) &&
               std::equal(expected.begin(), expected.end(), converter->input.begin() + from);
    }

    core::ProcessorChainImpl chain;
    std::shared_ptr<FakeRemodulator> converter = std::make_shared<FakeRemodulator>();
    std::shared_ptr<FakeDsdToPcm> toPcm = std::make_shared<FakeDsdToPcm>();
    QueuedTracks next; // 要活得比引擎久
    DsdBackend backend;
    std::unique_ptr<core::PlaybackEngine> engine;
};

} // namespace auralis::test
