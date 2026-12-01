#pragma once

#include "eq_types.h"

#include <QList>
#include <QString>

namespace auralis::mod::dsp {

/// 匯入時略過一行的原因（畫面上依序寫「不支援的濾波器類型」「超過 10 段」
/// 「數值超出範圍」「無法解讀」）。
enum class AutoEqSkip { UnsupportedType, TooManyBands, OutOfRange, Unreadable };

/// 略過的一行：行號（1 起算）、去掉前後空白的原文、原因。
struct AutoEqSkippedLine {
    int line = 0;
    QString text;
    AutoEqSkip reason = AutoEqSkip::Unreadable;
};

/// 解讀 AutoEQ／Equalizer APO 參數文字檔的結果（AC-21-4）。
struct AutoEqParse {
    /// 匯入的濾波器依檔案順序放進第 1 段起；沒用到的段照「平坦」（停用）。前級增益已是範圍內的值。
    EqValues values;
    /// 匯入的濾波器數（含 OFF 匯入成停用的段）；0 表示沒有可匯入的濾波器（匯入失敗）。
    int bandCount = 0;
    /// 檔案的前級增益是正值、改用 0 dB 時為 true，originalPreampDb 是檔案寫的值。
    bool preampClamped = false;
    double originalPreampDb = 0.0;
    QList<AutoEqSkippedLine> skipped;
};

/// 解讀已解碼的文字。支援 `Preamp: <dB> dB` 與
/// `Filter <n>: ON|OFF PK|LSC|HSC Fc <Hz> Hz Gain <dB> dB Q <q>`：
/// 關鍵字不分大小寫、空白可多可少、數值可帶「+」、小數點可以寫成逗號。空行與「#」開頭的註解不算略過。
/// 數值超出 AC-21-1 的範圍或不是有限數值時整行不匯入；正值的前級增益改用 0 dB（preampClamped）。
/// 執行緒：任何執行緒。
AutoEqParse parseAutoEq(const QString& text);

} // namespace auralis::mod::dsp
