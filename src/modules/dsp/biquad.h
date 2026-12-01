#pragma once

#include "eq_types.h"

#include <array>
#include <complex>

namespace auralis::mod::dsp {

/// 一段 biquad 的係數（已除以 a0）：y = b0·x + b1·x1 + b2·x2 − a1·y1 − a2·y2。
/// 預設值是「不改變訊號」（b0 = 1，其餘 0）。
struct BiquadCoefficients {
    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a1 = 0.0;
    double a2 = 0.0;
};

/// 一整組濾波器：前級增益倍率＋固定 10 段。停用的段與頻率不低於 Nyquist 的段是「不改變訊號」，
/// 但仍佔一個位置，換組時每段的歷史樣本可以直接沿用。
struct EqCoefficientSet {
    double preampGain = 1.0;
    std::array<BiquadCoefficients, kBandCount> stages{};
};

/// RBJ（Audio EQ Cookbook）的峰值、低架、高架係數，64 位元浮點；架式濾波器的斜率用 Q 給
/// （alpha = sin(w0) / (2Q)，和 Equalizer APO 的 LSC／HSC 相同的寫法）。
/// 不配置記憶體、不丟例外，可以在解碼執行緒的 process() 裡呼叫。
BiquadCoefficients rbjCoefficients(const EqBand& band, double sampleRate) noexcept;

/// 整組參數換成係數：開啟而且頻率低於 Nyquist 的段才有作用。enabled 為 false 時整組不改變訊號
/// （等化器關閉時交叉淡化的目標）。不配置記憶體、不丟例外。
EqCoefficientSet coefficientSet(const EqValues& values, double sampleRate, bool enabled) noexcept;

/// 係數在頻率 hz 的複數響應（測試用來和 RBJ 的設計值對照）。
std::complex<double> response(const BiquadCoefficients& c, double hz, double sampleRate);

} // namespace auralis::mod::dsp
