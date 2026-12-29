// 波形輪廓的量測（T-235）：平常不跑（隱藏標籤 [.measure]），要量的時候直接執行
//   auralis_core_tests "[waveform-measure]"
// 4 分鐘的 FLAC 44.1/16、96/24、DSD128 各花多久、用多少 CPU 與記憶體，以及用 Capture 後端（不開
// 實體裝置）以實際速度播放時一直分析會不會造成欠載。
#include "library_fixtures.h"
#include "soak.h"
#include "waveform_fixtures.h"

#include "audio/source_registry_impl.h"
#include "waveform/waveform_analyzer.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>

#include <windows.h>

#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>

using namespace auralis;
using namespace auralis::core;
using namespace auralis::test;

namespace {

constexpr int kSeconds = 240;

/// 像音樂的訊號：幾個慢慢起伏的正弦加一點雜訊（純雜訊或靜音的 FLAC 解碼特別快，不能代表音樂）。
QByteArray musicPcm(const AudioFormat& format) {
    const qint64 frames = qint64(format.rate) * kSeconds;
    QByteArray pcm(frames * format.bytesPerFrame(), Qt::Uninitialized);
    char* out = pcm.data();
    std::minstd_rand random(5);
    for (qint64 i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / format.rate;
        const double level = 0.3 + 0.25 * std::sin(t * 0.7) * std::sin(t * 0.11);
        for (int channel = 0; channel < format.channels; ++channel) {
            const double noise = static_cast<double>(random()) / std::minstd_rand::max() - 0.5;
            const double value = level * (0.6 * std::sin(t * 1382.0 + channel) +
                                          0.3 * std::sin(t * 5278.0) + 0.02 * noise);
            if (format.container == 16) {
                const auto sample = static_cast<qint16>(std::lround(value * 32767.0));
                std::memcpy(out, &sample, sizeof(sample));
            } else {
                const auto sample =
                    static_cast<qint32>(static_cast<quint32>(std::lround(value * 8388607.0)) << 8);
                std::memcpy(out, &sample, sizeof(sample));
            }
            out += format.container / 8;
        }
    }
    return pcm;
}

double cpuSeconds() {
    FILETIME created, exited, kernel, user;
    GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user);
    const auto seconds = [](const FILETIME& time) {
        return static_cast<double>((quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime) / 1e7;
    };
    return seconds(kernel) + seconds(user);
}

double privateMb() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                         sizeof(counters));
    return static_cast<double>(counters.PrivateUsage) / 1048576.0;
}

void measure(const char* label, const QString& path) {
    SourceRegistryImpl sources;
    sources.add(dsdFactory());
    const double memoryBefore = privateMb();
    double memoryPeak = memoryBefore;
    const double cpuBefore = cpuSeconds();
    const auto start = std::chrono::steady_clock::now();
    const auto source = sources.openTrack({path, 0});
    REQUIRE(source.hasValue());
    const auto peaks = analyzeWaveform(*source.value(), [&memoryPeak] {
        memoryPeak = std::max(memoryPeak, privateMb());
        return false;
    });
    REQUIRE(peaks.hasValue());
    const double wall =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%s: %.0f MB, %.2f s wall, %.2f s CPU, +%.1f MB memory\n", label,
                static_cast<double>(QFile(path).size()) / 1048576.0, wall, cpuSeconds() - cpuBefore,
                memoryPeak - memoryBefore);
    std::fflush(stdout);
}

} // namespace

TEST_CASE("量測：4 分鐘的檔案分析多久、播放中分析的欠載", "[.measure][waveform-measure]") {
    const QString dir = freshTestDir(QStringLiteral("t-235-measure"));
    const QString cdFile = dir + QStringLiteral("\\cd.flac");
    const QString hires = dir + QStringLiteral("\\hires.flac");
    const QString dsd = dir + QStringLiteral("\\dsd128.dsf");
    writeSegmentsFlac(cdFile, pcmFormat(44100, 16), musicPcm(pcmFormat(44100, 16)));
    writeSegmentsFlac(hires, pcmFormat(96000, 24), musicPcm(pcmFormat(96000, 24)));
    writeDsdSegments(dsd, 2, {{kSeconds / 2.0, 0x69}, {kSeconds / 2.0, 0x5D}});

    measure("FLAC 44.1/16", cdFile);
    measure("FLAC 96/24", hires);
    measure("DSD128", dsd);

    for (const bool analyzing : {false, true}) {
        std::atomic_bool stop = false;
        std::atomic<int> rounds = 0;
        std::thread worker([&] {
            SourceRegistryImpl sources;
            sources.add(dsdFactory());
            while (analyzing && !stop) {
                for (const QString& path : {cdFile, hires, dsd}) {
                    const auto source = sources.openTrack({path, 0});
                    if (source &&
                        analyzeWaveform(*source.value(), [&stop] { return stop.load(); })) {
                        ++rounds;
                    }
                }
            }
        });
        const app::SoakResult result = app::runSoak(60);
        stop = true;
        worker.join();
        std::printf("soak 60 s, analyzing=%d: %lld underruns, %lld jumps, %d analyses, error=%s\n",
                    analyzing ? 1 : 0, static_cast<long long>(result.underruns),
                    static_cast<long long>(result.pcmJumps), rounds.load(),
                    result.error.toUtf8().constData());
        std::fflush(stdout);
        CHECK(result.error.isEmpty());
        CHECK(result.underruns == 0);
    }
    for (const QString& path : {cdFile, hires, dsd}) {
        QFile::remove(path);
    }
}
