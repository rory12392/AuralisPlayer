#include "plugin_processor_controller.h"

#include <auralis/audio_processor.h>
#include <auralis/module_settings.h>
#include <auralis/notifier.h>
#include <auralis/playback_service.h>

#include <QJSEngine>
#include <QLoggingCategory>
#include <QVariantMap>

#include <utility>

Q_LOGGING_CATEGORY(lcDspPluginProcessors, "auralis.dsp.processor")

namespace auralis::mod::dsp {

namespace {

PluginProcessorController* g_instance = nullptr;

} // namespace

QString pluginProcessorEnabledKey(const QString& id) {
    return QStringLiteral("plugins/%1/enabled").arg(id);
}

PluginProcessorController::PluginProcessorController(ModuleSettings& settings,
                                                     PlaybackService& playback,
                                                     ProcessorChain& processors,
                                                     QList<ProcessorPlugin> plugins,
                                                     Notifier* notifier, QObject* parent)
    : QObject(parent), m_settings(settings), m_processors(processors), m_notifier(notifier) {
    // 處理器在解碼執行緒記錯誤；播放中位置約每 50 毫秒更新一次，這時在 UI 執行緒查旗標
    connect(&playback, &PlaybackService::positionChanged, this,
            &PluginProcessorController::checkFailures);
    restart(std::move(plugins));
}

PluginProcessorController::~PluginProcessorController() {
    if (g_instance == this) {
        g_instance = nullptr;
    }
}

void PluginProcessorController::restart(QList<ProcessorPlugin> plugins) {
    m_entries.clear();
    for (ProcessorPlugin& plugin : plugins) {
        auto shared = std::make_shared<PluginProcessorShared>(plugin.name);
        shared->setEnabled(m_settings.value(pluginProcessorEnabledKey(plugin.id), false).toBool());
        // 依名稱排序後的順序註冊，同權重照註冊順序
        m_processors.add(std::make_shared<PluginProcessorFactory>(plugin.api, shared),
                         kPluginProcessorOrder);
        m_entries.append({std::move(plugin), std::move(shared)});
    }
    emit changed();
}

QVariantList PluginProcessorController::rows() const {
    QVariantList list;
    for (const Entry& entry : m_entries) {
        list.append(QVariantMap{{QStringLiteral("id"), entry.plugin.id},
                                {QStringLiteral("name"), entry.plugin.name},
                                {QStringLiteral("version"), entry.plugin.version},
                                {QStringLiteral("thirdParty"), entry.plugin.thirdParty},
                                {QStringLiteral("enabled"), entry.shared->enabled()}});
    }
    return list;
}

void PluginProcessorController::setEnabled(int index, bool on) {
    if (index < 0 || index >= m_entries.size()) {
        return;
    }
    Entry& entry = m_entries[index];
    if (entry.shared->enabled() == on) {
        return;
    }
    entry.shared->setEnabled(on);
    m_settings.setValue(pluginProcessorEnabledKey(entry.plugin.id), on);
    // 播放中改開關：引擎重做還沒送進裝置的緩衝，約 0.2 秒內聽得到（同等化器，AC-21-6）
    m_processors.requestRedo();
    emit changed();
}

void PluginProcessorController::checkFailures() {
    for (Entry& entry : m_entries) {
        int code = 0;
        if (!entry.shared->takeFailure(code)) {
            continue;
        }
        qCWarning(lcDspPluginProcessors).noquote()
            << "外掛處理器「" + entry.plugin.id + "」回報錯誤（錯誤碼 " + QString::number(code) +
                   "），已關閉；其他處理照常";
        // 只關這一個（AC-25-4）：處理器已經直通，這裡取消勾選、寫進設定
        entry.shared->setEnabled(false);
        m_settings.setValue(pluginProcessorEnabledKey(entry.plugin.id), false);
        emit changed();
        if (m_notifier != nullptr) {
            m_notifier->notify(
                tr("外掛處理器「%1」發生錯誤，已關閉；其他處理照常。").arg(entry.plugin.name),
                Notifier::Kind::Error);
        }
    }
}

std::shared_ptr<PluginProcessorShared> PluginProcessorController::shared(int index) const {
    return index >= 0 && index < m_entries.size() ? m_entries[index].shared : nullptr;
}

void PluginProcessorController::setInstance(PluginProcessorController* instance) {
    g_instance = instance;
}

PluginProcessorController* PluginProcessorController::create(QQmlEngine*, QJSEngine*) {
    Q_ASSERT_X(g_instance, "PluginProcessorController", "模組要在載入區塊前呼叫 setInstance");
    QJSEngine::setObjectOwnership(g_instance, QJSEngine::CppOwnership);
    return g_instance;
}

} // namespace auralis::mod::dsp
