#pragma once

#include "autoeq_parser.h"

#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class QIODevice;
class QQmlEngine;
class QJSEngine;

namespace auralis {
class Dialogs;
} // namespace auralis

namespace auralis::mod::dsp {

class EqualizerController;

/// 「匯入預設組…」（AC-21-4，S-16 第 3a 項）：讀 AutoEQ／Equalizer APO 的參數文字檔，
/// 成為新的預設組。
/// - 只讀使用者選的那一個檔（唯讀開啟、單檔上限 64 KiB），不修改它、不在旁邊寫任何東西。
/// - 名稱取檔名（去副檔名，重名加序號），成功後成為目前預設組，等化器開關不變。
/// - 沒有任何濾波器能匯入時算失敗：不建立預設組、不切換。
/// 結果留在屬性裡給畫面顯示，下一次匯入取代；畫面離開時呼叫 clear()。
/// QML 以單例 EqImport（模組 Auralis.Dsp）取用。執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class EqImporter : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(EqImport)
    QML_SINGLETON
    /// 最近一次匯入的結果："" 沒有、"success"、"failure"。
    Q_PROPERTY(QString status READ status NOTIFY resultChanged)
    /// 成功時新預設組的名稱。
    Q_PROPERTY(QString presetName READ presetName NOTIFY resultChanged)
    /// 選的檔名（含副檔名，失敗的句子用）。
    Q_PROPERTY(QString fileName READ fileName NOTIFY resultChanged)
    /// 失敗的原因（「檔案超過 64 KiB」「沒有可匯入的濾波器」「無法讀取這個檔案」）。
    Q_PROPERTY(QString failure READ failure NOTIFY resultChanged)
    Q_PROPERTY(int bandCount READ bandCount NOTIFY resultChanged)
    /// 匯入的前級增益（dB，已在範圍內）。
    Q_PROPERTY(double preamp READ preamp NOTIFY resultChanged)
    /// 檔案的前級增益是正值、改用 0 dB 時為 true；originalPreamp 是檔案寫的值。
    Q_PROPERTY(bool preampClamped READ preampClamped NOTIFY resultChanged)
    Q_PROPERTY(double originalPreamp READ originalPreamp NOTIFY resultChanged)
    /// 略過的行：[{ line, text（截到 60 字）, reason }]。
    Q_PROPERTY(QVariantList skippedLines READ skippedLines NOTIFY resultChanged)

public:
    /// 單檔上限（位元組）。
    static constexpr qint64 kMaxFileBytes = 64 * 1024;
    /// 結果列出的原文最多幾個字。
    static constexpr int kMaxShownChars = 60;

    EqImporter(Dialogs& dialogs, EqualizerController& equalizer, QObject* parent = nullptr);

    QString status() const { return m_status; }
    QString presetName() const { return m_presetName; }
    QString fileName() const { return m_fileName; }
    QString failure() const { return m_failure; }
    int bandCount() const { return m_parse.bandCount; }
    double preamp() const { return m_parse.values.preampDb; }
    bool preampClamped() const { return m_parse.preampClamped; }
    double originalPreamp() const { return m_parse.originalPreampDb; }
    QVariantList skippedLines() const;

    /// 開系統的開檔對話框（篩選 *.txt），選了就匯入。
    Q_INVOKABLE void choose();
    /// 匯入一個檔案；成功回傳 true。結果寫進屬性。
    Q_INVOKABLE bool importFile(const QString& path);
    /// 從已經唯讀開啟的 device 讀（importFile 開好檔案後呼叫；測試用它注入讀取途中失敗）。
    /// path 只用來取檔名與預設組名稱。讀完會關閉 device。
    bool importFrom(QIODevice& device, const QString& path);
    /// 清掉結果（離開設定頁時）。
    Q_INVOKABLE void clear();

    static void setInstance(EqImporter* instance);
    static EqImporter* create(QQmlEngine*, QJSEngine*);

signals:
    void resultChanged();

private:
    bool fail(const QString& reason);

    Dialogs& m_dialogs;
    EqualizerController& m_equalizer;
    QString m_status;
    QString m_presetName;
    QString m_fileName;
    QString m_failure;
    AutoEqParse m_parse;
};

} // namespace auralis::mod::dsp
