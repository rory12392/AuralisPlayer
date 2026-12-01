// 播放引擎的取樣率轉換（US-20）：開裝置前決定輸出格式、在解碼執行緒經轉換器、曲尾與換格式前
// 推出群延遲、出錯時停止送出；以及處理器的建立（DSD 轉 PCM 的輸出也經處理器，ReplayGain 除外）。
// 處理順序：處理器（ReplayGain 100 → 等化器 200）→ 轉換器 → 音量（AC-21-7）。
// 都在解碼執行緒或 play() 的呼叫端執行緒（不是即時執行緒）：process、drain 之外可以配置。
#include "audio/playback_engine.h"

#include <QCoreApplication>

#include <algorithm>
#include <cstring>

namespace auralis::core {

namespace {

/// 轉換器一次寫出的框數比「區塊 × 倍率」多留的餘量（濾波器的延遲線一次吐出來時）。
constexpr qint64 kConvertMargin = 256;
/// DSD 轉 PCM 的輸出經的處理器只建權重大於 ReplayGain（100）的：DSD 不套用 ReplayGain。
constexpr int kDsdPcmMinOrder = 101;

/// 取樣率的 kHz 文字：44100 → 44.1、352800 → 352.8、96000 → 96。
QString khz(quint32 rate) {
    return QString::number(rate / 1000.0, 'g', 6);
}

} // namespace

void PlaybackEngine::queryDeviceCaps(IOutputBackend& backend, quint16 channels) {
    m_caps = {};
    if (!m_converter) {
        return; // 沒有轉換器時不問（獨占裝置要一個一個格式問系統）
    }
    if (auto* source = dynamic_cast<DeviceCapsSource*>(&backend)) {
        m_caps = source->deviceCaps(channels);
    }
}

PlaybackEngine::OutputPlan PlaybackEngine::planOutput(const AudioFormat& source) {
    OutputPlan plan;
    plan.output = source;
    if (!m_converter || m_converterFailed.load(std::memory_order_acquire)) {
        return plan;
    }
    plan.state = RateConversionStatus::State::NotHigher;
    const std::optional<AudioFormat> out = m_converter->outputFormat(source, m_caps);
    // 轉換器只能改取樣率與位元深度：聲道不同、不是 PCM、沒有比來源高的不採用
    // 這次播放中以這個格式開不了裝置的也不採用（openOutput 退回原取樣率）
    if (!out || !out->isValid() || out->dsdRate != 0 || out->channels != source.channels ||
        out->rate <= source.rate || *out == m_rejectedOutput) {
        return plan;
    }
    plan.output = *out;
    plan.convert = true;
    plan.state = RateConversionStatus::State::Converting;
    return plan;
}

bool PlaybackEngine::startConverter(const AudioFormat& input, const AudioFormat& output) {
    auto prepared = m_converter->prepare(input, output);
    if (!prepared) {
        failConverter(prepared.error().message);
        return false;
    }
    // 播放中 process 不配置：輸出的緩衝在這裡配好（一個來源區塊轉出來的量加上餘量）
    m_convertCapacity =
        kChunkFrames * output.rate / std::max<quint32>(1, input.rate) + 1 + kConvertMargin;
    m_convertBuffer.assign(static_cast<std::size_t>(m_convertCapacity * output.channels), 0.0);
    m_convertBytes.assign(static_cast<std::size_t>(m_convertCapacity * output.bytesPerFrame()),
                          std::byte{0});
    if (m_floatBuffer.size() < static_cast<std::size_t>(kChunkFrames * input.channels)) {
        m_floatBuffer.assign(static_cast<std::size_t>(kChunkFrames * input.channels), 0.0);
    }
    return true;
}

bool PlaybackEngine::convertChunk(qint64 frames) {
    const int channels = m_status.sourceFormat.channels;
    for (qint64 offset = 0; offset < frames;) {
        const RateConvertResult r =
            m_converter->process(m_floatBuffer.data() + offset * channels, frames - offset,
                                 m_convertBuffer.data(), m_convertCapacity);
        if (r.error != 0 || r.consumed < 0 || r.produced < 0 || r.produced > m_convertCapacity ||
            r.consumed > frames - offset) {
            failConverter(m_converter->lastError());
            return false;
        }
        if (r.consumed == 0 && r.produced == 0) {
            // 不吃也不吐：不能一直等下去，當成轉換器的錯誤
            failConverter(QCoreApplication::translate("PlaybackEngine", "取樣率轉換器沒有回應"));
            return false;
        }
        if (!writeConverted(r.produced)) {
            return false;
        }
        offset += r.consumed;
    }
    return true;
}

bool PlaybackEngine::drainConverter() {
    while (true) {
        const RateConvertResult r = m_converter->drain(m_convertBuffer.data(), m_convertCapacity);
        if (r.error != 0 || r.produced < 0 || r.produced > m_convertCapacity) {
            failConverter(m_converter->lastError());
            return false;
        }
        if (r.produced == 0) {
            return true;
        }
        if (!writeConverted(r.produced)) {
            return false;
        }
    }
}

bool PlaybackEngine::writeConverted(qint64 frames) {
    if (frames == 0) {
        return true;
    }
    const AudioFormat& format = m_status.outputFormat;
    // 等緩衝有一次寫出的空間（一個來源區塊可能分幾次轉出來）
    while (m_ring->writable() < static_cast<std::size_t>(frames * m_outputFrameBytes)) {
        if (m_stopDecoding.load(std::memory_order_acquire)) {
            return false;
        }
        std::this_thread::sleep_for(kFullWait);
    }
    if (m_volume.isMuted()) {
        // 0%：數位靜音（全 0，不加抖動）
        std::memset(m_convertBytes.data(), 0,
                    static_cast<std::size_t>(frames * format.bytesPerFrame()));
    } else {
        if (m_volume.isActive()) {
            m_volume.process(m_convertBuffer.data(), frames, format.channels);
        }
        fromDouble(m_convertBuffer.data(), format, frames, m_convertBytes.data(), m_dither);
    }
    writeToRing(m_convertBytes.data(), frames);
    return true;
}

void PlaybackEngine::failConverter(QString message) {
    if (message.isEmpty()) {
        message = QCoreApplication::translate("PlaybackEngine", "取樣率轉換器回報錯誤");
    }
    {
        const std::lock_guard lock(m_stateMutex);
        m_converterError = std::move(message);
    }
    // 緩衝裡剩下的照常送完；之後補的靜音是刻意的（上層會重開），不算欠載
    m_switching.store(true, std::memory_order_release);
    m_converterFailed.store(true, std::memory_order_release);
}

void PlaybackEngine::applyPlan(Status& status, const OutputPlan& plan) const {
    RateConversionStatus rate;
    rate.state = plan.state;
    rate.sourceRate =
        status.sourceFormat.rate > 0 ? status.sourceFormat.rate : status.sourceFormat.dsdRate;
    rate.outputRate =
        status.deviceFormat.rate > 0 ? status.deviceFormat.rate : status.deviceFormat.dsdRate;
    if (plan.state == RateConversionStatus::State::Converting ||
        plan.state == RateConversionStatus::State::NotHigher) {
        rate.deviceRates = m_caps.rates;
    }
    status.rate = rate;
    status.rateReason.clear();
    if (plan.convert) {
        status.rateReason = QCoreApplication::translate("PlaybackEngine", "升頻 %1 → %2 kHz")
                                .arg(khz(status.sourceFormat.rate), khz(plan.output.rate));
    }
}

void PlaybackEngine::replaceProcessors(const AudioFormat& format, const TrackRef& track, bool dsd,
                                       bool dsdToPcm) {
    // DoP、原生 DSD 不經處理器；轉 PCM 的輸出經等化器起的處理器（不套用 ReplayGain）
    std::vector<std::unique_ptr<IProcessor>> processors;
    if (!dsd) {
        processors = m_chain.createAll();
    } else if (dsdToPcm) {
        processors = m_chain.createAll(kDsdPcmMinOrder);
    }
    for (const auto& processor : processors) {
        processor->prepareTrack(format, track);
    }
    const std::lock_guard lock(m_stateMutex);
    m_processors.swap(processors);
}

} // namespace auralis::core
