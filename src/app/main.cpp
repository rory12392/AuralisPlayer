#include "command_line.h"
#include "gui.h"
#include "library/migrator.h"
#include "logging/logger.h"
#include "modules/core_services.h"
#include "modules/module_manager.h"
#include "platform/playback_system_guard.h"
#include "playback/playback_activity.h"
#include "plugins/plugin_manager.h"
#include "process_guard.h"
#include "self_check.h"
#include "settings/data_dir.h"
#include "settings/low_interference_settings.h"
#include "settings/ui_scale.h"
#include "shell/plugins_controller.h"
#include "single_instance.h"
#include "smoothness_stats.h"
#include "soak.h"
#include "startup_error.h"
#ifdef AURALIS_DEV_BUILD
#include "offline_render.h"
#endif

#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QLoggingCategory>
#include <QtPlugin>
#include <QtQml/qqmlextensionplugin.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <optional>

Q_LOGGING_CATEGORY(lcApp, "auralis.app")

// 主視窗的 QML 模組是靜態函式庫
Q_IMPORT_QML_PLUGIN(Auralis_UiPlugin)

namespace {

void printTo(FILE* stream, const QByteArray& text) {
    std::fwrite(text.constData(), 1, static_cast<size_t>(text.size()), stream);
    std::fflush(stream);
}

} // namespace

int main(int argc, char* argv[]) {
    const auto dllSearchError = auralis::app::restrictDllSearch();
    QElapsedTimer sinceStart;
    sinceStart.start();
    // 介面縮放（AC-19-4）要在建立 QGuiApplication 之前決定。資料夾照同樣的規則先決定
    // （開發版沒指定資料夾時這裡不讀設定，下面照舊拒絕啟動）
    {
        const auto earlyDataDir =
            auralis::core::resolveDataDir(auralis::core::dataDirInputsBeforeApp());
        auralis::core::applyUiScaleBeforeApp(
            earlyDataDir ? earlyDataDir.value() + QStringLiteral("/settings.ini") : QString());
    }
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("AuralisPlayer"));
    QGuiApplication::setApplicationVersion(QStringLiteral(AURALIS_VERSION));

    auto parsed =
        auralis::app::parseCommandLine(QCoreApplication::arguments(), QDir::currentPath());
    if (!parsed) {
        printTo(stderr, parsed.error().message.toUtf8() + '\n');
        return 2;
    }
    auralis::app::CommandLine& commandLine = parsed.value();
    auralis::app::GuiOptions& gui = commandLine.gui;
    QJsonObject albumWall;
    if (!gui.benchAlbumWall.isEmpty()) {
        gui.benchResult = &albumWall;
    }
    QJsonObject smoothness;
    if (!gui.smoothness.library.isEmpty()) {
        gui.benchResult = &smoothness;
    }

    const auto inputs = auralis::core::currentDataDirInputs(commandLine.dataDir);
    const auto dataDir = auralis::core::resolveDataDir(inputs);
    if (!dataDir) {
        printTo(stderr, dataDir.error().message.toUtf8() + '\n');
        return 2;
    }
    if (!QDir().mkpath(dataDir.value())) {
        printTo(stderr, QStringLiteral("無法建立資料夾：%1\n").arg(dataDir.value()).toUtf8());
        return 2;
    }

    // 單一執行個體（AC-11-5）：同一個資料夾已有開著的視窗時，把路徑交給它就結束，
    // 不碰設定、資料庫與日誌。自我檢查與截圖是一次性的測試模式，不參與
    std::unique_ptr<auralis::app::SingleInstance> instance;
    if (!commandLine.oneShot()) {
        instance = std::make_unique<auralis::app::SingleInstance>(dataDir.value());
        if (!instance->isPrimary()) {
            if (instance->forward(gui.paths)) {
                return 0;
            }
            printTo(stderr, QByteArrayLiteral(
                                "已有開著的 AuralisPlayer，但無法把檔案交給它，請稍後再試一次\n"));
            return 1;
        }
        gui.instance = instance.get();
    }

    const auto logPath = auralis::core::installFileLogger(dataDir.value());
    if (!logPath) {
        printTo(stderr, logPath.error().message.toUtf8() + '\n');
        return 2;
    }
    qCInfo(lcApp).noquote() << "啟動 AuralisPlayer" << AURALIS_VERSION << "資料夾："
                            << dataDir.value();
    if (dllSearchError != 0) {
        qCWarning(lcApp) << "無法限制 DLL 的搜尋位置，錯誤碼" << dllSearchError;
    }

    // 升級失敗（已還原備份）時不帶著半套 schema 啟動
    const QString databasePath = dataDir.value() + QStringLiteral("/library.db");
    const auto schema = auralis::core::migrateDatabase(databasePath);
    if (!schema && !commandLine.selfCheck) {
        qCCritical(lcApp).noquote() << schema.error().message;
        printTo(stderr, schema.error().message.toUtf8() + '\n');
        // 等日誌寫完、訊息框開著時不佔住執行個體：否則再開一次程式只會把路徑交給這裡，什麼都看不到
        instance.reset();
        auralis::core::uninstallFileLogger();
        if (!commandLine.oneShot()) {
            auralis::app::showStartupError(auralis::app::databaseErrorText(
                schema, databasePath, auralis::core::builtinMigrations().back().version,
                logPath.value()));
        }
        return 2;
    }

    int exitCode = 0;
    {
        const QString settingsPath = dataDir.value() + QStringLiteral("/settings.ini");
        auralis::core::CoreServices services;
        if (schema) {
            services.databasePath = databasePath;
        }
        // 外掛在模組啟動前載入（<資料夾>\plugins\；只收這一版的官方外掛，T-103）。
        // 隨主程式安裝的官方外掛在程式資料夾的 plugins\（內建，T-105）
        auralis::core::PluginManager plugins(
            dataDir.value(), settingsPath, QStringLiteral(AURALIS_VERSION),
            auralis::core::officialPlugins(),
            QCoreApplication::applicationDirPath() + QStringLiteral("/plugins"));
        // 一次性模式遇到同一個資料夾開著的主程式：它的當掉標記與待辦都不能動（P-135）
        if (!instance && auralis::app::SingleInstance::hasPrimary(dataDir.value())) {
            plugins.setObserveOnly();
        }
        plugins.loadAll(services.plugins);
        // 第三方外掛的當掉偵測（AC-25-3，T-177）：模組啟動完才算初始化完成；引擎可能在用外掛時
        // 記下使用中的第三方外掛（在 UI 執行緒寫好標記才開始播放，即時回呼不做 I/O；T-216）
        services.modulesStarted = [&plugins] {
            plugins.modulesStarted();
        };
        const QObject crashWatch;
        QObject::connect(&services.playback,
                         &auralis::core::PlaybackServiceImpl::engineInUseChanged, &crashWatch,
                         [&plugins](bool inUse) { plugins.setPlaying(inUse); });
        // 登出時把日誌寫完，有時限才不會拖住登出。這裡比 Qt 先收到通知，到這時才接上
        // aboutToQuit，就排在播放紀錄與視窗狀態存檔的後面；Qt 只發一次，所以只等一次
        auralis::app::SessionEndFilter sessionEnd([&plugins, &app, &crashWatch] {
            plugins.sessionEnding();
            QObject::connect(&app, &QCoreApplication::aboutToQuit, &crashWatch,
                             [] { auralis::core::flushFileLogger(std::chrono::seconds(2)); });
        });
        app.installNativeEventFilter(&sessionEnd);
        // 記下選到的輸出；自動測試也靠它確認不是真的裝置（T-204）
        QObject::connect(&services.playback, &auralis::PlaybackService::outputPathChanging,
                         &crashWatch, [&services] {
                             const auto choice = services.playback.outputChoice();
                             qCInfo(lcApp).noquote()
                                 << "輸出路徑：" << choice.backend << choice.deviceId;
                         });
        // 設定頁的「外掛」分區（QML 單例 Plugins）用同一份外掛管理（T-104）
        auralis::ui::PluginsController pluginsUi(auralis::ui::PluginsBackend::from(plugins),
                                                 &services.dialogs);
        auralis::ui::PluginsController::setInstance(&pluginsUi);
        auralis::core::ModuleManager modules(services, settingsPath);
        // 播放時的省電節流、防睡眠與優先權（AC-32-4）；一般啟動時才跟著播放套用，
        // 自我檢查只當場試一次，截圖與離線算圖不套用。播放負載量測和一般啟動相同
        auralis::core::LowInterferenceSettings lowInterference(settingsPath);
        const auralis::core::PlaybackActivity systemActivity(
            services.playback, auralis::core::PlaybackSystemGuard::kReleaseDelay);
        auralis::core::PlaybackSystemGuard systemGuard(auralis::core::createSystemPowerApi());
        gui.lowInterference = &lowInterference;
        if (commandLine.followsPlayback()) {
            systemGuard.follow(lowInterference, systemActivity);
            gui.systemGuard = &systemGuard;
            gui.systemActivity = &systemActivity;
        }

#ifdef AURALIS_DEV_BUILD
        if (commandLine.render) {
            exitCode = auralis::app::runOfflineRender(*commandLine.render, services, modules,
                                                      dataDir.value(), settingsPath);
        } else
#endif
            if (commandLine.selfCheck) {
            // 封面牆與流暢度量測要開主視窗：runGui 建好視窗後才啟動模組，量完結束事件迴圈
            // --soak --fullscreen 也要開主視窗：soak 在 runGui 裡的另一條執行緒跑（DSD 經進階輸出
            // 模組註冊的包裝器，模組在 runGui 裡才啟動，所以跑的時候才取）
            int benchExit = 0;
            std::optional<auralis::app::SoakResult> soak;
            QString fullscreenError;
            auralis::app::FullscreenSoakWatch fullscreenWatch;
            if (commandLine.soakFullscreen) {
                gui.fullscreenSoak = [&] {
                    soak = auralis::app::runSoak(commandLine.soakSeconds, commandLine.soakDsd,
                                                 services.outputs.dsdSink(), &fullscreenWatch.stop);
                };
                gui.fullscreenError = &fullscreenError;
                gui.fullscreenWatch = &fullscreenWatch;
                benchExit = auralis::app::runGui(gui, services, modules, settingsPath, sinceStart);
            } else if (gui.benchResult == nullptr) {
                modules.startAll();
            } else {
                benchExit = auralis::app::runGui(gui, services, modules, settingsPath, sinceStart);
            }
            auralis::app::SelfCheckReport report;
            report.version = QStringLiteral(AURALIS_VERSION);
            report.dataDir = dataDir.value();
            report.devBuild = inputs.devBuild;
            report.modules = modules.statuses();
            report.plugins = plugins.list();
            report.schemaVersion = schema ? schema.value() : 0;
            if (!schema) {
                report.errors << schema.error().message;
            }
            auralis::app::collectModuleErrors(report);
            report.lowInterference =
                auralis::app::lowInterferenceJson(lowInterference, systemGuard);
            if (commandLine.probeOutput) {
                report.outputs = auralis::app::probeOutputs(services.outputs);
            }
            if (commandLine.soakSeconds > 0 && !commandLine.soakFullscreen) {
                // DSD 經進階輸出模組註冊的包裝器（主程式不 include 模組）
                soak = auralis::app::runSoak(commandLine.soakSeconds, commandLine.soakDsd,
                                             services.outputs.dsdSink());
            }
            if (!fullscreenError.isEmpty()) {
                report.errors << fullscreenError;
            } else if (soak) {
                report.soak = auralis::app::soakJson(*soak);
                if (commandLine.soakFullscreen) {
                    report.soak->insert(QStringLiteral("fullscreen"), true);
                    report.errors << fullscreenWatch.interruptions;
                }
                report.errors << auralis::app::soakErrors(*soak);
            } else if (commandLine.soakFullscreen) {
                report.errors << QStringLiteral("--fullscreen：主視窗結束碼 %1，沒有跑完長時間播放")
                                     .arg(benchExit);
            }
            if (!gui.benchAlbumWall.isEmpty()) {
                if (benchExit != 0 && albumWall.isEmpty()) {
                    albumWall.insert(QStringLiteral("error"),
                                     QStringLiteral("主視窗結束碼 %1（沒有 library/albums 頁？）")
                                         .arg(benchExit));
                }
                report.albumWall = albumWall;
                report.errors << auralis::app::albumWallErrors(albumWall);
                printTo(stderr, auralis::app::albumWallSummary(albumWall).toUtf8() + '\n');
            }
            if (!gui.smoothness.library.isEmpty()) {
                if (smoothness.isEmpty()) {
                    smoothness.insert(QStringLiteral("error"),
                                      QStringLiteral("主視窗結束碼 %1，沒有量完").arg(benchExit));
                }
                report.smoothness = smoothness;
                report.errors << auralis::app::smoothnessErrors(smoothness);
            }
            printTo(stdout, auralis::app::toJson(report));
            exitCode = report.errors.isEmpty() ? 0 : 1;
        } else {
            // 監看音樂資料夾，並在背景對已加入的資料夾做一次增量檢查（AC-08-2、AC-08-3）；
            // 截圖是固定畫面的測試模式，不掃描
            if (gui.screenshotPage.isEmpty()) {
                services.libraryWatcher.start();
            }
            exitCode = auralis::app::runGui(gui, services, modules, settingsPath, sinceStart);
        }
        modules.stopAll();
        // 正常結束：播放中標記不留到下次（stopAll 停播放時已經刪過，刪不掉的在這裡再試）
        plugins.setPlaying(false);
    }

    qCInfo(lcApp) << "結束，結束碼" << exitCode;
    // 硬碟忙時等日誌寫完可能要好幾秒：資料庫、設定與外掛都收好了，先讓再開一次的程式可以啟動
    instance.reset();
    auralis::core::uninstallFileLogger();
    return exitCode;
}
