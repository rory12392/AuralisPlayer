#pragma once

#include <QList>
#include <QString>

#include <array>
#include <optional>

namespace auralis::mod::dsp {

/// 濾波器類型（AC-21-1）：峰值、低架、高架。存進 bands_json 時是 pk／lsc／hsc。
enum class EqFilterType { Peak, LowShelf, HighShelf };

/// 一個頻段的參數。停用的段也保留完整參數（重新開啟時還原）。
struct EqBand {
    bool enabled = false;
    EqFilterType type = EqFilterType::Peak;
    double freqHz = 1000.0;
    double gainDb = 0.0;
    double q = 1.41;

    friend bool operator==(const EqBand&, const EqBand&) = default;
};

inline constexpr int kBandCount = 10;

/// 一組等化器參數：前級增益＋固定 10 段（順序就是畫面上第 1–10 段）。
struct EqValues {
    double preampDb = 0.0;
    std::array<EqBand, kBandCount> bands{};

    friend bool operator==(const EqValues&, const EqValues&) = default;
};

/// 參數範圍（AC-21-1）。
inline constexpr double kMinFreqHz = 20.0;
inline constexpr double kMaxFreqHz = 20000.0;
inline constexpr double kMinGainDb = -15.0;
inline constexpr double kMaxGainDb = 15.0;
inline constexpr double kMinQ = 0.1;
inline constexpr double kMaxQ = 10.0;
inline constexpr double kMinPreampDb = -30.0;
inline constexpr double kMaxPreampDb = 0.0;

/// 內建的「平坦」：10 段全部停用、前級增益 0 dB。不存在資料表裡，不能改名、刪除或修改。
/// 各段的頻率照 31 Hz 到 16 kHz 的倍頻程放好，從它複製出來的預設組直接開段就能用。
EqValues flatValues();

/// 範圍檢查：有限數值而且在 AC-21-1 的範圍內。
bool validFrequency(double hz);
bool validGain(double db);
bool validQ(double q);
bool validPreamp(double db);
bool validBand(const EqBand& band);
bool validValues(const EqValues& values);

/// bands_json（格式版本 1，固定 10 段）。編碼前呼叫端先確認 validValues。
QString encodeBands(const EqValues& values);
/// 解碼並驗證：版本不認得、段數不是 10、欄位缺漏、非有限值或超出範圍都回傳 nullopt。
/// 前級增益不在 JSON 裡，由呼叫端另外填。
std::optional<std::array<EqBand, kBandCount>> decodeBands(const QString& json);

QString filterTypeKey(EqFilterType type);
std::optional<EqFilterType> filterTypeFromKey(const QString& key);

/// 可能削波（AC-21-5）：「最大提升」＝開啟的頻段中最大的正增益（沒有就是 0；
/// 高於 Nyquist 的段也算）。最大提升加前級增益大於 0 dB 時要提示；
/// 建議值＝−最大提升、下限 −30 dB。
struct ClipCheck {
    double maxBoostDb = 0.0;
    bool mayClip = false;
    double suggestedPreampDb = 0.0;
};
ClipCheck checkClipping(const EqValues& values);

/// 頻率大於或等於 Nyquist（sampleRate 的一半）的段，回傳 0 起算的段號；
/// sampleRate 不是正數時是空的。停用的段也列（畫面在「略過」欄標示，
/// 重新開啟時就知道會不會作用）。
QList<int> bandsAtOrAboveNyquist(const EqValues& values, double sampleRate);

/// 重名時加序號：base 沒被用過就用 base，否則「base 2」「base 3」…（taken 照 SQLite
/// 預設區分大小寫）。
QString uniqueName(const QString& base, const QStringList& taken);

} // namespace auralis::mod::dsp
