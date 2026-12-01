// 音訊處理模組的 Qt Quick Test（qml/tst_*.qml，T-133）：
// 設定頁「音訊處理」分區的等化器段與輸出面板區塊（S-16 第 3a 項、S-14）。
// 分區用到 Auralis.Ui 的共用元件與核心的介面服務（Navigator、Output），
// 所以和其他模組的 Quick Test 一樣先放好 ThemeController 與 CoreServices。
// 單例 Equalizer 是真的（真的預設組表），播放是假的 PlaybackService；
// eqProbe 換成「播某個取樣率」「DoP 直通」「停止」與「寫入失敗」。
// 用 offscreen 平台跑，不需要螢幕。
#include "eq_importer.h"
#include "eq_preset_store.h"
#include "eq_shared.h"
#include "equalizer_controller.h"
#include "fake_outputs.h"
#include "fake_playback_service.h"
#include "library/migrator.h"
#include "library/module_database_impl.h"
#include "modules/core_services.h"
#include "plugin_rate_converter.h"
#include "settings/module_settings_impl.h"
#include "shell/core_bindings.h"
#include "shell/output_controller.h"
#include "shell/plugins_controller.h"
#include "theme/theme_controller.h"
#include "upsample_controller.h"
#include "upsample_test_helpers.h"

#include <QDir>
#include <QFile>
#include <QQmlContext>
#include <QQmlEngine>
#include <QtQml/qqmlextensionplugin.h>
#include <QtQuickTest>

#include <memory>

Q_IMPORT_QML_PLUGIN(Auralis_UiPlugin)
Q_IMPORT_QML_PLUGIN(Auralis_DspPlugin)

namespace {

using namespace auralis;

/// 真的 DSP 資料庫；fail 為 true 時寫入回傳 Error（模擬資料庫被其他程式鎖住），讀取照常。
class SwitchableDatabase final : public ModuleDatabase {
public:
    explicit SwitchableDatabase(const QString& path) : m_real(QStringLiteral("DSP"), path) {}

    Result<qint64> execute(const QString& sql, const QVariantList& params = {}) override {
        if (fail) {
            return Error{QStringLiteral("database is locked"), 0, QStringLiteral("execute")};
        }
        return m_real.execute(sql, params);
    }
    Result<QList<Row>> query(const QString& sql, const QVariantList& params = {}) override {
        return m_real.query(sql, params);
    }
    Result<bool> transaction(const std::function<bool()>& work) override {
        return m_real.transaction(work);
    }

    bool fail = false;

private:
    core::ModuleDatabaseImpl m_real;
};

/// 讓 QML 測試換播放狀態（略過的段、DSD 直通）與模擬寫入失敗。
class EqProbe : public QObject {
    Q_OBJECT

public:
    EqProbe(test::FakePlaybackService& playback, SwitchableDatabase& database)
        : m_playback(playback), m_database(database) {}

    /// 播放（暫停中）一首 PCM 曲目，進等化器的取樣率是 rate。
    Q_INVOKABLE void playPcm(int rate) {
        m_playback.resetPaused(1, 0);
        m_playback.setOutputStatus(status(static_cast<quint32>(rate), 0));
    }
    /// DoP 直通一首 DSD64。
    Q_INVOKABLE void playDop() {
        m_playback.resetPaused(1, 0);
        m_playback.setOutputStatus(status(0, 2822400));
    }
    Q_INVOKABLE void stop() { m_playback.stop(); }
    Q_INVOKABLE void failWrites(bool fail) { m_database.fail = fail; }

private:
    static OutputStatus status(quint32 rate, quint32 dsdRate) {
        OutputStatus out;
        out.backend = QStringLiteral("WASAPI 獨占");
        out.sourceFormat = {rate, dsdRate > 0 ? quint16(1) : quint16(24), 32, 2, false, dsdRate};
        out.deviceFormat = {dsdRate > 0 ? 176400u : rate, 24, 32, 2, false, 0};
        out.bitPerfect = true;
        return out;
    }

    test::FakePlaybackService& m_playback;
    SwitchableDatabase& m_database;
};

/// 升頻的畫面測試（T-134）：模擬下一次啟動（已載入哪些升頻外掛、官方外掛在外掛清單的狀態、
/// 設定），送出目前這首的轉換狀態與外掛出錯，讀回交給處理器鏈的轉換器與通知列。
class UpProbe : public QObject {
    Q_OBJECT

public:
    UpProbe(mod::dsp::UpsampleController& up, ModuleSettings& settings,
            ui::PluginsController& pluginsUi, QList<core::PluginStatus>& statuses,
            test::FakePlaybackService& playback, test::dsp::FakeProcessorChain& chain,
            test::dsp::FakeNotifier& notifier)
        : m_up(up), m_settings(settings), m_pluginsUi(pluginsUi), m_statuses(statuses),
          m_playback(playback), m_chain(chain), m_notifier(notifier) {}

    /// loaded：這次載入的升頻外掛（"official"、"research"）；officialState：官方外掛在外掛清單的
    /// 狀態（"enabled"、"disabled"、"version"、"file"，空字串＝清單裡沒有）；plugin
    /// 空字串＝沒選過。
    Q_INVOKABLE void restart(const QStringList& loaded, const QString& officialState, bool enabled,
                             const QString& plugin) {
        m_settings.setValue(QStringLiteral("upsample/enabled"), enabled);
        m_settings.remove(QStringLiteral("upsample/maxRate"));
        if (plugin.isEmpty()) {
            m_settings.remove(QStringLiteral("upsample/plugin"));
        } else {
            m_settings.setValue(QStringLiteral("upsample/plugin"), plugin);
        }
        m_statuses.clear();
        QList<mod::dsp::UpsamplePlugin> plugins;
        if (!officialState.isEmpty()) {
            m_statuses.append(status(test::dsp::officialPlugin(), officialState));
        }
        if (loaded.contains(QStringLiteral("official"))) {
            plugins.append(test::dsp::officialPlugin());
        }
        if (loaded.contains(QStringLiteral("research"))) {
            plugins.append(test::dsp::researchPlugin());
            m_statuses.append(status(test::dsp::researchPlugin(), QStringLiteral("enabled")));
        }
        emit m_pluginsUi.changed();
        m_up.restart(plugins);
        m_playback.stop();
        emit m_playback.rateConversionChanged({});
    }
    /// state：0 Off、1 Converting、2 NotHigher、3 Dsd（暫停中，裝置支援 44.1–768 kHz）。
    Q_INVOKABLE void convert(int state, int source, int output) {
        m_playback.resetPaused(1, 0);
        RateConversionStatus status;
        status.state = static_cast<RateConversionStatus::State>(state);
        status.sourceRate = static_cast<quint32>(source);
        status.outputRate = static_cast<quint32>(output);
        if (state == 1 || state == 2) {
            status.deviceRates = {44100,  48000,  88200,  96000,  176400,
                                  192000, 352800, 384000, 705600, 768000};
        }
        emit m_playback.rateConversionChanged(status);
    }
    Q_INVOKABLE void fail() { emit m_playback.rateConverterFailed(QStringLiteral("假外掛出錯")); }
    Q_INVOKABLE bool hasConverter() const { return m_chain.current != nullptr; }
    Q_INVOKABLE int maxRate() const {
        const auto* converter =
            dynamic_cast<const mod::dsp::PluginRateConverter*>(m_chain.current.get());
        return converter != nullptr ? static_cast<int>(converter->maxRate()) : 0;
    }
    Q_INVOKABLE QString converterName() const {
        return m_chain.current != nullptr ? m_chain.current->name() : QString();
    }
    Q_INVOKABLE QString lastNotice() const { return m_notifier.lastText; }
    Q_INVOKABLE void runNoticeAction() const {
        if (m_notifier.lastCallback) {
            m_notifier.lastCallback();
        }
    }
    Q_INVOKABLE int redoRequests() const { return m_chain.redoRequests; }

private:
    static core::PluginStatus status(const mod::dsp::UpsamplePlugin& plugin, const QString& state) {
        using State = core::PluginStatus::State;
        core::PluginStatus s;
        s.id = plugin.id;
        s.name = plugin.name;
        s.type = QStringLiteral("dsp");
        s.version = QStringLiteral("1.2.0");
        s.builtin = true;
        s.state = state == QLatin1String("disabled")  ? State::Disabled
                  : state == QLatin1String("version") ? State::VersionMismatch
                  : state == QLatin1String("file")    ? State::FileMismatch
                                                      : State::Enabled;
        return s;
    }

    mod::dsp::UpsampleController& m_up;
    ModuleSettings& m_settings;
    ui::PluginsController& m_pluginsUi;
    QList<core::PluginStatus>& m_statuses;
    test::FakePlaybackService& m_playback;
    test::dsp::FakeProcessorChain& m_chain;
    test::dsp::FakeNotifier& m_notifier;
};

} // namespace

class Setup : public QObject {
    Q_OBJECT

public slots:
    void qmlEngineAvailable(QQmlEngine* engine) {
        ui::loadBundledFonts();
        const QString root = QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/t-133-quick");
        // 每個 tst_*.qml 各開一次引擎：只在第一次清掉上一輪，否則前一個檔案的截圖會被刪
        static bool cleaned = false;
        if (!cleaned) {
            QDir(root).removeRecursively();
            cleaned = true;
        }
        QDir().mkpath(root);
        // 每個檔案從空的預設組表與預設設定開始
        m_upProbe.reset();
        m_upsample.reset();
        m_pluginsUi.reset();
        m_importer.reset();
        m_controller.reset();
        m_store.reset();
        m_database.reset();
        m_settings.reset();
        const QString dbPath = root + QStringLiteral("/library.db");
        const QString iniPath = root + QStringLiteral("/settings.ini");
        QFile::remove(dbPath);
        QFile::remove(iniPath);
        if (!core::migrateDatabase(dbPath).hasValue()) {
            qFatal("測試資料庫升級失敗");
        }
        m_theme = std::make_unique<ui::ThemeController>(iniPath, nullptr, [] { return true; });
        ui::ThemeController::setInstance(m_theme.get());
        m_services = std::make_unique<core::CoreServices>();
        ui::bindCoreServices(*m_services);
        // 面板的「音訊處理設定」開設定頁：登記一個代替用的頁面，看開頁參數
        m_services->ui.addPage({QStringLiteral("settings"), QStringLiteral("設定"),
                                QUrl::fromLocalFile(QStringLiteral(QUICK_TEST_SOURCE_DIR) +
                                                    QStringLiteral("/SettingsPageFixture.qml")),
                                900});
        m_output.reset();
        m_output = std::make_unique<ui::OutputController>(m_fake, nullptr, m_outputs.hooks());
        ui::OutputController::setInstance(m_output.get());

        m_database = std::make_unique<SwitchableDatabase>(dbPath);
        m_settings = std::make_unique<core::ModuleSettingsImpl>(iniPath, QStringLiteral("DSP"));
        m_store = std::make_unique<mod::dsp::EqPresetStore>(*m_database);
        m_controller = std::make_unique<mod::dsp::EqualizerController>(
            *m_settings, m_fake, *m_store, std::make_shared<mod::dsp::EqShared>(), &m_chain);
        mod::dsp::EqualizerController::setInstance(m_controller.get());
        // 「匯入預設組…」（T-135）：測試直接呼叫 EqImport.importFile，不開對話框
        m_importer = std::make_unique<mod::dsp::EqImporter>(m_services->dialogs, *m_controller);
        mod::dsp::EqImporter::setInstance(m_importer.get());
        m_probe = std::make_unique<EqProbe>(m_fake, *m_database);
        // 升頻（T-134）：外掛清單（不可用的原因）是假的外掛管理，升頻外掛是假的 C 函式表；
        // 一開始是發佈版的樣子：只有官方的一個、已啟用、升頻關閉
        m_pluginStatuses.clear();
        ui::PluginsBackend backend;
        backend.list = [this] {
            return m_pluginStatuses;
        };
        backend.importPlugin = [](const QString&) {
            return Result<bool>(true);
        };
        backend.remove = [](const QString&) {
            return Result<bool>(true);
        };
        backend.setEnabled = [](const QString&, bool) {
            return Result<bool>(true);
        };
        m_pluginsUi = std::make_unique<ui::PluginsController>(std::move(backend), nullptr);
        ui::PluginsController::setInstance(m_pluginsUi.get());
        m_chain.current.reset();
        m_upsample = std::make_unique<mod::dsp::UpsampleController>(
            *m_settings, m_fake, m_chain, QList<mod::dsp::UpsamplePlugin>{}, &m_notifier,
            &m_services->navigator);
        mod::dsp::UpsampleController::setInstance(m_upsample.get());
        m_upProbe = std::make_unique<UpProbe>(*m_upsample, *m_settings, *m_pluginsUi,
                                              m_pluginStatuses, m_fake, m_chain, m_notifier);
        m_upProbe->restart({QStringLiteral("official")}, QStringLiteral("enabled"), false, {});
        m_fake.stop();

        engine->rootContext()->setContextProperty(QStringLiteral("eqProbe"), m_probe.get());
        engine->rootContext()->setContextProperty(QStringLiteral("upProbe"), m_upProbe.get());
        // 平坦、可能削波、有略過的頻段的截圖存在測試暫存，收尾時挑進證據
        engine->rootContext()->setContextProperty(QStringLiteral("shotDir"), root);
        engine->rootContext()->setContextProperty(QStringLiteral("fixtureDir"),
                                                  QStringLiteral(AURALIS_DSP_FIXTURES));
    }

private:
    test::FakePlaybackService m_fake;
    test::FakeOutputs m_outputs;
    std::unique_ptr<ui::ThemeController> m_theme;
    std::unique_ptr<core::CoreServices> m_services;
    std::unique_ptr<ui::OutputController> m_output;
    std::unique_ptr<SwitchableDatabase> m_database;
    std::unique_ptr<core::ModuleSettingsImpl> m_settings;
    std::unique_ptr<mod::dsp::EqPresetStore> m_store;
    std::unique_ptr<mod::dsp::EqualizerController> m_controller;
    std::unique_ptr<mod::dsp::EqImporter> m_importer;
    std::unique_ptr<EqProbe> m_probe;
    test::dsp::FakeProcessorChain m_chain;
    test::dsp::FakeNotifier m_notifier;
    QList<core::PluginStatus> m_pluginStatuses;
    std::unique_ptr<ui::PluginsController> m_pluginsUi;
    std::unique_ptr<mod::dsp::UpsampleController> m_upsample;
    std::unique_ptr<UpProbe> m_upProbe;
};

QUICK_TEST_MAIN_WITH_SETUP(dsp_screens, Setup)

#include "dsp_quick_test_main.moc"
