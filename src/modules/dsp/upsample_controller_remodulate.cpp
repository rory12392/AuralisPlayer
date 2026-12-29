// UpsampleController 的「DSD 重新調變」設定（US-31，T-223）：外掛做得到才出現，預設關閉。
#include "plugin_rate_converter.h"
#include "remodulate_probe.h"
#include "upsample_controller.h"

#include <auralis/dsd.h>
#include <auralis/module_settings.h>
#include <auralis/playback_service.h>

namespace auralis::mod::dsp {

namespace {

const QString kRemodulateKey = QStringLiteral("upsample/remodulateDsd");

} // namespace

void UpsampleController::readRemodulateSetting() {
    // 只收 true、1（關是 false、0），其他文字算壞值＝預設（關）：QVariant::toBool() 會把不認得的
    // 文字當成 true。只讀，不改寫設定檔
    const QString text = m_settings.value(kRemodulateKey).toString();
    m_remodulateDsd = text == QLatin1String("true") || text == QLatin1String("1");
}

bool UpsampleController::probeRemodulation() {
    const UpsamplePlugin* plugin = active();
    bool available = false;
    if (plugin != nullptr) {
        PluginRateConverter converter(plugin->api, plugin->name, m_maxRate);
        available = canRemodulate(converter);
    }
    if (available == m_remodulateAvailable) {
        return false;
    }
    m_remodulateAvailable = available;
    return true;
}

void UpsampleController::refreshRemodulation() {
    if (probeRemodulation()) {
        apply();
        emit changed();
    }
}

void UpsampleController::setRemodulateDsd(bool on) {
    if (!m_remodulateAvailable || on == m_remodulateDsd) {
        return;
    }
    m_remodulateDsd = on;
    m_settings.setValue(kRemodulateKey, on);
    apply();
    emit changed();
}

QString UpsampleController::remodulatedStatus(bool prefix) const {
    const QString change = tr("DSD%1 → PCM %2 kHz → DSD%3（重新調變）")
                               .arg(DsdFormat{m_status.sourceRate, 0}.multiplier())
                               .arg(formatKHz(m_status.intermediateRate))
                               .arg(DsdFormat{m_status.outputRate, 0}.multiplier());
    return prefix ? tr("目前這首 %1").arg(change) : change;
}

QString UpsampleController::dsdStatus(bool prefix) const {
    // 「轉 PCM」輸出時不是直通，開了重新調變也照原本的寫
    if (!remodulating() ||
        m_playback.outputStatus().reasons.contains(QStringLiteral("DSD 轉 PCM"))) {
        return tr("目前這首不升頻：DSD 曲目不升頻");
    }
    return prefix ? tr("目前這首 DSD 直通：裝置不收更高的 DSD 速率")
                  : tr("DSD 直通：裝置不收更高的 DSD 速率");
}

} // namespace auralis::mod::dsp
