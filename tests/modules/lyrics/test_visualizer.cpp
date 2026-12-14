// 視覺化的分析（US-23，T-163）：正弦落在正確的頻帶、−72 dB 以下為 0、0 dBFS 為 1、回落 300 毫秒、
// 波形點數與範圍；單例 Visualizer 的讀者登記、狀態（暫停停住、停止清空、DSD 無資料）、
// 世代改變時清空，以及資料和位置的時間差（AC-23-2）。輸出監看用假的，不開裝置。
#include "spectrum_analyzer.h"
#include "visualizer_view.h"

#include "fake_playback_service.h"

#include <auralis/module_settings.h>
#include <auralis/output_monitor.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QHash>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <vector>

using namespace auralis;
using namespace auralis::mod::lyr;
using namespace auralis::test;
using Catch::Approx;

namespace {

/// 交錯的 frames × channels 正弦（每個聲道相同）。
std::vector<float> sine(double hz, double dbfs, quint32 rate, qint64 frames, quint16 channels) {
    const double amp = std::pow(10.0, dbfs / 20.0);
    std::vector<float> out(static_cast<size_t>(frames * channels));
    for (qint64 i = 0; i < frames; ++i) {
        const auto v = static_cast<float>(amp * std::sin(2.0 * std::numbers::pi * hz * i / rate));
        for (quint16 c = 0; c < channels; ++c) {
            out[static_cast<size_t>(i * channels + c)] = v;
        }
    }
    return out;
}

int bandOf(double hz) {
    for (int i = 0; i < SpectrumAnalyzer::kBands; ++i) {
        if (hz >= SpectrumAnalyzer::bandEdgeHz(i) && hz < SpectrumAnalyzer::bandEdgeHz(i + 1)) {
            return i;
        }
    }
    return -1;
}

int loudestBand(const SpectrumAnalyzer& a) {
    const auto& l = a.levels();
    return static_cast<int>(std::max_element(l.begin(), l.end()) - l.begin());
}

/// 剛好落在 FFT 某個 bin 中心的頻率（有效取樣率下），振幅不受窗的扇形損失影響。
double binCentered(double hz, quint32 rate) {
    const double effective = static_cast<double>(rate) / SpectrumAnalyzer::decimation(rate);
    const double bin = effective / SpectrumAnalyzer::kFftSize;
    return std::round(hz / bin) * bin;
}

class MemorySettings final : public ModuleSettings {
public:
    QVariant value(const QString& key, const QVariant& fallback) const override {
        return m_values.value(key, fallback);
    }
    void setValue(const QString& key, const QVariant& value) override {
        m_values.insert(key, value);
    }
    bool contains(const QString& key) const override { return m_values.contains(key); }
    void remove(const QString& key) override { m_values.remove(key); }

    QHash<QString, QVariant> m_values;
};

/// 假的輸出監看：signal(frame) 是每一框的值；read() 回傳結尾在 now 的那一段。
class FakeMonitor final : public OutputMonitor {
public:
    void addReader() noexcept override { ++readers; }
    void removeReader() noexcept override { --readers; }
    OutputMonitorBlock read(qint64 frames, std::vector<float>& samples) override {
        ++reads;
        OutputMonitorBlock block;
        block.state = state;
        block.generation = generation;
        samples.clear();
        if (state != OutputMonitorBlock::State::Ok) {
            return block;
        }
        frames = std::min({frames, now, static_cast<qint64>(rate / 2)});
        block.frame = now - frames;
        block.frames = frames;
        block.sampleRate = rate;
        block.channels = 2;
        samples.resize(static_cast<size_t>(frames * 2));
        for (qint64 i = 0; i < frames; ++i) {
            const float v = signal(block.frame + i);
            samples[static_cast<size_t>(i * 2)] = v;
            samples[static_cast<size_t>(i * 2 + 1)] = v;
        }
        return block;
    }

    int readers = 0;
    int reads = 0;
    OutputMonitorBlock::State state = OutputMonitorBlock::State::Ok;
    quint64 generation = 1;
    quint32 rate = 48000;
    qint64 now = 48000;
    std::function<float(qint64)> signal = [](qint64) {
        return 0.0f;
    };
};

float tone(qint64 frame, quint32 rate) {
    return static_cast<float>(0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * frame / rate));
}

bool allZero(const QList<qreal>& values) {
    return std::all_of(values.begin(), values.end(), [](qreal v) { return v == 0.0; });
}

} // namespace

TEST_CASE("AC-23-1：頻帶 64 條、20 Hz–20 kHz 對數分佈") {
    CHECK(SpectrumAnalyzer::bandEdgeHz(0) == Approx(20.0));
    CHECK(SpectrumAnalyzer::bandEdgeHz(64) == Approx(20000.0));
    CHECK(SpectrumAnalyzer::bandEdgeHz(32) == Approx(std::sqrt(20.0 * 20000.0)));
}

TEST_CASE("AC-23-1：已知頻率的正弦落在正確的頻帶（各取樣率）") {
    // 頻帶中心（幾何平均）的頻率：低頻的頻帶比 FFT 的 bin 窄，邊界附近的頻率會落到最近的 bin
    const auto center = [](int band) {
        return std::sqrt(SpectrumAnalyzer::bandEdgeHz(band) *
                         SpectrumAnalyzer::bandEdgeHz(band + 1));
    };
    for (const quint32 rate : {44100u, 48000u, 96000u, 192000u, 768000u}) {
        for (const double hz : {center(14), center(32), center(48), center(60)}) {
            SpectrumAnalyzer a;
            const auto s = sine(hz, -6.0, rate, SpectrumAnalyzer::spectrumFrames(rate), 2);
            a.analyzeSpectrum(s.data(), SpectrumAnalyzer::spectrumFrames(rate), 2, rate, 16.0);
            INFO("rate=" << rate << " hz=" << hz);
            CHECK(loudestBand(a) == bandOf(hz));
        }
    }
}

TEST_CASE("AC-23-1：0 dBFS 為 1、−72 dB 以下為 0、中間線性") {
    const quint32 rate = 48000;
    const qint64 n = SpectrumAnalyzer::spectrumFrames(rate);
    const double hz = binCentered(1000.0, rate);
    SpectrumAnalyzer a;
    auto s = sine(hz, 0.0, rate, n, 2);
    a.analyzeSpectrum(s.data(), n, 2, rate, 16.0);
    CHECK(a.levels()[bandOf(hz)] == Approx(1.0f).margin(0.01));

    a.reset();
    s = sine(hz, -36.0, rate, n, 2);
    a.analyzeSpectrum(s.data(), n, 2, rate, 16.0);
    CHECK(a.levels()[bandOf(hz)] == Approx(0.5f).margin(0.01));

    a.reset();
    s = sine(hz, -80.0, rate, n, 2);
    a.analyzeSpectrum(s.data(), n, 2, rate, 16.0);
    CHECK(a.levels()[bandOf(hz)] == 0.0f);

    // 靜音全部是 0
    a.reset();
    const std::vector<float> silence(static_cast<size_t>(n * 2), 0.0f);
    a.analyzeSpectrum(silence.data(), n, 2, rate, 16.0);
    CHECK(*std::max_element(a.levels().begin(), a.levels().end()) == 0.0f);
}

TEST_CASE("AC-23-1：上升立即、回落 300 毫秒從 1 到 0") {
    const quint32 rate = 48000;
    const qint64 n = SpectrumAnalyzer::spectrumFrames(rate);
    const double hz = binCentered(1000.0, rate);
    const int band = bandOf(hz);
    SpectrumAnalyzer a;
    const auto loud = sine(hz, 0.0, rate, n, 2);
    const std::vector<float> silence(static_cast<size_t>(n * 2), 0.0f);
    a.analyzeSpectrum(silence.data(), n, 2, rate, 16.0);
    a.analyzeSpectrum(loud.data(), n, 2, rate, 16.0);
    const float top = a.levels()[band];
    CHECK(top == Approx(1.0f).margin(0.01));
    a.analyzeSpectrum(silence.data(), n, 2, rate, 150.0);
    CHECK(a.levels()[band] == Approx(top - 0.5f).margin(0.01));
    a.analyzeSpectrum(silence.data(), n, 2, rate, 149.0);
    CHECK(a.levels()[band] > 0.0f);
    a.analyzeSpectrum(silence.data(), n, 2, rate, 10.0);
    CHECK(a.levels()[band] == 0.0f);
}

TEST_CASE("AC-23-1：波形 256 點、範圍 −1～1、最近 50 毫秒") {
    const quint32 rate = 96000;
    CHECK(SpectrumAnalyzer::waveformFrames(rate) == 4800);
    // 前面 1 秒靜音、最後 50 毫秒是滿格方波：波形只看最後 50 毫秒，所以每點都是 ±1
    const qint64 n = rate;
    std::vector<float> s(static_cast<size_t>(n * 2), 0.0f);
    for (qint64 i = n - 4800; i < n; ++i) {
        const float v = ((i / 100) % 2 == 0) ? 1.0f : -1.0f;
        s[static_cast<size_t>(i * 2)] = v;
        s[static_cast<size_t>(i * 2 + 1)] = v;
    }
    SpectrumAnalyzer a;
    a.analyzeWaveform(s.data(), n, 2, rate);
    REQUIRE(a.waveform().size() == 256);
    for (const float v : a.waveform()) {
        CHECK(std::abs(v) == Approx(1.0f));
    }
    // 聲道取平均：左 1、右 −1 是 0
    for (qint64 i = 0; i < n; ++i) {
        s[static_cast<size_t>(i * 2)] = 1.0f;
        s[static_cast<size_t>(i * 2 + 1)] = -1.0f;
    }
    a.analyzeWaveform(s.data(), n, 2, rate);
    CHECK(*std::max_element(a.waveform().begin(), a.waveform().end()) == 0.0f);
}

TEST_CASE("AC-23-1：模式預設 off、讀寫 LYR/visualizer、無效值當 off") {
    FakeMonitor monitor;
    FakePlaybackService playback;
    MemorySettings settings;
    {
        VisualizerView view(monitor, playback, &settings);
        CHECK(view.mode() == QStringLiteral("off"));
        view.setMode(QStringLiteral("spectrum"));
        CHECK(settings.m_values.value(QStringLiteral("visualizer")) == QStringLiteral("spectrum"));
    }
    VisualizerView again(monitor, playback, &settings);
    CHECK(again.mode() == QStringLiteral("spectrum"));
    again.setMode(QStringLiteral("bogus"));
    CHECK(again.mode() == QStringLiteral("off"));
    settings.m_values.insert(QStringLiteral("visualizer"), QStringLiteral("rainbow"));
    VisualizerView broken(monitor, playback, &settings);
    CHECK(broken.mode() == QStringLiteral("off"));
}

TEST_CASE("AC-23-3：關閉或畫面看不到時不登記讀者、不讀") {
    FakeMonitor monitor;
    FakePlaybackService playback;
    VisualizerView view(monitor, playback, nullptr);
    view.setActive(true);
    view.update();
    CHECK(monitor.readers == 0);
    CHECK(monitor.reads == 0);
    view.setMode(QStringLiteral("waveform"));
    CHECK(monitor.readers == 1);
    view.update();
    CHECK(monitor.reads == 1);
    view.setActive(false);
    CHECK(monitor.readers == 0);
    view.update();
    CHECK(monitor.reads == 1);
    view.setActive(true);
    view.setMode(QStringLiteral("spectrum"));
    CHECK(monitor.readers == 1);
    view.shutdown();
    CHECK(monitor.readers == 0);
    view.update();
    CHECK(monitor.reads == 1); // shutdown 後不再讀
}

TEST_CASE("AC-23-2：暫停停住最後一格、停止清空") {
    FakeMonitor monitor;
    monitor.signal = [&](qint64 f) {
        return tone(f, monitor.rate);
    };
    FakePlaybackService playback;
    playback.reset(1, 0);
    playback.play();
    VisualizerView view(monitor, playback, nullptr);
    view.setMode(QStringLiteral("spectrum"));
    view.setActive(true);
    view.update();
    CHECK(view.state() == QStringLiteral("active"));
    const QList<qreal> last = view.spectrumLevels();
    CHECK_FALSE(allZero(last));

    playback.togglePause();
    monitor.state = OutputMonitorBlock::State::Stopped;
    view.update();
    CHECK(view.state() == QStringLiteral("paused"));
    CHECK(view.spectrumLevels() == last);

    playback.stop();
    view.update();
    CHECK(view.state() == QStringLiteral("stopped"));
    CHECK(allZero(view.spectrumLevels()));
}

TEST_CASE("AC-23-4：DSD 直通與轉換器輸出 DSD 回報 dsd、沒有資料") {
    for (const auto dsd :
         {OutputMonitorBlock::State::DsdPassthrough, OutputMonitorBlock::State::ConverterDsd}) {
        FakeMonitor monitor;
        monitor.signal = [&](qint64 f) {
            return tone(f, monitor.rate);
        };
        FakePlaybackService playback;
        VisualizerView view(monitor, playback, nullptr);
        view.setMode(QStringLiteral("waveform"));
        view.setActive(true);
        view.update();
        CHECK_FALSE(allZero(view.waveformPoints()));
        monitor.state = dsd;
        view.update();
        CHECK(view.state() == QStringLiteral("dsd"));
        CHECK(allZero(view.waveformPoints()));
    }
}

TEST_CASE("AC-23-2：跳轉、換曲（世代改變）時清空，不混入舊資料") {
    FakeMonitor monitor;
    monitor.signal = [&](qint64 f) {
        return tone(f, monitor.rate);
    };
    FakePlaybackService playback;
    VisualizerView view(monitor, playback, nullptr);
    view.setMode(QStringLiteral("spectrum"));
    view.setActive(true);
    view.update();
    CHECK_FALSE(allZero(view.spectrumLevels()));

    // 新世代剛開始讀不到：舊的那格清掉，畫面是空的
    monitor.generation = 2;
    monitor.state = OutputMonitorBlock::State::Unavailable;
    view.update();
    CHECK(view.state() == QStringLiteral("active"));
    CHECK(allZero(view.spectrumLevels()));

    // 新世代的第一格是靜音：不帶舊世代的回落
    monitor.generation = 3;
    monitor.state = OutputMonitorBlock::State::Ok;
    monitor.signal = [](qint64) {
        return 0.0f;
    };
    view.update();
    CHECK(allZero(view.spectrumLevels()));
}

TEST_CASE("AC-23-2：資料和播放位置的時間差 ≤ 100 毫秒") {
    // 播放位置 now 走到 onset 時開始有 1 kHz；每 10 毫秒一格，量頻譜與波形什麼時候看到
    for (const quint32 rate : {44100u, 192000u}) {
        FakeMonitor monitor;
        monitor.rate = rate;
        const qint64 onset = rate * 2;
        monitor.signal = [&](qint64 f) {
            return f < onset ? 0.0f : tone(f, rate);
        };
        FakePlaybackService playback;
        const int band = bandOf(1000.0);
        for (const auto* mode : {"spectrum", "waveform"}) {
            VisualizerView view(monitor, playback, nullptr);
            view.setMode(QString::fromLatin1(mode));
            view.setActive(true);
            double seenMs = -1;
            for (int step = -20; step <= 20; ++step) {
                monitor.now = onset + step * static_cast<qint64>(rate) / 100;
                view.update();
                const QList<qreal> points = view.waveformPoints();
                const bool seen = QString::fromLatin1(mode) == QStringLiteral("spectrum")
                                      ? view.spectrumLevels().at(band) >= 0.5
                                      : std::any_of(points.begin(), points.end(),
                                                    [](qreal v) { return std::abs(v) >= 0.4; });
                if (seen) {
                    seenMs = step * 10.0;
                    break;
                }
            }
            INFO("rate=" << rate << " mode=" << mode << " seen=" << seenMs);
            CHECK(seenMs >= 0.0);
            CHECK(seenMs <= 100.0);
        }
    }
}
