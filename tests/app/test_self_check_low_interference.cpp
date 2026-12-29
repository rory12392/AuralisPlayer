// --self-check 的 lowInterference（AC-32-4）：三項的設定、實際生效、目前狀態與當場試的結果；
// 系統呼叫失敗時寫原因，但不算自我檢查的錯誤（結束碼看 errors）。真的主程式由
// check_self_check_low_interference.py 跑。
#include "../core/platform/fake_power_api.h"
#include "self_check.h"
#include "test_qt_app.h"

#include <catch2/catch_test_macros.hpp>

#include <QJsonDocument>
#include <QTemporaryDir>

using auralis::core::LowInterferenceSettings;
using auralis::core::PlaybackSystemGuard;
using auralis::test::FakePowerApi;
using auralis::test::FakeSystem;

namespace {

QJsonObject item(bool setting, bool effective, bool works, const QString& error = {}) {
    return {{QStringLiteral("setting"), setting},
            {QStringLiteral("effective"), effective},
            {QStringLiteral("active"), false},
            {QStringLiteral("works"), works},
            {QStringLiteral("error"), error}};
}

} // namespace

TEST_CASE("AC-32-4：自我檢查列出三項的設定與狀態，失敗寫原因但不進 errors") {
    auralis::test::ensureQtApp("auralis_core_tests");
    QTemporaryDir dir(QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/self-low-XXXXXX"));
    REQUIRE(dir.isValid());
    LowInterferenceSettings settings(dir.filePath(QStringLiteral("settings.ini")));
    FakeSystem system;
    PlaybackSystemGuard guard(std::make_unique<FakePowerApi>(system));

    QJsonObject expected{{QStringLiteral("mode"), false},
                         {QStringLiteral("powerThrottlingOff"), item(true, true, true)},
                         {QStringLiteral("preventSleep"), item(true, true, true)},
                         {QStringLiteral("raisePriority"), item(false, false, true)}};
    CHECK(auralis::app::lowInterferenceJson(settings, guard) == expected);
    CHECK(system.pristine());

    settings.setMode(true);
    system.failPriority = true;
    auralis::app::SelfCheckReport report;
    report.lowInterference = auralis::app::lowInterferenceJson(settings, guard);
    const QJsonObject root = QJsonDocument::fromJson(auralis::app::toJson(report)).object();
    const QJsonObject low = root.value(QStringLiteral("lowInterference")).toObject();
    const QJsonObject priority = low.value(QStringLiteral("raisePriority")).toObject();
    const QString error = priority.value(QStringLiteral("error")).toString();
    CHECK(error.startsWith(QStringLiteral("SetPriorityClass")));
    CHECK(priority == item(false, true, false, error));
    CHECK(low.value(QStringLiteral("mode")).toBool());
    CHECK(low.value(QStringLiteral("preventSleep")).toObject() == item(true, true, true));
    CHECK(root.value(QStringLiteral("errors")).toArray().isEmpty());
}
