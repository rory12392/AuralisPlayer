// 跳轉時處理器的濾波歷史（AC-21-6，M-08 審查修正）：跳轉後處理器先空跑目標前一小段，
// 新位置的第一個樣本用的是新位置之前的訊號，不是跳轉前舊位置留下的歷史。
#include "engine_helpers.h"
#include "volume_probe.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using auralis::AudioFormat;
using auralis::core::CaptureBackend;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::cd;
using auralis::test::fastCapture;
using auralis::test::lsb;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::sampleAt;
using auralis::test::waitFinished;

namespace {

/// 延遲一個樣本框的處理器（out[n] = in[n−1]）：歷史就是上一個框，看得出跳轉後用的是哪裡的歷史。
class DelayFactory final : public auralis::IProcessorFactory {
public:
    QString name() const override { return QStringLiteral("延遲"); }
    std::unique_ptr<auralis::IProcessor> create() override { return std::make_unique<Delay>(); }

private:
    class Delay final : public auralis::IProcessor {
    public:
        void prepare(const AudioFormat& format) override {
            m_previous.assign(static_cast<std::size_t>(format.channels), 0.0);
        }
        bool isActive() const noexcept override { return true; }
        QString reason() const override { return QStringLiteral("延遲"); }
        void process(double* samples, qint64 frames, int channels) noexcept override {
            for (qint64 f = 0; f < frames; ++f) {
                for (int ch = 0; ch < channels; ++ch) {
                    const double current = samples[f * channels + ch];
                    samples[f * channels + ch] = m_previous[static_cast<std::size_t>(ch)];
                    m_previous[static_cast<std::size_t>(ch)] = current;
                }
            }
        }

    private:
        std::vector<double> m_previous;
    };
};

/// out 從第 at 框起的 frames 框和 pcm 從第 from 框起是否相同（容許抖動的 1 個最低位元）。
bool matches(const QByteArray& out, qint64 at, const QByteArray& pcm, qint64 from, qint64 frames) {
    const AudioFormat format = cd();
    if ((at + frames) * 4 > out.size() || (from + frames) * 4 > pcm.size()) {
        return false;
    }
    for (qint64 i = 0; i < frames * 2; ++i) {
        if (std::abs(sampleAt(out, format, at * 2 + i) - sampleAt(pcm, format, from * 2 + i)) >
            lsb(format)) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("AC-21-6：跳轉後處理器先空跑新位置之前的訊號，第一個樣本不帶舊位置的濾波歷史") {
    const QByteArray pcm = makeNoise(cd(), 44100 * 4, 71);
    ProcessorChainImpl chain;
    chain.add(std::make_shared<DelayFactory>(), 200);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), pcm), capture).hasValue());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    constexpr qint64 kTarget = 44100 * 2;
    REQUIRE(engine.seek(kTarget));
    REQUIRE(waitFinished(engine));
    const QByteArray out = capture.captured();
    // 延遲一框：新位置的資料（目標起）在輸出裡晚一框出現
    qint64 found = -1;
    for (qint64 p = 1; (p + 64) * 4 <= out.size() && found < 0; ++p) {
        if (matches(out, p, pcm, kTarget, 64)) {
            found = p;
        }
    }
    REQUIRE(found >= 1);
    CHECK(matches(out, found, pcm, kTarget, 44100 * 2 - 1));
    // 新位置的第一個輸出框是處理器的歷史：目標的前一框，不是跳轉前最後處理的那一框
    CHECK(matches(out, found - 1, pcm, kTarget - 1, 1));
}
