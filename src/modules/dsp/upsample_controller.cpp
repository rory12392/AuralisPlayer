#include "upsample_controller.h"

#include "plugin_rate_converter.h"

#include <auralis/audio_processor.h>
#include <auralis/dsd.h>
#include <auralis/module_settings.h>
#include <auralis/navigator.h>
#include <auralis/notifier.h>
#include <auralis/playback_service.h>
#include <auralis/plugins.h>

#include <QJSEngine>
#include <QLoggingCategory>
#include <QVariantMap>

#include <array>
#include <memory>
#include <utility>

Q_LOGGING_CATEGORY(lcDspUpsample, "auralis.dsp.upsample")

namespace auralis::mod::dsp {

namespace {

UpsampleController* g_instance = nullptr;

const QString kEnabledKey = QStringLiteral("upsample/enabled");
const QString kMaxRateKey = QStringLiteral("upsample/maxRate");
const QString kPluginKey = QStringLiteral("upsample/plugin");

constexpr std::array<quint32, 3> kMaxRates{192000, 384000, 768000};
constexpr quint32 kDefaultMaxRate = 384000;

bool validMaxRate(quint32 rate) {
    for (const quint32 allowed : kMaxRates) {
        if (allowed == rate) {
            return true;
        }
    }
    return false;
}

} // namespace

QList<UpsamplePlugin> upsamplePlugins(const PluginRegistry& registry) {
    QList<UpsamplePlugin> list;
    for (const LoadedPlugin& plugin : registry.loaded(PluginType::Dsp)) {
        // 能力表的大小核心載入時已檢查；只提供固定框數處理的 dsp 外掛不算升頻外掛
        const auto* dsp = static_cast<const AuralisDspPluginApi*>(plugin.api);
        if (dsp != nullptr && dsp->rateConverter != nullptr) {
            list.append({plugin.id, plugin.name, dsp->rateConverter, plugin.thirdParty});
        }
    }
    return list;
}

QString formatKHz(quint32 rate) {
    QString text = QString::number(rate / 1000.0, 'f', 3);
    while (text.endsWith(QLatin1Char('0'))) {
        text.chop(1);
    }
    if (text.endsWith(QLatin1Char('.'))) {
        text.chop(1);
    }
    return text;
}

quint32 notHigherTarget(quint32 sourceRate, const QList<quint32>& deviceRates, quint32 maxRate) {
    quint32 best = 0;
    if (sourceRate > 0) {
        for (const quint32 rate : ratesUpTo(deviceRates, maxRate)) {
            if (rate < sourceRate || rate % sourceRate != 0) {
                continue;
            }
            const quint32 ratio = rate / sourceRate;
            if ((ratio & (ratio - 1)) == 0 && rate > best) {
                best = rate;
            }
        }
    }
    return best > 0 ? best : sourceRate;
}

UpsampleController::UpsampleController(ModuleSettings& settings, PlaybackService& playback,
                                       ProcessorChain& processors, QList<UpsamplePlugin> plugins,
                                       const PluginRegistry* registry, Notifier* notifier,
                                       Navigator* navigator, QObject* parent)
    : QObject(parent), m_settings(settings), m_playback(playback), m_processors(processors),
      m_registry(registry), m_notifier(notifier), m_navigator(navigator) {
    m_status = playback.rateConversion();
    connect(&playback, &PlaybackService::rateConversionChanged, this,
            &UpsampleController::onRateConversion);
    connect(&playback, &PlaybackService::rateConverterFailed, this, &UpsampleController::onFailed);
    connect(&playback, &PlaybackService::positionChanged, this, &UpsampleController::onPosition);
    restart(std::move(plugins));
}

void UpsampleController::restart(QList<UpsamplePlugin> plugins) {
    m_plugins = std::move(plugins);
    m_enabled = m_settings.value(kEnabledKey, false).toBool();
    const quint32 maxRate = m_settings.value(kMaxRateKey, kDefaultMaxRate).toUInt();
    m_maxRate = validMaxRate(maxRate) ? maxRate : kDefaultMaxRate;
    m_pluginId = m_settings.value(kPluginKey, QString::fromLatin1(kOfficialId)).toString();
    readRemodulateSetting();
    probeRemodulation();
    if (m_enabled && active() == nullptr) {
        qCInfo(lcDspUpsample).noquote()
            << (available() ? "升頻外掛「" + m_pluginId + "」這次沒有載入，升頻關閉（不自動換）"
                            : QStringLiteral("沒有可用的升頻外掛，升頻關閉"));
    }
    apply();
    emit changed();
}

UpsampleController::~UpsampleController() {
    if (g_instance == this) {
        g_instance = nullptr;
    }
}

const UpsamplePlugin* UpsampleController::active() const {
    for (const UpsamplePlugin& plugin : m_plugins) {
        if (plugin.id == m_pluginId) {
            return &plugin;
        }
    }
    return nullptr;
}

void UpsampleController::apply() {
    const UpsamplePlugin* plugin = enabled() ? active() : nullptr;
    const QString id = plugin != nullptr ? plugin->id : QString();
    if (id == m_appliedId && (id.isEmpty() || (m_maxRate == m_appliedMaxRate &&
                                               remodulateDsd() == m_appliedRemodulate))) {
        return;
    }
    m_appliedId = id;
    m_appliedMaxRate = m_maxRate;
    m_appliedRemodulate = remodulateDsd();
    // 換了外掛或重新開啟：外掛還是同一句時再說一次
    m_pluginStatus.clear();
    if (plugin == nullptr) {
        m_processors.setRateConverter(nullptr);
        return;
    }
    m_processors.setRateConverter(std::make_shared<PluginRateConverter>(
        plugin->api, plugin->name, m_maxRate, m_appliedRemodulate));
}

void UpsampleController::setEnabled(bool on) {
    if (!available() || on == enabled()) {
        return;
    }
    if (on && active() == nullptr) {
        // 上次選的沒載入：使用者重新勾選時改用已載入的（官方的優先）
        m_pluginId = m_plugins.first().id;
        for (const UpsamplePlugin& plugin : m_plugins) {
            if (plugin.id == QLatin1String(kOfficialId)) {
                m_pluginId = plugin.id;
            }
        }
        m_settings.setValue(kPluginKey, m_pluginId);
    }
    m_enabled = on;
    m_settings.setValue(kEnabledKey, on);
    probeRemodulation();
    apply();
    emit changed();
}

QString UpsampleController::reasonKind() const {
    if (available()) {
        return {};
    }
    // 外掛狀態在這次執行期間不變（匯入、停用都是重新啟動後生效），所以讀的時候查就好
    switch (m_registry != nullptr ? m_registry->status(m_pluginId) : PluginState::NotInstalled) {
    case PluginState::UserDisabled:
        return QStringLiteral("disabled");
    case PluginState::VersionMismatch:
        return QStringLiteral("version");
    case PluginState::InitFailed:
        return QStringLiteral("initFailed");
    case PluginState::SuspectedCrash:
        return QStringLiteral("suspectedCrash");
    case PluginState::FileChanged:
        return QStringLiteral("fileChanged");
    case PluginState::Enabled: // 已啟用卻沒有升頻表：主程式包裡的應該要有
    case PluginState::Broken:
    case PluginState::Unsupported:
    case PluginState::NotInstalled:
        break;
    }
    return QStringLiteral("damaged");
}

QVariantList UpsampleController::pluginOptions() const {
    QVariantList options;
    for (const UpsamplePlugin& plugin : m_plugins) {
        options.append(
            QVariantMap{{QStringLiteral("text"),
                         plugin.thirdParty ? tr("%1（第三方）").arg(plugin.name) : plugin.name}});
    }
    return options;
}

int UpsampleController::pluginIndex() const {
    for (int i = 0; i < m_plugins.size(); ++i) {
        if (m_plugins[i].id == m_pluginId) {
            return i;
        }
    }
    return -1;
}

QString UpsampleController::missingPluginId() const {
    return available() && active() == nullptr ? m_pluginId : QString();
}

void UpsampleController::selectPlugin(int index) {
    if (index < 0 || index >= m_plugins.size() || m_plugins[index].id == m_pluginId) {
        return;
    }
    m_pluginId = m_plugins[index].id;
    m_settings.setValue(kPluginKey, m_pluginId);
    probeRemodulation();
    apply();
    emit changed();
}

QVariantList UpsampleController::maxRateOptions() const {
    QVariantList options;
    for (const quint32 rate : kMaxRates) {
        options.append(QVariantMap{{QStringLiteral("text"), tr("%1 kHz").arg(formatKHz(rate))}});
    }
    return options;
}

int UpsampleController::maxRateIndex() const {
    for (int i = 0; i < static_cast<int>(kMaxRates.size()); ++i) {
        if (kMaxRates[static_cast<std::size_t>(i)] == m_maxRate) {
            return i;
        }
    }
    return 1;
}

void UpsampleController::selectMaxRate(int index) {
    if (index < 0 || index >= static_cast<int>(kMaxRates.size())) {
        return;
    }
    const quint32 rate = kMaxRates[static_cast<std::size_t>(index)];
    if (rate == m_maxRate) {
        return;
    }
    m_maxRate = rate;
    m_settings.setValue(kMaxRateKey, rate);
    apply();
    emit changed();
}

QString UpsampleController::status(bool prefix) const {
    if (!enabled()) {
        return {};
    }
    switch (m_status.state) {
    case RateConversionStatus::State::Converting: {
        const QString change = tr("%1 → %2 kHz")
                                   .arg(formatKHz(m_status.sourceRate))
                                   .arg(formatKHz(m_status.outputRate));
        return prefix ? tr("目前這首 %1").arg(change) : change;
    }
    case RateConversionStatus::State::Unsupported:
        // 核心不知道使用者的上限：裝置與上限允許的最高同族取樣率不高於來源時，外掛不轉換是因為
        // 沒有更高的，照 NotHigher 寫（T-197）。裝置能力不明時核心只在外掛給了不採用的格式才回
        // Unsupported，一定是外掛的原因（T-205）
        if (m_status.deviceRates.isEmpty() ||
            notHigherTarget(m_status.sourceRate, m_status.deviceRates, m_maxRate) >
                m_status.sourceRate) {
            return prefix ? tr("目前這首不升頻：升頻外掛不處理這個格式")
                          : tr("不升頻：外掛不處理這個格式");
        }
        [[fallthrough]];
    case RateConversionStatus::State::NotHigher:
        return tr("目前這首不升頻：裝置與上限允許的最高取樣率（%1 kHz）不高於來源")
            .arg(formatKHz(notHigherTarget(m_status.sourceRate, m_status.deviceRates, m_maxRate)));
    case RateConversionStatus::State::Dsd:
        return dsdStatus(prefix);
    case RateConversionStatus::State::DsdRemodulated:
        return remodulatedStatus(prefix);
    case RateConversionStatus::State::ToDsd: {
        // outputRate 是 DSD 位元率（經 DoP 也一樣），寫成 DSD64／128／256／512（AC-28-5）
        const QString change = tr("%1 kHz → DSD%2")
                                   .arg(formatKHz(m_status.sourceRate))
                                   .arg(DsdFormat{m_status.outputRate, 0}.multiplier());
        return prefix ? tr("目前這首 %1（調變）").arg(change) : change;
    }
    case RateConversionStatus::State::Off:
        break;
    }
    return {};
}

QString UpsampleController::statusText() const {
    return status(true);
}

QString UpsampleController::panelStatusText() const {
    return status(false);
}

void UpsampleController::onRateConversion(const RateConversionStatus& status) {
    // 升頻狀態改變時才會來這裡（建立轉換器後、停止時；換曲而狀態相同時不發，由 onPosition
    // 一秒內補讀）：外掛在 create 時就退回 CPU 的話這時讀到。UI 執行緒，不碰解碼執行緒
    readPluginStatus();
    if (status == m_status) {
        return;
    }
    m_status = status;
    emit changed();
}

void UpsampleController::onPosition(qint64 positionMs) {
    // 位置每 50 毫秒一次；外掛的狀態變化延遲一秒顯示就夠
    const qint64 second = positionMs / 1000;
    if (second == m_statusSecond) {
        return;
    }
    m_statusSecond = second;
    readPluginStatus();
}

void UpsampleController::readPluginStatus() {
    const UpsamplePlugin* plugin = enabled() ? active() : nullptr;
    if (plugin == nullptr ||
        !AURALIS_HAS_FIELD(plugin->api, AuralisRateConverterApi, statusMessage) ||
        plugin->api->statusMessage == nullptr) {
        return;
    }
    const char* text = plugin->api->statusMessage();
    const QString message = text != nullptr ? QString::fromUtf8(text) : QString();
    if (message == m_pluginStatus) {
        return;
    }
    m_pluginStatus = message;
    if (message.isEmpty()) {
        return;
    }
    qCInfo(lcDspUpsample).noquote() << "升頻外掛「" + plugin->id + "」的狀態：" + message;
    if (m_notifier != nullptr) {
        m_notifier->notify(tr("升頻外掛：%1").arg(message));
    }
}

void UpsampleController::onFailed(const QString& reason) {
    qCWarning(lcDspUpsample).noquote() << "升頻外掛出錯，已關閉升頻：" << reason;
    // 核心已經把轉換器從處理器鏈拿掉並以原取樣率重開：這裡不再交 nullptr（會多重開一次）
    m_appliedId.clear();
    if (m_enabled) {
        m_enabled = false;
        m_settings.setValue(kEnabledKey, false);
        emit changed();
    }
    if (m_notifier != nullptr) {
        Navigator* navigator = m_navigator;
        m_notifier->notify(tr("升頻發生錯誤，已關閉升頻，用原取樣率繼續播放；等化器照常。"
                              "要再試時重新勾選「開啟升頻」。"),
                           Notifier::Kind::Error, tr("音訊處理設定"), [navigator] {
                               if (navigator != nullptr) {
                                   navigator->open(
                                       QStringLiteral("settings"),
                                       {{QStringLiteral("section"), QStringLiteral("dsp")}});
                               }
                           });
    }
}

void UpsampleController::setInstance(UpsampleController* instance) {
    g_instance = instance;
}

UpsampleController* UpsampleController::create(QQmlEngine*, QJSEngine*) {
    Q_ASSERT_X(g_instance, "UpsampleController", "模組要在載入區塊前呼叫 setInstance");
    QJSEngine::setObjectOwnership(g_instance, QJSEngine::CppOwnership);
    return g_instance;
}

} // namespace auralis::mod::dsp
