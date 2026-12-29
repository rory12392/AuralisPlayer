// 離線算圖的輸出位置限制（US-26 AC-26-2，T-147）：只准在資料夾或研究資料夾底下；
// 外面、.. 跳出、音樂資料夾、輸入檔本身、連結（junction、符號連結）、網路與裝置路徑、
// 已存在（沒有 --overwrite）一律拒絕，而且被拒時不建立任何東西。
#include "library_fixtures.h"
#include "offline_paths.h"

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <filesystem>
#include <system_error>

using auralis::app::checkRenderOutput;
using auralis::app::RenderOutputRules;
using auralis::test::LinkDir;
using auralis::test::makeJunction;
using auralis::test::makeSymlink;

namespace {

/// 案例資料夾的名稱；先把 LinkDir 用的共用上層建好。上層還不存在、別的測試行程剛好先建好它時，
/// QDir::mkpath 會失敗（Windows 錯誤碼 183）；create_directories 把已存在當成成功。
QString caseName(const char* name) {
    const std::filesystem::path parent =
        (QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/t-09")).toStdWString();
    std::error_code error;
    std::filesystem::create_directories(parent, error);
    INFO("建不了 t-09，Windows 錯誤碼 " << error.value());
    REQUIRE_FALSE(error);
    return QStringLiteral("t-147-paths-") + QLatin1String(name);
}

/// name 每個案例不同：ctest 平行跑時各自一個資料夾，不會互相清掉。
struct Layout {
    LinkDir base;
    QString data = base.path + QStringLiteral("\\app");
    QString research = base.path + QStringLiteral("\\research");
    QString outside = base.path + QStringLiteral("\\outside");

    explicit Layout(const char* name) : base(caseName(name)) {
        QDir().mkpath(data);
        QDir().mkpath(research);
        QDir().mkpath(outside);
    }
    RenderOutputRules rules() const {
        RenderOutputRules rules;
        rules.allowedRoots = {data, research};
        return rules;
    }
};

void touch(const QString& path) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write("x");
}

bool isEmptyDir(const QString& path) {
    return QDir(path).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty();
}

} // namespace

TEST_CASE("AC-26-2：資料夾與研究資料夾底下可以輸出，還不存在的上層資料夾會建立") {
    const Layout layout("allowed");
    const auto inData =
        checkRenderOutput(QStringLiteral("renders\\a\\out.wav"), layout.data, layout.rules());
    REQUIRE(inData);
    CHECK(inData.value().compare(layout.data + QStringLiteral("\\renders\\a\\out.wav"),
                                 Qt::CaseInsensitive) == 0);
    CHECK(QFileInfo(layout.data + QStringLiteral("\\renders\\a")).isDir());
    const auto inResearch =
        checkRenderOutput(layout.research + QStringLiteral("/x/out.dsf"), {}, layout.rules());
    REQUIRE(inResearch);
    CHECK(QFileInfo(layout.research + QStringLiteral("\\x")).isDir());
}

TEST_CASE("AC-26-2：允許的資料夾外面、用 .. 跳出去的輸出位置拒絕，什麼都不建立") {
    const Layout layout("outside");
    const auto outside =
        checkRenderOutput(layout.outside + QStringLiteral("\\new\\out.wav"), {}, layout.rules());
    REQUIRE_FALSE(outside);
    CHECK(outside.error().message.contains(QStringLiteral("只能放在")));
    const auto escaped =
        checkRenderOutput(layout.data + QStringLiteral("\\renders\\..\\..\\outside\\new\\out.wav"),
                          {}, layout.rules());
    REQUIRE_FALSE(escaped);
    const auto relative =
        checkRenderOutput(QStringLiteral("..\\outside\\new\\out.wav"), layout.data, layout.rules());
    REQUIRE_FALSE(relative);
    // 名稱只是前綴相同的資料夾（app2）不算在 app 底下
    REQUIRE_FALSE(
        checkRenderOutput(layout.data + QStringLiteral("2\\out.wav"), {}, layout.rules()));
    CHECK(isEmptyDir(layout.outside));
    CHECK_FALSE(QFileInfo::exists(layout.data + QStringLiteral("2")));
}

TEST_CASE("AC-26-2：音樂資料夾底下拒絕，就算它在資料夾裡面") {
    const Layout layout("music");
    RenderOutputRules rules = layout.rules();
    const QString music = layout.data + QStringLiteral("\\音樂");
    QDir().mkpath(music);
    rules.forbiddenRoots = {music};
    const auto result = checkRenderOutput(music + QStringLiteral("\\專輯\\out.wav"), {}, rules);
    REQUIRE_FALSE(result);
    CHECK(result.error().message.contains(QStringLiteral("音樂資料夾")));
    CHECK(isEmptyDir(music));
}

TEST_CASE("AC-26-2：輸出不能是輸入檔本身；已存在的檔要 --overwrite") {
    const Layout layout("existing");
    const QString existing = layout.data + QStringLiteral("\\in.wav");
    touch(existing);
    RenderOutputRules rules = layout.rules();
    rules.input = existing;
    rules.overwrite = true;
    REQUIRE_FALSE(checkRenderOutput(existing, {}, rules));
    rules.input.clear();
    rules.overwrite = false;
    const auto refused = checkRenderOutput(existing, {}, rules);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.contains(QStringLiteral("--overwrite")));
    rules.overwrite = true;
    CHECK(checkRenderOutput(existing, {}, rules));
    // 已存在的是資料夾
    QDir().mkpath(layout.data + QStringLiteral("\\dir.wav"));
    REQUIRE_FALSE(checkRenderOutput(layout.data + QStringLiteral("\\dir.wav"), {}, rules));
}

TEST_CASE("AC-26-2：中間一層是指到外面的 junction 時拒絕，另一邊不建立任何東西") {
    const Layout layout("junction");
    makeJunction(layout.data + QStringLiteral("\\link"), layout.outside);
    const auto direct =
        checkRenderOutput(layout.data + QStringLiteral("\\link\\out.wav"), {}, layout.rules());
    REQUIRE_FALSE(direct);
    CHECK(direct.error().message.contains(QStringLiteral("junction")));
    const auto deeper =
        checkRenderOutput(layout.data + QStringLiteral("\\link\\new\\out.wav"), {}, layout.rules());
    REQUIRE_FALSE(deeper);
    CHECK(isEmptyDir(layout.outside));
}

TEST_CASE("AC-26-2：輸出檔本身是符號連結時拒絕（就算有 --overwrite）") {
    const Layout layout("symlink");
    const QString target = layout.outside + QStringLiteral("\\target.wav");
    touch(target);
    const QString link = layout.data + QStringLiteral("\\out.wav");
    if (!makeSymlink(link, target, false)) {
        SKIP("沒有建立符號連結的權限（開發人員模式或系統管理員）");
    }
    RenderOutputRules rules = layout.rules();
    rules.overwrite = true;
    const auto result = checkRenderOutput(link, {}, rules);
    REQUIRE_FALSE(result);
    CHECK(result.error().message.contains(QStringLiteral("符號連結")));
}

TEST_CASE("AC-26-2：網路路徑、裝置路徑、替代資料流、不是 .wav／.dsf 的副檔名拒絕") {
    Layout layout("names");
    RenderOutputRules rules = layout.rules();
    rules.allowedRoots << QStringLiteral("\\\\server\\share");
    REQUIRE_FALSE(checkRenderOutput(QStringLiteral("\\\\server\\share\\out.wav"), {}, rules));
    REQUIRE_FALSE(checkRenderOutput(
        QStringLiteral("\\\\.\\") + layout.data + QStringLiteral("\\out.wav"), {}, layout.rules()));
    REQUIRE_FALSE(checkRenderOutput(layout.data + QStringLiteral("\\a:b.wav"), {}, layout.rules()));
    REQUIRE_FALSE(
        checkRenderOutput(layout.data + QStringLiteral("\\out.flac"), {}, layout.rules()));
    REQUIRE_FALSE(
        checkRenderOutput(layout.data + QStringLiteral("\\out.wav:ads"), {}, layout.rules()));
    CHECK(isEmptyDir(layout.data));
}
