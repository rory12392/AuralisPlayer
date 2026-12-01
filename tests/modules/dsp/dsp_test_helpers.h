#pragma once

// 音訊處理模組測試共用：測試訊號、量增益、建立處理器。

#include "eq_processor.h"
#include "eq_shared.h"
#include "eq_types.h"

#include <auralis/audio_format.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

namespace auralis::test::dsp {

using namespace auralis::mod::dsp;

/// 64 位元浮點、交錯的格式（等化器只看 rate 與 channels）。
inline AudioFormat floatFormat(quint32 rate, quint16 channels = 2) {
    return AudioFormat{rate, 32, 32, channels, true, 0};
}

/// 每個聲道都是同一個正弦波（交錯）。
inline std::vector<double> sine(double hz, double rate, qint64 frames, int channels,
                                double amplitude) {
    std::vector<double> samples(static_cast<std::size_t>(frames * channels));
    for (qint64 i = 0; i < frames; ++i) {
        const double value = amplitude * std::sin(2.0 * std::numbers::pi * hz * i / rate);
        for (int ch = 0; ch < channels; ++ch) {
            samples[static_cast<std::size_t>(i * channels + ch)] = value;
        }
    }
    return samples;
}

/// 第 channel 聲道從 fromFrame 到結尾的方均根。
inline double rms(const std::vector<double>& samples, int channels, qint64 fromFrame,
                  int channel = 0) {
    const qint64 frames = static_cast<qint64>(samples.size()) / channels;
    double sum = 0.0;
    for (qint64 i = fromFrame; i < frames; ++i) {
        const double v = samples[static_cast<std::size_t>(i * channels + channel)];
        sum += v * v;
    }
    return std::sqrt(sum / static_cast<double>(frames - fromFrame));
}

inline double toDb(double ratio) {
    return 20.0 * std::log10(ratio);
}

/// 只開第一段的一組值。
inline EqValues oneBand(EqFilterType type, double hz, double gainDb, double q = 1.0,
                        double preampDb = 0.0) {
    EqValues values = flatValues();
    values.preampDb = preampDb;
    values.bands[0] = {true, type, hz, gainDb, q};
    return values;
}

/// 開著的共用設定與一個 prepare 好的處理器。
struct EqRig {
    std::shared_ptr<EqShared> shared = std::make_shared<EqShared>();
    std::unique_ptr<EqProcessor> processor;

    EqRig(const EqValues& values, bool enabled, quint32 rate, quint16 channels = 2) {
        shared->publish(values);
        shared->setEnabled(enabled);
        processor = std::make_unique<EqProcessor>(shared);
        processor->prepare(floatFormat(rate, channels));
    }

    /// 以 block 個樣本框為一個區塊處理（和引擎一樣只在 isActive 時呼叫）。
    void run(std::vector<double>& samples, int channels, qint64 block = 512) {
        const qint64 frames = static_cast<qint64>(samples.size()) / channels;
        for (qint64 start = 0; start < frames; start += block) {
            const qint64 count = std::min(block, frames - start);
            if (processor->isActive()) {
                processor->process(samples.data() + start * channels, count, channels);
            }
        }
    }
};

} // namespace auralis::test::dsp
