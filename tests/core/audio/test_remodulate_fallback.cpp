// DSD 重新調變開不了裝置時（US-31，T-261）：哪些錯誤改回直通、哪些直接回報。
// 格式不支援時的日誌與接續在 test_remodulate_switch.cpp。
#include "remodulate_fixture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstring>
#include <mutex>

using namespace auralis::test;
using auralis::AudioFormat;
using auralis::OutputErrorKind;
using State = auralis::RateConversionStatus::State;

namespace {

const AudioFormat kDsd64 = dsdOutputFormat(2822400);
const AudioFormat kDsd256 = dsdOutputFormat(11289600);

std::mutex g_logMutex;
QStringList g_warnings;

void collectWarning(QtMsgType type, const QMessageLogContext& context, const QString& message) {
    if (type == QtWarningMsg && context.category &&
        std::strcmp(context.category, "auralis.engine") == 0) {
        const std::lock_guard lock(g_logMutex);
        g_warnings.append(message);
    }
}

/// 活著的時候收集引擎的警告。
struct WarningCapture {
    WarningCapture() {
        {
            const std::lock_guard lock(g_logMutex);
            g_warnings.clear();
        }
        previous = qInstallMessageHandler(collectWarning);
    }
    ~WarningCapture() { qInstallMessageHandler(previous); }
    WarningCapture(const WarningCapture&) = delete;
    WarningCapture& operator=(const WarningCapture&) = delete;

    QStringList warnings() const {
        const std::lock_guard lock(g_logMutex);
        return g_warnings;
    }
    QtMessageHandler previous = nullptr;
};

} // namespace

TEST_CASE("AC-31-1：驅動用「其他」錯誤回報開不了調變後的格式時，也改回直通並寫一行日誌") {
    // 開了才知道能力的裝置先以直通開過一次，再試調變後的格式
    const bool capsOnlyWhenOpen = GENERATE(false, true);
    CAPTURE(capsOnlyWhenOpen);
    RemodulateRig rig;
    rig.backend.capsOnlyWhenOpen = capsOnlyWhenOpen;
    rig.backend.rejectDsdRate = kDsd256.dsdRate;
    rig.backend.rejectKind = OutputErrorKind::Other;
    const QByteArray dsd = randomDsdBytes(8820, 31);
    const WarningCapture log;
    const auto status = rig.play(kDsd64, dsd);
    REQUIRE(status.hasValue());
    CHECK(status.value().outputFormat == kDsd64);
    CHECK(status.value().rate.state == State::Dsd);
    CHECK(status.value().bitPerfect);
    REQUIRE(waitFinished(*rig.engine));
    const std::vector<AudioFormat> expected =
        capsOnlyWhenOpen ? std::vector<AudioFormat>{kDsd64, kDsd256, kDsd64}
                         : std::vector<AudioFormat>{kDsd256, kDsd64};
    CHECK(rig.backend.opened == expected);
    CHECK(rig.sessions().back().data.left(dsd.size()) == dsd);
    const QStringList warnings = log.warnings();
    REQUIRE(warnings.size() == 1);
    CHECK(warnings.front().contains(QStringLiteral("改回直通")));
}

TEST_CASE("AC-31-1：裝置被佔用或被拔除時不換格式重試，照原本的種類回報") {
    const auto kind = GENERATE(OutputErrorKind::DeviceBusy, OutputErrorKind::DeviceLost);
    CAPTURE(static_cast<int>(kind));
    RemodulateRig rig;
    rig.backend.rejectDsdRate = kDsd256.dsdRate;
    rig.backend.rejectKind = kind;
    const auto status = rig.play(kDsd64, randomDsdBytes(100, 32));
    REQUIRE_FALSE(status.hasValue());
    CHECK(status.error().message == QStringLiteral("裝置不收這個 DSD 速率"));
    CHECK(rig.backend.lastErrorKind() == kind);
    CHECK(rig.backend.opened == std::vector<AudioFormat>{kDsd256});
}

TEST_CASE("AC-31-1：直通也開不了時，回報的是直通那一次的錯誤") {
    RemodulateRig rig;
    rig.backend.rejectDsdRate = kDsd256.dsdRate;
    rig.backend.rejectKind = OutputErrorKind::Other;
    rig.backend.rejectSourceRate = kDsd64.dsdRate;
    const auto status = rig.play(kDsd64, randomDsdBytes(100, 33));
    REQUIRE_FALSE(status.hasValue());
    CHECK(status.error().message == QStringLiteral("裝置不收來源的 DSD 速率"));
    CHECK(rig.backend.lastErrorKind() == OutputErrorKind::FormatNotSupported);
    CHECK(rig.backend.opened == std::vector<AudioFormat>{kDsd256, kDsd64});
}
