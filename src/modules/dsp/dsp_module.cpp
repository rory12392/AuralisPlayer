// 音訊處理模組（DSP）的進入點。T-132：參數等化器（處理器權重 200，排在 ReplayGain 100 之後）、
// 預設組（eq_presets）與給畫面用的 QML 單例 Equalizer（模組 Auralis.Dsp）。
// 畫面：設定頁「音訊處理」分區與輸出面板區塊（T-133）；升頻接手（T-134）：作用中的 dsp 升頻外掛
// 包成核心的取樣率轉換器，單例 Upsample。外掛處理器（T-180，US-25）：dsp 外掛的固定框數處理器包成
// 核心的處理器（權重 300，等化器之後、升頻之前），每個一個開關，單例 PluginProcessors。
// modules/DSP/enabled=false 時核心不呼叫 start()：處理器不註冊，播放照常直通。
#include "eq_importer.h"
#include "eq_preset_store.h"
#include "eq_processor.h"
#include "eq_shared.h"
#include "equalizer_controller.h"
#include "plugin_processor_controller.h"
#include "upsample_controller.h"

#include <auralis/module.h>
#include <auralis/playback_service.h>
#include <auralis/ui_registry.h>

#include <QCoreApplication>
#include <QUrl>
#include <QtQml/qqmlextensionplugin.h>

#include <memory>

// 單例 Equalizer（QML 模組 Auralis.Dsp，靜態外掛）
Q_IMPORT_QML_PLUGIN(Auralis_DspPlugin)

namespace auralis::mod::dsp {

namespace {

class DspModule final : public IModule {
public:
    ModuleInfo info() const override {
        return {QStringLiteral("DSP"), QStringLiteral("音訊處理"), QStringLiteral("1")};
    }

    void start(ModuleHost& host) override {
        // 錯誤邊界：這裡丟出的例外由核心接住，只停用本模組（處理器還沒註冊，播放照常直通）
        m_shared = std::make_shared<EqShared>();
        m_store = std::make_unique<EqPresetStore>(host.database());
        m_controller = std::make_unique<EqualizerController>(
            host.settings(), host.playback(), *m_store, m_shared, &host.processors());
        EqualizerController::setInstance(m_controller.get());
        // 「匯入預設組…」（AC-21-4）：選檔對話框由核心的 Dialogs 開
        m_importer = std::make_unique<EqImporter>(host.dialogs(), *m_controller);
        EqImporter::setInstance(m_importer.get());
        host.processors().add(std::make_shared<EqProcessorFactory>(m_shared), kEqualizerOrder);
        // 升頻（US-20）：接手這次啟動已載入的 dsp 升頻外掛，開著時把作用中的那一個包成取樣率轉換器
        m_upsample = std::make_unique<UpsampleController>(
            host.settings(), host.playback(), host.processors(), upsamplePlugins(host.plugins()),
            &host.plugins(), &host.notifier(), &host.navigator());
        UpsampleController::setInstance(m_upsample.get());
        // 外掛處理器（US-25）：這次啟動已載入、有固定框數處理表的 dsp 外掛，依名稱排序註冊
        m_pluginProcessors = std::make_unique<PluginProcessorController>(
            host.settings(), host.playback(), host.processors(), processorPlugins(host.plugins()),
            &host.notifier());
        PluginProcessorController::setInstance(m_pluginProcessors.get());
        // 設定頁「音訊處理」分區（S-16 第 3a 項）：排在 ReplayGain 20 之後、歌詞 30 之前；
        // 輸出面板區塊（S-14）排在 ReplayGain 之後。兩邊都讀單例 Equalizer，一邊改另一邊跟著變
        host.ui().addSettingsSection(
            {QStringLiteral("dsp"), QCoreApplication::translate("DspModule", "音訊處理"),
             QUrl(QStringLiteral("qrc:/qt/qml/Auralis/Dsp/DspSettingsSection.qml")), 25});
        host.ui().addOutputPanelSection(
            {QStringLiteral("dsp"), QCoreApplication::translate("DspModule", "音訊處理"),
             QUrl(QStringLiteral("qrc:/qt/qml/Auralis/Dsp/DspPanelSection.qml")), 30});
    }

    void stop() noexcept override {
        // 處理器的工廠留在核心裡（沒有移除的介面）：關掉開關，之後的曲目與正在播的都回到直通
        if (m_shared) {
            m_shared->setEnabled(false);
        }
        // 外掛處理器也一樣：關掉旗標（不寫設定），工廠留在核心裡直通
        if (m_pluginProcessors) {
            for (int i = 0; auto shared = m_pluginProcessors->shared(i); ++i) {
                shared->setEnabled(false);
            }
        }
    }

private:
    std::shared_ptr<EqShared> m_shared;
    std::unique_ptr<EqPresetStore> m_store;
    /// 留到模組物件解構（QML 的單例參照它，停止時介面可能還在）。
    std::unique_ptr<EqualizerController> m_controller;
    /// 參照 m_controller，所以宣告在它之後（先解構）。
    std::unique_ptr<EqImporter> m_importer;
    /// 升頻的設定與狀態（QML 單例 Upsample 參照它）。
    std::unique_ptr<UpsampleController> m_upsample;
    /// 外掛處理器的開關（QML 單例 PluginProcessors 參照它）。
    std::unique_ptr<PluginProcessorController> m_pluginProcessors;
};

} // namespace

} // namespace auralis::mod::dsp

AURALIS_REGISTER_MODULE(DSP, []() -> std::unique_ptr<auralis::IModule> {
    return std::make_unique<auralis::mod::dsp::DspModule>();
})
