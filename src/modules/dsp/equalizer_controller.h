#pragma once

#include "eq_input.h"
#include "eq_preset_store.h"
#include "eq_shared.h"

#include <auralis/playback_service.h>

#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <memory>

class QQmlEngine;
class QJSEngine;

namespace auralis {
class ModuleSettings;
class ProcessorChain;
} // namespace auralis

namespace auralis::mod::dsp {

/// 等化器的設定、預設組與狀態（設定頁「音訊處理」分區與輸出面板的區塊，S-14、S-16 第 3a 項；
/// AC-21-1、2、3、5、7）。QML 以單例 Equalizer（模組 Auralis.Dsp）取用。
/// - 開關存 DSP/eqEnabled（預設 false）、目前預設組 id 存 DSP/currentPreset
///   （0 或找不到＝「平坦」）。
/// - 每個值改了就寫進 eq_presets（沒有「儲存」鈕）；寫入失敗時 saveError 寫原因，畫面上的值保留，
///   下一次修改整組再寫一次。改了的值立刻交給處理器（EqShared）。
/// - 內建「平坦」不在資料表裡，不能改名、刪除或修改。
/// 執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class EqualizerController : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Equalizer)
    QML_SINGLETON
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    /// 預設組清單：[{ id, name, builtIn }]。
    /// 「平坦」（id 0、builtIn true）一定在第一個，其餘依名稱。
    Q_PROPERTY(QVariantList presets READ presets NOTIFY presetsChanged)
    Q_PROPERTY(int currentIndex READ currentIndex NOTIFY presetsChanged)
    Q_PROPERTY(QString currentName READ currentName NOTIFY presetsChanged)
    /// 目前是內建的「平坦」：不能重新命名、刪除、修改。
    Q_PROPERTY(bool currentBuiltIn READ currentBuiltIn NOTIFY presetsChanged)
    Q_PROPERTY(double preamp READ preamp NOTIFY valuesChanged)
    /// 10 段：[{ enabled, typeIndex（0 峰值、1 低架、2 高架）, freq, gain, q, skipped }]。
    Q_PROPERTY(QVariantList bands READ bands NOTIFY valuesChanged)
    /// 「類型」Select 的 model：[{ text }]（峰值、低架、高架）。
    Q_PROPERTY(QVariantList typeOptions READ typeOptions CONSTANT)
    /// 可能削波（AC-21-5）：開啟的頻段中最大的正增益、是否提示、建議的前級增益。
    Q_PROPERTY(double maxBoost READ maxBoost NOTIFY valuesChanged)
    Q_PROPERTY(bool mayClip READ mayClip NOTIFY valuesChanged)
    Q_PROPERTY(double suggestedPreamp READ suggestedPreamp NOTIFY valuesChanged)
    /// 進等化器的 PCM 取樣率的一半（Hz）；停止中或 DSD 直通時 0。
    Q_PROPERTY(double nyquist READ nyquist NOTIFY playbackChanged)
    /// 目前曲目略過的段（1 起算，頻率大於或等於 nyquist）。
    Q_PROPERTY(QVariantList skippedBands READ skippedBands NOTIFY playbackChanged)
    /// DoP／原生 DSD 直通中（畫面寫「DSD 直通時無法使用」）。
    Q_PROPERTY(bool dsdPassthrough READ dsdPassthrough NOTIFY playbackChanged)
    /// 最近一次寫入失敗的原因；成功後清空。畫面寫「預設組沒有存起來：<原因>。」
    Q_PROPERTY(QString saveError READ saveError NOTIFY saveErrorChanged)

public:
    /// processors 不是 nullptr 時，每次把設定交給處理器後請引擎重做緩衝（AC-21-6，0.2
    /// 秒內聽得到）。
    EqualizerController(ModuleSettings& settings, PlaybackService& playback, EqPresetStore& store,
                        std::shared_ptr<EqShared> shared, ProcessorChain* processors = nullptr,
                        QObject* parent = nullptr);
    ~EqualizerController() override;

    bool enabled() const { return m_enabled; }
    void setEnabled(bool on);
    QVariantList presets() const;
    int currentIndex() const;
    QString currentName() const;
    bool currentBuiltIn() const { return m_currentId == 0; }
    double preamp() const { return m_values.preampDb; }
    QVariantList bands() const;
    QVariantList typeOptions() const;
    double maxBoost() const;
    bool mayClip() const;
    double suggestedPreamp() const;
    double nyquist() const { return m_input.rate / 2.0; }
    QVariantList skippedBands() const;
    bool dsdPassthrough() const { return m_input.dsdPassthrough; }
    QString saveError() const { return m_saveError; }

    /// 切換到清單的第 index 個（立即生效）。
    Q_INVOKABLE void selectPreset(int index);
    /// 「新增預設組」：複製目前預設組的值，名稱「新預設組」（重名加「 2」「 3」），成為目前預設組。
    /// 寫入失敗時不建立、saveError 寫原因，回傳 false。
    Q_INVOKABLE bool addPreset();
    /// 重新命名目前預設組。成功回傳空字串；空白、重名時回傳畫面要顯示的那一行，不存。
    Q_INVOKABLE QString renamePreset(const QString& name);
    /// 刪除目前預設組（確認對話框由畫面做）；刪掉後退回「平坦」並關閉等化器。
    Q_INVOKABLE bool removePreset();
    /// 改單一欄位，改了就寫入。超出範圍、不是有限數值、目前是「平坦」時不改，回傳 false。
    /// band 是 0 起算的段號。
    Q_INVOKABLE bool setPreamp(double db);
    Q_INVOKABLE bool setBandEnabled(int band, bool on);
    Q_INVOKABLE bool setBandType(int band, int typeIndex);
    Q_INVOKABLE bool setBandFrequency(int band, double hz);
    Q_INVOKABLE bool setBandGain(int band, double db);
    Q_INVOKABLE bool setBandQ(int band, double q);
    /// 「套用建議值」：前級增益設成 −最大提升（下限 −30 dB）。
    Q_INVOKABLE bool applySuggestedPreamp();

    /// 新增一組指定的值並切換過去（AutoEQ 匯入用，T-135）：名稱 baseName 重名時加「 2」「 3」，
    /// 等化器開關不變。回傳新的 id；值不合格或寫入失敗回傳 Error（寫入失敗也寫進 saveError）。
    Result<qint64> addPresetFrom(const QString& baseName, const EqValues& values);

    /// 目前預設組的值（測試與匯入用）。
    const EqValues& values() const { return m_values; }

    static void setInstance(EqualizerController* instance);
    static EqualizerController* create(QQmlEngine*, QJSEngine*);

signals:
    void enabledChanged();
    void presetsChanged();
    void valuesChanged();
    void playbackChanged();
    void saveErrorChanged();

private:
    /// 讀出資料表與設定，決定目前預設組。
    void reload();
    /// 把開關與目前的值交給處理器。
    void applyToPlayback();
    /// 改了目前預設組的值：交給處理器、寫進資料庫。
    bool commitValues(const EqValues& values);
    void switchTo(qint64 id);
    void setSaveError(const QString& reason);
    void setSaveError(const Error& error);
    QStringList takenNames() const;
    void refreshInput();
    StoredPreset* findPreset(qint64 id);

    ModuleSettings& m_settings;
    PlaybackService& m_playback;
    EqPresetStore& m_store;
    std::shared_ptr<EqShared> m_shared;
    ProcessorChain* m_processors;
    bool m_enabled = false;
    /// 資料表裡讀得到的預設組（依名稱排好）；讀不到的列只記名稱。
    QList<StoredPreset> m_presets;
    QStringList m_unreadableNames;
    qint64 m_currentId = 0;
    EqValues m_values;
    EqInput m_input;
    QString m_saveError;
};

} // namespace auralis::mod::dsp
