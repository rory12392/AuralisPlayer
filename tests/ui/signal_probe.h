#pragma once

// Qt Quick Test 的探針：訊號頁與正在播放面板的訊號路徑（tst_signal_page，T-234）。
// SignalStatus 接到假的 PlaybackService，QML 用 signalProbe 設定快照的內容；另外模擬系統關掉
// 「顯示動畫」與播放中暫緩背景工作。
#include "fake_playback_service.h"
#include "shell/core_bindings.h"
#include "shell/low_interference_controller.h"
#include "shell/signal_status_controller.h"
#include "theme/theme_controller.h"

#include <QObject>
#include <QVariantMap>

#include <qt_windows.h>

namespace auralis::test {

class SignalProbe : public QObject {
    Q_OBJECT

public:
    explicit SignalProbe(FakePlaybackService& service) : m_service(service), m_status(service) {
        m_status.setUpsamplerSource([this] { return m_upsampler; });
    }

    ui::ThemeController* theme = nullptr;
    /// 給 ThemeController 的「顯示動畫」。
    bool animation = true;

    ui::SignalStatusController& status() { return m_status; }

    /// 回到停止、升頻關閉。
    Q_INVOKABLE void reset() {
        m_service.snapshotValue = {};
        m_service.rateConversionValue = {};
        m_upsampler.clear();
    }
    /// 播放中的一首 DSD64，升頻開著；route 見 FakePlaybackService::setDsd。
    Q_INVOKABLE void playDsd(const QString& route, const QStringList& processors) {
        m_upsampler = QStringLiteral("測試升頻");
        m_service.snapshotValue.state = PlaybackSnapshot::State::Playing;
        m_service.setDsd(route, processors);
    }
    /// 只改有給的欄位；下一次更新（250 毫秒內）才看得到。
    /// path 是 { 索引: {bypassed, rate, bits, isFloat, dsdRate, detail} }。
    Q_INVOKABLE void set(const QVariantMap& values) {
        PlaybackSnapshot& s = m_service.snapshotValue;
        const auto has = [&](const char* key) {
            return values.contains(QLatin1String(key));
        };
        const auto get = [&](const char* key) {
            return values.value(QLatin1String(key));
        };
        if (has("state")) {
            s.state = static_cast<PlaybackSnapshot::State>(get("state").toInt());
        }
        if (has("processors")) {
            s.processors = get("processors").toStringList();
        }
        if (has("reasons")) {
            s.reasons = get("reasons").toStringList();
            s.bitPerfect = s.reasons.isEmpty();
        }
        if (has("bufferMs")) {
            s.bufferMs = get("bufferMs").toDouble();
        }
        if (has("bufferFullMs")) {
            s.bufferFullMs = get("bufferFullMs").toDouble();
        }
        if (has("bufferLowestMs")) {
            s.bufferLowestMs = get("bufferLowestMs").toDouble();
        }
        if (has("history")) {
            s.bufferHistoryMs.clear();
            for (const QVariant& value : get("history").toList()) {
                s.bufferHistoryMs.append(value.toDouble());
            }
        }
        if (has("underruns")) {
            s.underruns = get("underruns").toLongLong();
        }
        if (has("playedMs")) {
            s.playedMs = get("playedMs").toLongLong();
        }
        if (has("upsampler")) {
            m_upsampler = get("upsampler").toString();
        }
        if (has("conversion")) {
            m_service.rateConversionValue.state =
                static_cast<RateConversionStatus::State>(get("conversion").toInt());
        }
        const QVariantMap path = get("path").toMap();
        for (auto it = path.cbegin(); it != path.cend(); ++it) {
            const QVariantMap stage = it.value().toMap();
            SignalStage& target = s.path[it.key().toUInt()];
            target.bypassed = stage.value(QStringLiteral("bypassed")).toBool();
            target.detail = stage.value(QStringLiteral("detail")).toString();
            target.format = {stage.value(QStringLiteral("rate")).toUInt(),
                             static_cast<quint16>(stage.value(QStringLiteral("bits")).toUInt()),
                             32,
                             2,
                             stage.value(QStringLiteral("isFloat")).toBool(),
                             stage.value(QStringLiteral("dsdRate")).toUInt()};
        }
    }
    /// SignalStatus 的計時器在跑（有人在看）。
    Q_INVOKABLE bool updating() const { return m_status.isUpdating(); }
    /// 模擬系統設定「顯示動畫」改變。
    Q_INVOKABLE void setAnimation(bool on) {
        animation = on;
        MSG message{};
        message.message = WM_SETTINGCHANGE;
        theme->nativeEventFilter("windows_generic_MSG", &message, nullptr);
    }
    /// 播放中暫緩背景工作（LowInterference.frameRateLimit 變成 30）。
    Q_INVOKABLE void setDeferring(bool on) { ui::detail::lowInterference()->setDeferring(on); }

private:
    FakePlaybackService& m_service;
    ui::SignalStatusController m_status;
    QString m_upsampler;
};

} // namespace auralis::test
