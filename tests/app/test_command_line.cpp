// 主程式的命令列（T-208）：哪些模式是一次性的（不能跳訊息框），以及選項組合不對時的訊息。
#include "command_line.h"

#include <catch2/catch_test_macros.hpp>

using auralis::app::CommandLine;
using auralis::app::parseCommandLine;

namespace {

auralis::Result<CommandLine> parse(const QStringList& options) {
    return parseCommandLine(QStringList{QStringLiteral("AuralisPlayer.exe")} + options,
                            QStringLiteral("D:/work"));
}

bool oneShot(const QStringList& options) {
    INFO(options.join(QLatin1Char(' ')).toStdString());
    const auto line = parse(options);
    REQUIRE(line.hasValue());
    return line.value().oneShot();
}

std::string errorOf(const QStringList& options) {
    INFO(options.join(QLatin1Char(' ')).toStdString());
    const auto line = parse(options);
    REQUIRE_FALSE(line.hasValue());
    return line.error().message.toStdString();
}

} // namespace

TEST_CASE("T-208：一般啟動要顯示啟動失敗的訊息框（不是一次性模式）") {
    CHECK_FALSE(oneShot({}));
    CHECK_FALSE(oneShot({"--data-dir", "D:/data"}));
    CHECK_FALSE(oneShot({"--page", "settings", "--theme", "paper"}));
    CHECK_FALSE(oneShot({"D:/a.flac"}));
}

TEST_CASE("T-208：自我檢查、長時間播放、封面牆量測、截圖、離線算圖都是一次性模式，不顯示訊息框") {
    const QStringList selfCheck{"--self-check", "--data-dir", "D:/data"};
    CHECK(oneShot(selfCheck));
    CHECK(oneShot(selfCheck + QStringList{"--probe-output"}));
    CHECK(oneShot(selfCheck + QStringList{"--soak", "5"}));
    CHECK(oneShot(selfCheck + QStringList{"--soak", "5", "--soak-dsd", "--fullscreen"}));
#ifdef AURALIS_DEV_UI
    CHECK(oneShot(selfCheck + QStringList{"--bench-albumwall", "D:/music"}));
#endif
    CHECK(oneShot({"--screenshot", "shell", "--out", "D:/shell.png"}));
    CHECK(oneShot({"--screenshot", "shell", "--out", "D:/shell.png", "D:/a.flac"}));
#ifdef AURALIS_DEV_BUILD
    CHECK(oneShot({"--render", "D:/a.wav", "--out", "D:/b.wav"}));
#endif
}

#ifdef AURALIS_DEV_BUILD
TEST_CASE("AC-32-7：--bench-playback 是一次性模式，但播放時照一般啟動套用低干擾的設定") {
    const QStringList bench{"--bench-playback", "20", "--data-dir", "D:/data", "--out", "r.json"};
    const auto line = parse(bench + QStringList{"D:/a.flac"});
    REQUIRE(line.hasValue());
    CHECK(line.value().oneShot());
    CHECK(line.value().followsPlayback());
    const auto& gui = line.value().gui;
    CHECK(gui.playbackBench.seconds == 20);
    CHECK(gui.playbackBench.file == QStringLiteral("D:\\a.flac"));
    CHECK(gui.playbackBench.out == QStringLiteral("D:\\work\\r.json"));
    CHECK_FALSE(gui.playbackBench.fullscreen);
    CHECK(gui.paths.isEmpty()); // 不走一般開檔播放的路徑

    const auto fullscreen = parse(bench + QStringList{"--fullscreen", "D:/a.flac"});
    REQUIRE(fullscreen.hasValue());
    CHECK(fullscreen.value().gui.playbackBench.fullscreen);
    CHECK_FALSE(fullscreen.value().soakFullscreen);

    const auto plain = parse({"D:/a.flac"});
    REQUIRE(plain.hasValue());
    CHECK(plain.value().followsPlayback());
    const auto selfCheck = parse({"--self-check", "--data-dir", "D:/data"});
    REQUIRE(selfCheck.hasValue());
    CHECK_FALSE(selfCheck.value().followsPlayback());

    const std::string usage = "--bench-playback 要是大於 0 的秒數，搭配 --data-dir <資料夾>、"
                              "--out <json> 與剛好一個音樂檔";
    CHECK(errorOf(bench) == usage);
    CHECK(errorOf(bench + QStringList{"D:/a.flac", "D:/b.flac"}) == usage);
    CHECK(errorOf({"--bench-playback", "0", "--data-dir", "D:/data", "--out", "r.json",
                   "D:/a.flac"}) == usage);
    CHECK(errorOf({"--bench-playback", "20", "--out", "r.json", "D:/a.flac"}) == usage);
    CHECK(errorOf({"--bench-playback", "20", "--data-dir", "D:/data", "D:/a.flac"}) == usage);
    CHECK(errorOf(bench + QStringList{"--self-check", "D:/a.flac"}) ==
          "--bench-playback 不能和 --self-check、--screenshot、--render 同時用");
}
#endif

#ifdef AURALIS_DEV_UI
TEST_CASE("AC-37-8：--bench-smoothness 的部分、播放資料夾、速度與視窗大小") {
    const QStringList bench{"--self-check", "--data-dir", "D:/data", "--bench-smoothness",
                            "D:/music"};
    CHECK(oneShot(bench));

    const auto defaults = parse(bench);
    REQUIRE(defaults.hasValue());
    const auto& gui = defaults.value().gui;
    CHECK(gui.smoothness.library == QStringLiteral("D:\\music"));
    CHECK(gui.smoothness.part == QStringLiteral("scroll"));
    CHECK(gui.smoothness.play.isEmpty());
    CHECK(gui.smoothness.speed == 6000);
    CHECK(gui.page == QStringLiteral("library/albums"));
    CHECK(gui.size == QSize(1600, 900));
    CHECK(gui.benchAlbumWall.isEmpty());

    const auto all = parse(bench + QStringList{"--bench-part", "keys", "--bench-play", "D:/play",
                                               "--bench-speed", "1500", "--size", "960x640"});
    REQUIRE(all.hasValue());
    CHECK(all.value().gui.smoothness.part == QStringLiteral("keys"));
    CHECK(all.value().gui.smoothness.play == QStringLiteral("D:\\play"));
    CHECK(all.value().gui.smoothness.speed == 1500);
    CHECK(all.value().gui.size == QSize(960, 640));

    CHECK(errorOf({"--bench-smoothness", "D:/music"}) ==
          "--bench-smoothness 要搭配 --self-check，不能和 --soak、--bench-albumwall 同時用");
    CHECK(errorOf(bench + QStringList{"--soak", "5"}) ==
          "--bench-smoothness 要搭配 --self-check，不能和 --soak、--bench-albumwall 同時用");
    CHECK(errorOf(bench + QStringList{"--bench-albumwall", "D:/music"}) ==
          "--bench-smoothness 要搭配 --self-check，不能和 --soak、--bench-albumwall 同時用");
    CHECK(errorOf(bench + QStringList{"--bench-part", "all"}) ==
          "--bench-part 只能是 scroll、keys、pages、palette、startup");
    CHECK(errorOf(bench + QStringList{"--bench-speed", "0"}) == "--bench-speed 要是大於 0 的整數");
    CHECK(errorOf(bench + QStringList{"--size", "big"}) ==
          "--bench-smoothness 的 --size 要像 1600x900");
    CHECK(errorOf({"--bench-part", "keys"}) ==
          "--bench-part、--bench-play、--bench-speed 要搭配 --bench-smoothness <資料夾>");
}
#endif

TEST_CASE("T-208：命令列拆檔後，選項的值與錯誤訊息不變") {
    const auto soak = parse({"--self-check", "--data-dir", "D:/data", "--soak", "7", "--soak-dsd"});
    REQUIRE(soak.hasValue());
    CHECK(soak.value().dataDir == QStringLiteral("D:/data"));
    CHECK(soak.value().soakSeconds == 7);
    CHECK(soak.value().soakDsd);
    CHECK_FALSE(soak.value().soakFullscreen);
    CHECK_FALSE(soak.value().probeOutput);

    const auto shot = parse({"--screenshot", "shell", "--size", "960x640", "--theme", "void",
                             "--out", "D:/s.png", "sub/a.flac"});
    REQUIRE(shot.hasValue());
    CHECK(shot.value().gui.screenshotPage == QStringLiteral("shell"));
    CHECK(shot.value().gui.size == QSize(960, 640));
    CHECK(shot.value().gui.theme == QStringLiteral("void"));
    CHECK(shot.value().gui.outPath == QStringLiteral("D:/s.png"));
    CHECK(shot.value().gui.paths == QStringList{QStringLiteral("D:\\work\\sub\\a.flac")});

    CHECK(errorOf({"--self-check"}) == "--self-check 必須明確指定 --data-dir <資料夾>");
    CHECK(errorOf({"--soak", "5"}) == "--soak 要搭配 --self-check，秒數至少 5");
    CHECK(errorOf({"--self-check", "--data-dir", "D:/data", "--soak", "4"}) ==
          "--soak 要搭配 --self-check，秒數至少 5");
    CHECK(errorOf({"--soak-dsd"}) == "--soak-dsd 要搭配 --soak <秒>");
    CHECK(errorOf({"--fullscreen"}) ==
          "--fullscreen 要搭配 --soak <秒>，不能和 --bench-albumwall 同時用");
#ifdef AURALIS_DEV_UI
    CHECK(errorOf({"--bench-albumwall", "D:/music"}) == "--bench-albumwall 要搭配 --self-check");
#endif
    CHECK(errorOf({"--screenshot", "shell"}) ==
          "--screenshot 需要 --out <檔案>，--size 要像 1600x900");
    CHECK(errorOf({"--screenshot", "shell", "--out", "D:/s.png", "--size", "big"}) ==
          "--screenshot 需要 --out <檔案>，--size 要像 1600x900");
    CHECK(errorOf({"--theme", "blue"}) == "--theme 只能是 void 或 paper");
#ifdef AURALIS_DEV_BUILD
    CHECK(errorOf({"--seconds", "1"}) ==
          "--seconds、--start、--overwrite 要搭配 --render <輸入檔>");
    CHECK(errorOf({"--render", "D:/a.wav", "--out", "D:/b.wav", "D:/c.flac"}) ==
          "--render 不能和 --self-check、--screenshot 或要播放的路徑同時用");
#endif
}
