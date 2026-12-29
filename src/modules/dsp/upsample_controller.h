#pragma once

#include <auralis/rate_converter.h>
#include <auralis_plugin/dsp.h>

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

namespace auralis {
class ModuleSettings;
class Navigator;
class Notifier;
class PlaybackService;
class PluginRegistry;
class ProcessorChain;
} // namespace auralis

namespace auralis::mod::dsp {

/// 這次啟動已載入、有取樣率轉換表的 dsp 外掛（升頻外掛）。
struct UpsamplePlugin {
    QString id;
    QString name;
    const AuralisRateConverterApi* api = nullptr;
    /// 第三方外掛（擇一清單的名稱後接「（第三方）」，T-183）。
    bool thirdParty = false;
};

/// registry 裡有取樣率轉換表的 dsp 外掛（依 id 排序）。
QList<UpsamplePlugin> upsamplePlugins(const PluginRegistry& registry);

/// 取樣率寫成 kHz、去掉多餘的 0（44100 → 44.1、384000 → 384）。
QString formatKHz(quint32 rate);

/// 「目前這首不升頻」的目標：裝置取樣率裡不超過上限、是來源 2 的次方倍的最高一個；
/// 沒有時就是來源（裝置能力不明、上限低於來源）。
quint32 notHigherTarget(quint32 sourceRate, const QList<quint32>& deviceRates, quint32 maxRate);

/// 升頻的設定與狀態（設定頁「音訊處理」分區的升頻段、輸出面板的升頻列，S-14、S-16 第 3a 項；
/// US-20、AC-22-1）。QML 以單例 Upsample（模組 Auralis.Dsp）取用，兩處讀同一份。
/// - 設定：DSP/upsample/enabled（預設 false）、DSP/upsample/maxRate（192000／384000／768000，
///   預設 384000）、DSP/upsample/plugin（作用中的外掛 id，預設官方的 AuralisUpsampler）、
///   DSP/upsample/remodulateDsd（DSD 重新調變，預設關閉；外掛做不到時不作用，US-31）。
/// - 開著而且作用中的外掛有載入時，把它包成 PluginRateConverter 交給處理器鏈；任何一項改了
///   換一個新的包裝（核心從目前位置重開），關閉時交 nullptr。
/// - 沒有任何升頻外掛可用：開關停用（原因依核心的外掛狀態，reasonKind）。上次選的外掛這次沒載入：
///   升頻關閉、不自動換，設定值不改（使用者重新勾選時才改用已載入的那一個）。
/// - 外掛處理時出錯（PlaybackService::rateConverterFailed）：取消勾選、通知列說明。
/// - 外掛的狀態訊息（statusMessage，例：GPU 不能用改用 CPU）：通知列一般通知，升頻照常（AC-29-3）。
/// 執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class UpsampleController : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Upsample)
    QML_SINGLETON
    /// 勾選狀態（實際有作用的：設定開著而且作用中的外掛有載入）。
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    /// 有任何升頻外掛可以用；沒有時開關停用。
    Q_PROPERTY(bool available READ available NOTIFY changed)
    /// 不可用時要查原因的外掛 id（上次選的；沒選過時是官方的）。
    Q_PROPERTY(QString reasonPluginId READ reasonPluginId NOTIFY changed)
    /// 不可用的原因（依核心的外掛狀態，T-183）："disabled"、"version"、"initFailed"、
    /// "suspectedCrash"、"fileChanged"、"damaged"；可用時空字串。
    Q_PROPERTY(QString reasonKind READ reasonKind NOTIFY changed)
    /// 「升頻外掛」SegmentedControl 的 model：[{ text }]（外掛名稱，第三方的後接「（第三方）」）；
    /// 兩個以上時畫面才顯示。
    Q_PROPERTY(QVariantList pluginOptions READ pluginOptions NOTIFY changed)
    /// 作用中的外掛在 pluginOptions 的位置；上次選的沒載入時 -1。
    Q_PROPERTY(int pluginIndex READ pluginIndex NOTIFY changed)
    /// 上次選的外掛這次沒載入（但有別的可以用）時是它的 id，否則空字串。
    Q_PROPERTY(QString missingPluginId READ missingPluginId NOTIFY changed)
    /// 「上限取樣率」SegmentedControl 的 model：[{ text }]（192、384、768 kHz）。
    Q_PROPERTY(QVariantList maxRateOptions READ maxRateOptions CONSTANT)
    Q_PROPERTY(int maxRateIndex READ maxRateIndex NOTIFY changed)
    /// 作用中的外掛能把 DSD 解出來的 PCM 再調變成更高的 DSD（US-31）；false 時畫面沒有
    /// 「DSD 重新調變」這一列。
    Q_PROPERTY(bool remodulateAvailable READ remodulateAvailable NOTIFY changed)
    /// 「DSD 重新調變」的勾選狀態（外掛做不到時 false，設定值保留）。
    Q_PROPERTY(bool remodulateDsd READ remodulateDsd WRITE setRemodulateDsd NOTIFY changed)
    /// 設定頁的狀態行（升頻關閉、停止時空字串；暫停時保留）。
    Q_PROPERTY(QString statusText READ statusText NOTIFY changed)
    /// 輸出面板右側的狀態（升頻中只寫「44.1 → 352.8 kHz」、調變中只寫「44.1 kHz → DSD128」，
    /// 其他和設定頁相同）。
    Q_PROPERTY(QString panelStatusText READ panelStatusText NOTIFY changed)

public:
    /// 官方升頻外掛的 id。
    static constexpr const char* kOfficialId = "AuralisUpsampler";

    /// registry 查不可用的原因（nullptr 時一律當損毀）；notifier、navigator 是出錯時的通知列與
    /// 它的「音訊處理設定」動作（測試可以是 nullptr）。
    UpsampleController(ModuleSettings& settings, PlaybackService& playback,
                       ProcessorChain& processors, QList<UpsamplePlugin> plugins,
                       const PluginRegistry* registry, Notifier* notifier, Navigator* navigator,
                       QObject* parent = nullptr);
    ~UpsampleController() override;

    bool enabled() const { return m_enabled && active() != nullptr; }
    void setEnabled(bool on);
    bool available() const { return !m_plugins.isEmpty(); }
    QString reasonPluginId() const { return m_pluginId; }
    QString reasonKind() const;
    QVariantList pluginOptions() const;
    int pluginIndex() const;
    QString missingPluginId() const;
    QVariantList maxRateOptions() const;
    int maxRateIndex() const;
    quint32 maxRate() const { return m_maxRate; }
    QString statusText() const;
    QString panelStatusText() const;
    bool remodulateAvailable() const { return m_remodulateAvailable; }
    bool remodulateDsd() const { return m_remodulateAvailable && m_remodulateDsd; }
    void setRemodulateDsd(bool on);

    /// 重新問外掛能不能重新調變（設定頁開啟時呼叫：外掛的設定檔可能改過）；有變才套用。
    Q_INVOKABLE void refreshRemodulation();
    /// 選作用中的外掛（立即生效）。
    Q_INVOKABLE void selectPlugin(int index);
    /// 選上限取樣率（立即生效）。
    Q_INVOKABLE void selectMaxRate(int index);

    /// 換成 plugins 並重新讀設定（建構時呼叫一次；畫面測試用它模擬下一次啟動）。
    void restart(QList<UpsamplePlugin> plugins);

    static void setInstance(UpsampleController* instance);
    static UpsampleController* create(QQmlEngine*, QJSEngine*);

signals:
    void changed();

private:
    const UpsamplePlugin* active() const;
    /// 把目前的設定交給處理器鏈（和上次交的一樣時不做事，避免多重開一次）。
    void apply();
    void onFailed(const QString& reason);
    void onRateConversion(const RateConversionStatus& status);
    /// 播放中位置每跨一秒讀一次外掛的狀態訊息（執行中才改回 CPU 也讀得到，AC-29-3）。
    void onPosition(qint64 positionMs);
    /// 讀作用中外掛的 statusMessage，有新的一句時通知列發一則一般通知（同一句不重發）。
    /// 只在 UI 執行緒；舊外掛沒有這個欄位或欄位是 NULL 時當沒有訊息。
    void readPluginStatus();
    /// prefix 為 true 時升頻中寫「目前這首 …」（設定頁），否則只寫轉換（面板）。
    QString status(bool prefix) const;

    // ---- DSD 重新調變（upsample_controller_remodulate.cpp） ----

    void readRemodulateSetting();
    /// 問作用中的外掛（只問 outputFormat）；remodulateAvailable 變了回傳 true。
    bool probeRemodulation();
    /// 有作用的重新調變：升頻開著、外掛做得到、使用者開了。
    bool remodulating() const { return enabled() && remodulateDsd(); }
    /// 重新調變中的狀態行「DSD64 → PCM 352.8 kHz → DSD256（重新調變）」。
    QString remodulatedStatus(bool prefix) const;
    /// DSD 沒經轉換器時的狀態行：開了重新調變而直通時寫原因，否則「DSD 曲目不升頻」。
    QString dsdStatus(bool prefix) const;

    ModuleSettings& m_settings;
    PlaybackService& m_playback;
    ProcessorChain& m_processors;
    QList<UpsamplePlugin> m_plugins;
    const PluginRegistry* m_registry;
    Notifier* m_notifier;
    Navigator* m_navigator;
    bool m_enabled = false;
    quint32 m_maxRate = 384000;
    QString m_pluginId;
    /// 設定值，與上次問外掛的結果。
    bool m_remodulateDsd = false;
    bool m_remodulateAvailable = false;
    /// 上次交給處理器鏈的（外掛 id、上限、重新調變）；沒有交轉換器時 id 是空的。
    QString m_appliedId;
    quint32 m_appliedMaxRate = 0;
    bool m_appliedRemodulate = false;
    RateConversionStatus m_status;
    /// 上次讀到的外掛狀態訊息（同一句不重發；空的表示外掛沒有訊息）。
    QString m_pluginStatus;
    /// 上次讀狀態時的播放位置（秒）。
    qint64 m_statusSecond = -1;
};

} // namespace auralis::mod::dsp
