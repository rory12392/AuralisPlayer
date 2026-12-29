// DSD 重新調變的線（US-32、US-31）：DsdToPcm 由模組註冊，播放服務交給引擎；
// 沒有開重新調變時引擎不使用它，DSD 的三種輸出逐位元不變。
#include "output_fixture.h"

#include "../audio/dop_test_sink.h"
#include "../audio/fake_dsd_converter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace {

/// 被用到就記下來。
class CountingDsdToPcm final : public auralis::DsdToPcm {
public:
    auralis::Result<bool> open(const auralis::DsdFormat&, quint32) override {
        ++calls;
        return true;
    }
    qint64 maxOutputFrames(qint64 dsdFrames) const noexcept override {
        ++calls;
        return dsdFrames;
    }
    qint64 convert(const std::byte*, qint64, double*) noexcept override {
        ++calls;
        return 0;
    }
    mutable std::atomic<int> calls{0};
};

enum class Path { Dop, Native, ToPcm };

std::shared_ptr<auralis::DsdSink> sinkFor(Path path) {
    switch (path) {
    case Path::Dop:
        return std::make_shared<auralis::test::StatelessDopSink>();
    case Path::Native:
        return std::make_shared<auralis::test::PassthroughDsdSink>();
    case Path::ToPcm:
        break;
    }
    return std::make_shared<auralis::test::ToPcmDsdSink>();
}

QByteArray playDsd(Path path, const std::shared_ptr<auralis::DsdToPcm>& converter) {
    Fixture f;
    AudioFormat format;
    format.dsdRate = 2822400;
    format.bits = 1;
    format.container = 32;
    format.channels = 2;
    const TrackRef track{QStringLiteral("d.mem"), 0};
    f.sourceFactory->tracks[track.path] = {format, makeNoise(cd(), 2 * 88200, 5)}; // 1 秒
    f.outputs.setDsdSink(sinkFor(path));
    const long before = converter.use_count();
    f.outputs.setDsdToPcm(converter);
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    f.service.playFrom({track}, 0);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    if (converter) {
        CHECK(converter.use_count() == before + 2); // 註冊表，與引擎存著的
    }
    return f.factory->last->capture().captured();
}

} // namespace

TEST_CASE("AC-32-1（AC-31-1 的掛點）：沒有人註冊時 DsdToPcm 是空的，註冊後拿得到、可以取消") {
    OutputRegistryImpl registry(false);
    CHECK(registry.dsdToPcm() == nullptr);
    auto converter = std::make_shared<CountingDsdToPcm>();
    static_cast<auralis::OutputRegistry&>(registry).setDsdToPcm(converter);
    CHECK(registry.dsdToPcm() == converter);
    registry.setDsdToPcm(nullptr);
    CHECK(registry.dsdToPcm() == nullptr);
}

TEST_CASE("AC-32-1（AC-31-1 的掛點）：沒開重新調變時引擎不用它，三種 DSD 輸出逐位元不變") {
    const Path path = GENERATE(Path::Dop, Path::Native, Path::ToPcm);
    CAPTURE(static_cast<int>(path));
    const QByteArray without = playDsd(path, nullptr);
    auto converter = std::make_shared<CountingDsdToPcm>();
    const QByteArray with = playDsd(path, converter);
    CHECK(converter->calls == 0);
    // 曲尾補的靜音長度看停止的時機，只比共同的部分
    const qsizetype common = std::min(without.size(), with.size());
    REQUIRE(common > 0);
    CHECK(with.left(common) == without.left(common));
}
