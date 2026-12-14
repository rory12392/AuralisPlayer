#pragma once

#include "plugin_processor.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <memory>

class QQmlEngine;
class QJSEngine;

namespace auralis {
class ModuleSettings;
class Notifier;
class PlaybackService;
class ProcessorChain;
} // namespace auralis

namespace auralis::mod::dsp {

/// 外掛處理器的開關與錯誤處理（設定頁「音訊處理」分區的「外掛處理器」段，S-16 第 3a 項；
/// US-25、AC-20-7、AC-25-4）。QML 以單例 PluginProcessors（模組 Auralis.Dsp）取用。
/// - 建構時把每個外掛（依名稱排序）包成 PluginProcessorFactory，以 kPluginProcessorOrder 註冊到
///   處理器鏈（等化器之後、升頻之前）。
/// - 設定：每個外掛一個 DSP/plugins/<id>/enabled（預設 false＝位元完美）。改了立即生效
///   （原子變數＋requestRedo，約 0.2 秒內聽得到）。
/// - 出錯：處理器在解碼執行緒記下旗標，這裡在 UI 執行緒看到（播放位置每次更新時查）就取消勾選、
///   寫進設定、通知列發一則錯誤；其他處理照常、播放不中斷。
/// 執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class PluginProcessorController : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(PluginProcessors)
    QML_SINGLETON
    /// 每個外掛一列：[{ id, name, version, thirdParty, enabled }]，依名稱排序；沒有時是空的。
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)

public:
    /// notifier 是出錯時的通知列（測試可以是 nullptr）。
    PluginProcessorController(ModuleSettings& settings, PlaybackService& playback,
                              ProcessorChain& processors, QList<ProcessorPlugin> plugins,
                              Notifier* notifier, QObject* parent = nullptr);
    ~PluginProcessorController() override;

    QVariantList rows() const;
    /// 第 index 列的開關（立即生效）。
    Q_INVOKABLE void setEnabled(int index, bool on);
    /// 看處理器有沒有回報錯誤，有就關掉那一個並發通知（播放位置更新時呼叫；測試直接呼叫）。
    void checkFailures();

    /// 換成 plugins、讀設定、把工廠註冊到處理器鏈（建構時呼叫一次；畫面測試用它模擬下一次啟動，
    /// 實際程式只呼叫一次，鏈沒有移除的介面）。
    void restart(QList<ProcessorPlugin> plugins);

    /// 第 index 列的共用旗標（測試用）。
    std::shared_ptr<PluginProcessorShared> shared(int index) const;

    static void setInstance(PluginProcessorController* instance);
    static PluginProcessorController* create(QQmlEngine*, QJSEngine*);

signals:
    void changed();

private:
    struct Entry {
        ProcessorPlugin plugin;
        std::shared_ptr<PluginProcessorShared> shared;
    };

    ModuleSettings& m_settings;
    ProcessorChain& m_processors;
    Notifier* m_notifier;
    QList<Entry> m_entries;
};

/// 設定鍵（ModuleSettings 內，實際是 DSP/plugins/<id>/enabled）。
QString pluginProcessorEnabledKey(const QString& id);

} // namespace auralis::mod::dsp
