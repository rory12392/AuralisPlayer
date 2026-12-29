// 產生播放負載量測的測試檔（AC-32-7）：
//   auralis_playback_bench_signals <.localdata 底下的資料夾> <秒>
// flac96.flac（96 kHz／24 位元）與 dsd128.dsf，雙聲道、−60 dBFS 的正弦加很小的雜訊：
// 接到真的裝置也只是很小的聲音，而且整首都不是靜音（靜音壓縮後幾乎沒有資料，讀檔就不像真的曲目）。
// 整首連續產生，不是一小段重複：DSD 的一小段接不起來，接縫會有爆音。
#include "offline_file.h"

#include "core/audio/signal_writer.h"

#include <QCoreApplication>
#include <QDir>

#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace {

using auralis::AudioFormat;

constexpr double kLevel = 0.001; // −60 dBFS
constexpr double kPi = std::numbers::pi;

/// 可重現的均勻亂數，−1～1（xorshift）。
class Noise {
public:
    double next() {
        m_state ^= m_state << 13;
        m_state ^= m_state >> 7;
        m_state ^= m_state << 17;
        return static_cast<double>(static_cast<qint64>(m_state)) / 9223372036854775808.0;
    }

private:
    quint64 m_state = 0x9E3779B97F4A7C15ULL;
};

int fail(const QString& reason) {
    std::fprintf(stderr, "%s\n", reason.toUtf8().constData());
    return 1;
}

QString writeFlac(const QString& path, int seconds) {
    AudioFormat format;
    format.rate = 96000;
    format.bits = 24;
    format.container = 32;
    format.channels = 2;
    const qint64 frames = qint64{format.rate} * seconds;
    QByteArray pcm(frames * format.bytesPerFrame(), Qt::Uninitialized);
    auto* out = reinterpret_cast<qint32*>(pcm.data());
    Noise noise;
    for (qint64 i = 0; i < frames; ++i) {
        // 1 kHz：96 個樣本一個週期
        const double sine = std::sin(2 * kPi * static_cast<double>(i % 96) / 96);
        for (int channel = 0; channel < 2; ++channel) {
            const double value = kLevel * (sine + noise.next() * 0.1);
            *out++ = static_cast<qint32>(std::lround(value * 8388607.0)) * 256;
        }
    }
    return auralis::test::encodeFile(path, "flac", "flac", format, pcm);
}

QString writeDsd(const QString& path, int seconds) {
    constexpr int kPeriod = 5760; // 5,644,800 ÷ 5,760 ＝ 980 Hz
    AudioFormat format;
    format.dsdRate = 5644800;
    format.bits = 1;
    format.container = 32;
    format.channels = 2;
    std::array<double, kPeriod> sine{};
    for (int i = 0; i < kPeriod; ++i) {
        // DSD 的 0 dB 是調變深度 50%
        sine[static_cast<size_t>(i)] = 0.5 * kLevel * std::sin(2 * kPi * i / kPeriod);
    }
    auralis::app::RenderFileWriter writer(path);
    if (const auto begun = writer.begin(format); !begun) {
        return begun.error().message;
    }
    // 二階 ΔΣ 調變，兩個聲道相同；雜訊讓它不會停在固定的圖樣（聽得到的單音）
    Noise noise;
    double first = 0;
    double second = 0;
    double bit = 1;
    int phase = 0;
    std::array<std::array<quint8, 4>, 2 * 4096> block{};
    qint64 left = qint64{format.dsdRate} / 32 * seconds;
    while (left > 0) {
        const qint64 frames = qMin<qint64>(left, 4096);
        for (qint64 frame = 0; frame < frames; ++frame) {
            auto& word = block[static_cast<size_t>(frame * 2)];
            const double dither = noise.next() * 0.05;
            for (quint8& byte : word) {
                quint8 packed = 0;
                for (int i = 0; i < 8; ++i) {
                    first += sine[static_cast<size_t>(phase)] - bit;
                    second += first - bit;
                    bit = second + dither >= 0 ? 1.0 : -1.0;
                    packed = static_cast<quint8>((packed << 1) | (bit > 0 ? 1 : 0));
                    phase = phase + 1 == kPeriod ? 0 : phase + 1;
                }
                byte = packed;
            }
            block[static_cast<size_t>(frame * 2 + 1)] = word;
        }
        if (!writer.write(reinterpret_cast<const std::byte*>(block.data()), frames)) {
            return writer.error();
        }
        left -= frames;
    }
    const auto finished = writer.finish();
    return finished ? QString() : finished.error().message;
}

} // namespace

int main(int argc, char* argv[]) {
    const QCoreApplication app(argc, argv);
    const QStringList arguments = QCoreApplication::arguments();
    const int seconds = arguments.size() == 3 ? arguments[2].toInt() : 0;
    if (seconds <= 0) {
        return fail(QStringLiteral("用法：auralis_playback_bench_signals <資料夾> <秒>"));
    }
    const QString folder = QDir::cleanPath(QDir().absoluteFilePath(arguments[1]));
    if (!folder.contains(QStringLiteral("/.localdata/"), Qt::CaseInsensitive)) {
        return fail(QStringLiteral("資料夾要在 .localdata 底下：%1").arg(folder));
    }
    if (!QDir().mkpath(folder)) {
        return fail(QStringLiteral("建立不了資料夾：%1").arg(folder));
    }
    QString problem = writeFlac(folder + QStringLiteral("/flac96.flac"), seconds);
    if (problem.isEmpty()) {
        problem = writeDsd(folder + QStringLiteral("/dsd128.dsf"), seconds);
    }
    return problem.isEmpty() ? 0 : fail(problem);
}
