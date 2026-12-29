#include "command_line.h"

#include "library/open_paths.h"
#include "soak.h"

#include <QCommandLineParser>
#include <QDir>
#include <QRegularExpression>

namespace auralis::app {

namespace {

/// --size 1600x900 → QSize；格式不對時回傳無效的 QSize。
QSize parseSize(const QString& text) {
    static const QRegularExpression pattern(QStringLiteral("^(\\d+)x(\\d+)$"));
    const auto match = pattern.match(text);
    return match.hasMatch() ? QSize(match.captured(1).toInt(), match.captured(2).toInt()) : QSize();
}

Error invalid(const QString& message) {
    return Error{message, 0, QStringLiteral("parseCommandLine")};
}

#ifdef AURALIS_DEV_UI
/// --bench-smoothness 與搭配它的選項。
struct SmoothnessArguments {
    const QCommandLineOption bench{
        QStringLiteral("bench-smoothness"),
        QStringLiteral("搭配 --self-check：把資料夾加進音樂庫，掃描完量介面的流暢度（掉幀低於 1%、"
                       "按鍵與指令面板 100 毫秒內）；要量哪一部分用 --bench-part"),
        QStringLiteral("資料夾")};
    const QCommandLineOption part{QStringLiteral("bench-part"),
                                  QStringLiteral("搭配 --bench-smoothness：") +
                                      smoothnessParts().join(QStringLiteral("、")),
                                  QStringLiteral("部分"), QStringLiteral("scroll")};
    const QCommandLineOption play{
        QStringLiteral("bench-play"),
        QStringLiteral("搭配 --bench-smoothness：量的時候用 Capture 後端播放這個資料夾的檔案，"
                       "並回報欠載次數"),
        QStringLiteral("資料夾")};
    const QCommandLineOption speed{
        QStringLiteral("bench-speed"), QStringLiteral("搭配 --bench-smoothness：每秒捲動的像素"),
        QStringLiteral("像素"), QString::number(SmoothnessOptions::kDefaultSpeed)};

    QList<QCommandLineOption> all() const { return {bench, part, play, speed}; }

    /// 檢查並寫進 line.gui；要在 --self-check、--soak、--bench-albumwall 讀完之後呼叫。
    /// 不對時回傳給使用者看的原因，沒問題（或沒有用到）時是空的。
    QString read(const QCommandLineParser& parser, const QSize& size, CommandLine& line) const {
        if (!parser.isSet(bench)) {
            return parser.isSet(part) || parser.isSet(play) || parser.isSet(speed)
                       ? QStringLiteral("--bench-part、--bench-play、--bench-speed 要搭配 "
                                        "--bench-smoothness <資料夾>")
                       : QString();
        }
        GuiOptions& gui = line.gui;
        if (!line.selfCheck || line.soakSeconds > 0 || !gui.benchAlbumWall.isEmpty()) {
            return QStringLiteral("--bench-smoothness 要搭配 --self-check，不能和 --soak、"
                                  "--bench-albumwall 同時用");
        }
        const auto folder = [&parser](const QCommandLineOption& option) {
            return QDir::toNativeSeparators(QDir(parser.value(option)).absolutePath());
        };
        gui.smoothness.library = folder(bench);
        gui.smoothness.part = parser.value(part);
        if (!smoothnessParts().contains(gui.smoothness.part)) {
            return QStringLiteral("--bench-part 只能是 ") +
                   smoothnessParts().join(QStringLiteral("、"));
        }
        if (parser.isSet(play)) {
            gui.smoothness.play = folder(play);
        }
        gui.smoothness.speed = parser.value(speed).toInt();
        if (gui.smoothness.speed <= 0) {
            return QStringLiteral("--bench-speed 要是大於 0 的整數");
        }
        if (!size.isValid()) {
            return QStringLiteral("--bench-smoothness 的 --size 要像 1600x900");
        }
        gui.size = size;
        gui.page = QStringLiteral("library/albums");
        return {};
    }
};
#endif

#ifdef AURALIS_DEV_BUILD
/// --bench-playback（AC-32-7）；輸出檔、資料夾與 --fullscreen 沿用主程式的選項。
struct PlaybackBenchArguments {
    const QCommandLineOption bench{
        QStringLiteral("bench-playback"),
        QStringLiteral(
            "照設定檔的輸出與低干擾設定播放一個檔案這麼多秒，把欠載、緩衝、CPU 與重畫次數"
            "寫進 --out <json> 後結束（必須搭配 --data-dir；會用設定檔選的輸出裝置）"),
        QStringLiteral("秒")};

    /// 檢查並寫進 line.gui（播放的檔案從 paths 移過去）；其他選項都讀完之後呼叫。
    /// 不對時回傳給使用者看的原因，沒問題（或沒有用到）時是空的。
    QString read(const QCommandLineParser& parser, const QString& out, bool fullscreen,
                 const QString& workingDir, CommandLine& line) const {
        if (!parser.isSet(bench)) {
            return {};
        }
        GuiOptions& gui = line.gui;
        const int seconds = parser.value(bench).toInt();
        if (seconds <= 0 || line.dataDir.isEmpty() || out.isEmpty() || gui.paths.size() != 1) {
            return QStringLiteral("--bench-playback 要是大於 0 的秒數，搭配 --data-dir <資料夾>、"
                                  "--out <json> 與剛好一個音樂檔");
        }
        if (line.selfCheck || line.render || !gui.screenshotPage.isEmpty()) {
            return QStringLiteral(
                "--bench-playback 不能和 --self-check、--screenshot、--render 同時用");
        }
        gui.playbackBench = {seconds, gui.paths.takeFirst(),
                             core::absoluteUserPath(out, workingDir), fullscreen};
        return {};
    }
};
#endif

} // namespace

bool CommandLine::oneShot() const {
#ifdef AURALIS_DEV_BUILD
    if (render || gui.playbackBench.seconds > 0) {
        return true;
    }
#endif
    return selfCheck || !gui.screenshotPage.isEmpty();
}

bool CommandLine::followsPlayback() const {
#ifdef AURALIS_DEV_BUILD
    if (gui.playbackBench.seconds > 0) {
        return true;
    }
#endif
    return !oneShot();
}

Result<CommandLine> parseCommandLine(const QStringList& arguments, const QString& workingDir) {
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("AuralisPlayer 音樂播放器"));
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption dataDirOption(QStringLiteral("data-dir"),
                                           QStringLiteral("設定、資料庫與日誌的資料夾"),
                                           QStringLiteral("資料夾"));
    const QCommandLineOption selfCheckOption(
        QStringLiteral("self-check"),
        QStringLiteral("自我檢查：啟動核心與模組後輸出 JSON 並結束（必須搭配 --data-dir）"));
    const QCommandLineOption probeOutputOption(
        QStringLiteral("probe-output"),
        QStringLiteral("搭配 --self-check：列出輸出裝置與獨占支援的格式（會短暫開啟每個 ASIO "
                       "驅動，不播放；執行前先關掉用 ASIO 播放的程式）"));
    const QCommandLineOption soakOption(
        QStringLiteral("soak"),
        QStringLiteral("搭配 --self-check：用 Capture 後端連續播放測試訊號這麼多秒，回報欠載次數"),
        QStringLiteral("秒"));
    const QCommandLineOption soakDsdOption(
        QStringLiteral("soak-dsd"),
        QStringLiteral("搭配 --soak：測試訊號加入 DSD64 曲目和 PCM 交替，經進階輸出模組註冊的 DSD "
                       "包裝器播放（沒有註冊時略過，寫在結果的 dsd）"));
    const QCommandLineOption soakFullscreenOption(
        QStringLiteral("fullscreen"),
        QStringLiteral(
            "搭配 --soak：soak 期間開著主視窗的全螢幕頁（AC-17-5，沒有全螢幕頁時列進 errors）"));
    const QCommandLineOption benchAlbumWallOption(
        QStringLiteral("bench-albumwall"),
        QStringLiteral(
            "搭配 --self-check（AURALIS_DEV_UI=ON 的建置）：把資料夾加進音樂庫，開 library/albums "
            "封面牆捲到底再回頂，量平均與最低 fps（門檻 50）"),
        QStringLiteral("資料夾"));
    const QCommandLineOption pageOption(QStringLiteral("page"),
                                        QStringLiteral("啟動後開啟的頁面（頁面 id）"),
                                        QStringLiteral("頁面"));
    const QCommandLineOption screenshotOption(
        QStringLiteral("screenshot"), QStringLiteral("截這個頁面後結束（shell 是主視窗本身）"),
        QStringLiteral("頁面"));
    const QCommandLineOption sizeOption(QStringLiteral("size"),
                                        QStringLiteral("截圖的視窗大小，例：1600x900"),
                                        QStringLiteral("寬x高"), QStringLiteral("1600x900"));
    const QCommandLineOption themeOption(
        QStringLiteral("theme"), QStringLiteral("這次執行的主題：void 或 paper（不存設定）"),
        QStringLiteral("主題"));
    const QCommandLineOption outOption(QStringLiteral("out"), QStringLiteral("截圖的輸出檔"),
                                       QStringLiteral("檔案"));
    parser.addOptions({dataDirOption, selfCheckOption, probeOutputOption, soakOption, soakDsdOption,
                       soakFullscreenOption, benchAlbumWallOption, pageOption, screenshotOption,
                       sizeOption, themeOption, outOption});
#ifdef AURALIS_DEV_UI
    // 介面流暢度量測（AC-37-8）只有開發建置有
    const SmoothnessArguments smoothness;
    parser.addOptions(smoothness.all());
#endif
#ifdef AURALIS_DEV_BUILD
    // 離線算圖（AC-26-2）只有開發建置有；輸出檔沿用 --out
    const OfflineRenderOptions renderOptions;
    renderOptions.addTo(parser);
    // 播放負載量測（AC-32-7）也是
    const PlaybackBenchArguments playbackBench;
    parser.addOption(playbackBench.bench);
#endif
    parser.addPositionalArgument(
        QStringLiteral("路徑"),
        QStringLiteral("加到佇列並開始播放的音樂檔或資料夾（資料夾含子資料夾，.cue 展開成各軌）"),
        QStringLiteral("[路徑…]"));
    parser.process(arguments);

    CommandLine line;
    line.dataDir = parser.value(dataDirOption);
    line.selfCheck = parser.isSet(selfCheckOption);
    line.probeOutput = parser.isSet(probeOutputOption);
    if (line.selfCheck && !parser.isSet(dataDirOption)) {
        return invalid(QStringLiteral("--self-check 必須明確指定 --data-dir <資料夾>"));
    }
    if (parser.isSet(soakOption)) {
        bool valid = false;
        line.soakSeconds = parser.value(soakOption).toInt(&valid);
        if (!line.selfCheck || !valid || line.soakSeconds < kMinSoakSeconds) {
            return invalid(
                QStringLiteral("--soak 要搭配 --self-check，秒數至少 %1").arg(kMinSoakSeconds));
        }
    }
    line.soakDsd = parser.isSet(soakDsdOption);
    if (line.soakDsd && line.soakSeconds == 0) {
        return invalid(QStringLiteral("--soak-dsd 要搭配 --soak <秒>"));
    }
    line.soakFullscreen = parser.isSet(soakFullscreenOption);
#ifdef AURALIS_DEV_BUILD
    if (parser.isSet(playbackBench.bench)) {
        line.soakFullscreen = false; // 這時 --fullscreen 是量測的，不是 --soak 的
    }
#endif
    if (line.soakFullscreen && (line.soakSeconds == 0 || parser.isSet(benchAlbumWallOption))) {
        return invalid(
            QStringLiteral("--fullscreen 要搭配 --soak <秒>，不能和 --bench-albumwall 同時用"));
    }
    GuiOptions& gui = line.gui;
    gui.page = parser.value(pageOption);
    if (parser.isSet(benchAlbumWallOption)) {
#ifdef AURALIS_DEV_UI
        if (!line.selfCheck) {
            return invalid(QStringLiteral("--bench-albumwall 要搭配 --self-check"));
        }
        gui.benchAlbumWall =
            QDir::toNativeSeparators(QDir(parser.value(benchAlbumWallOption)).absolutePath());
        gui.page = QStringLiteral("library/albums");
        gui.size = parseSize(parser.value(sizeOption));
#else
        return invalid(
            QStringLiteral("--bench-albumwall 只有 AURALIS_DEV_UI=ON 的建置有（windows-debug）"));
#endif
    }
#ifdef AURALIS_DEV_UI
    const QString problem = smoothness.read(parser, parseSize(parser.value(sizeOption)), line);
    if (!problem.isEmpty()) {
        return invalid(problem);
    }
#endif
    if (parser.isSet(screenshotOption)) {
        gui.screenshotPage = parser.value(screenshotOption);
        gui.size = parseSize(parser.value(sizeOption));
        gui.outPath = parser.value(outOption);
        if (!gui.size.isValid() || gui.outPath.isEmpty()) {
            return invalid(QStringLiteral("--screenshot 需要 --out <檔案>，--size 要像 1600x900"));
        }
    }
    if (parser.isSet(themeOption)) {
        gui.theme = parser.value(themeOption);
        if (gui.theme != QLatin1String("void") && gui.theme != QLatin1String("paper")) {
            return invalid(QStringLiteral("--theme 只能是 void 或 paper"));
        }
    }
    // 命令列的檔案與資料夾（AC-11-5）：選項與選項的值已由 parser 拿掉，剩下的才是路徑。
    // 相對路徑以這裡的目前資料夾為準（交給另一個執行個體時，它的目前資料夾不同）
    for (const QString& argument : parser.positionalArguments()) {
        gui.paths.append(core::absoluteUserPath(argument, workingDir));
    }

#ifdef AURALIS_DEV_BUILD
    if (renderOptions.requested(parser)) {
        const auto request = renderOptions.read(parser, parser.value(outOption), workingDir);
        if (!request) {
            return request.error();
        }
        if (line.selfCheck || !gui.screenshotPage.isEmpty() || !gui.paths.isEmpty()) {
            return invalid(
                QStringLiteral("--render 不能和 --self-check、--screenshot 或要播放的路徑同時用"));
        }
        line.render = request.value();
    }
    const QString benchProblem = playbackBench.read(
        parser, parser.value(outOption), parser.isSet(soakFullscreenOption), workingDir, line);
    if (!benchProblem.isEmpty()) {
        return invalid(benchProblem);
    }
#endif
    return line;
}

} // namespace auralis::app
