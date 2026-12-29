// 播放引擎的 DSD 重新調變（US-31）：DSD → 浮點 PCM（DsdToPcm）→ 處理器 → 音量 → 轉換器（調變）→
// DSD 包裝器（DoP、原生 DSD）→ 緩衝。使用者開了設定、轉換器收 DSD 解出來的 PCM、
// 裝置收更高的 DSD 速率時才走這條路，其他 DSD 照原本的分支直通。
// 都在解碼執行緒或 play() 的呼叫端執行緒；開裝置時配好緩衝，produceRemodulated() 不配置記憶體。
#include "audio/playback_engine.h"

#include <QLoggingCategory>

#include <algorithm>

Q_DECLARE_LOGGING_CATEGORY(lcEngine)

namespace auralis::core {

bool PlaybackEngine::canRemodulate() const {
    // 「轉 PCM」時不重新調變：調變過的 DSD 再轉回 PCM 沒有意義
    return m_rate.converter && !m_rate.failed.load(std::memory_order_acquire) && m_dsdToPcm &&
           m_dsdSink && !m_dsdSink->convertsToPcm() && m_rate.converter->acceptsDsdSource();
}

PlaybackEngine::OutputPlan PlaybackEngine::planDsdOutput(const AudioFormat& source) {
    OutputPlan plan;
    plan.output = source;
    plan.state =
        m_rate.converter ? RateConversionStatus::State::Dsd : RateConversionStatus::State::Off;
    if (!canRemodulate()) {
        return plan;
    }
    const auto pcm = m_rate.converter->pcmForDsdSource(DsdFormat::from(source), m_rate.caps);
    if (!pcm || pcm->rate == 0 || pcm->dsdRate != 0 || pcm->channels != source.channels) {
        return plan;
    }
    const auto out = m_rate.converter->outputFormat(*pcm, m_rate.caps);
    // 只往更高的 DSD 速率調變：相同或更低時直通，不白白多一次失真。不是整數倍的
    // （48 kHz 族的 DSD 對 44.1 kHz 族的速率）也直通。裝置收不下的、這次播放中開不了的也直通
    if (!out || out->rate != 0 || out->bits != 1 || out->container != 32 ||
        out->channels != source.channels || out->dsdRate <= source.dsdRate ||
        out->dsdRate % source.dsdRate != 0 || !m_rate.caps.dsdRates.contains(out->dsdRate) ||
        *out == m_rate.rejectedRemodulation) {
        return plan;
    }
    plan.output = *out;
    plan.pcm = *pcm;
    plan.convert = true;
    plan.state = RateConversionStatus::State::DsdRemodulated;
    return plan;
}

bool PlaybackEngine::prepareRemodulation(const OutputPlan& plan, Status& status,
                                         qint64& outputChunkFrames) {
    const auto fallBack = [&](const Error& error) {
        // 這次播放不再試同一個格式：不然之後每首都計畫重新調變、重開裝置，直通就接不起來
        m_rate.rejectedRemodulation = plan.output;
        qCWarning(lcEngine).noquote() << "DSD 重新調變準備失敗，這首直通：" << error.message;
        return false;
    };
    if (auto opened = m_dsdToPcm->open(DsdFormat::from(status.sourceFormat), plan.pcm.rate);
        !opened) {
        return fallBack(opened.error());
    }
    auto wrapped = m_dsdSink->open(DsdFormat::from(plan.output));
    if (!wrapped) {
        return fallBack(wrapped.error());
    }
    if (!startConverter(plan.pcm, plan.output)) {
        return false; // 記成轉換器錯誤：上層關掉它、通知，再從目前位置以直通重開（AC-20-7）
    }
    // 一個 DSD 區塊會變成好幾個 PCM 區塊：緩衝要有整個來源區塊轉出來的空間才解下一塊，
    // 預填時後端還沒在送，等不到空間
    const qint64 pcmFrames = m_dsdToPcm->maxOutputFrames(kChunkFrames);
    m_rate.pcmBuffer.assign(static_cast<std::size_t>(pcmFrames * plan.pcm.channels), 0.0);
    m_rate.chunkFrames = (pcmFrames + kChunkFrames - 1) / kChunkFrames * m_rate.capacity;
    m_rate.converting = true;
    m_rate.remodulating = true;
    m_rate.pcm = plan.pcm;
    m_rate.dsdOutput = plan.output;
    // 調變後的位元流不能調音量：音量在轉換器之前以 PCM 處理（AC-31-3）
    m_volume.prepare(plan.pcm);
    status.volumeAvailable = true;
    status.outputFormat = wrapped.value();
    outputChunkFrames = m_dsdSink->maxOutputFrames(m_rate.chunkFrames);
    return true;
}

void PlaybackEngine::produceRemodulated(qint64 frames) {
    const int channels = m_rate.pcm.channels;
    const qint64 total = m_dsdToPcm->convert(m_readBuffer.data(), frames, m_rate.pcmBuffer.data());
    for (qint64 done = 0; done < total;) {
        const qint64 n = std::min(kChunkFrames, total - done);
        double* samples = m_rate.pcmBuffer.data() + done * channels;
        processBeforeModulator(samples, n, channels);
        // 出錯時停止送出、等上層重開；要求停止時迴圈自己會結束
        if (!convertChunk(samples, n, channels)) {
            return;
        }
        done += n;
    }
}

void PlaybackEngine::processBeforeModulator(double* samples, qint64 frames, int channels) {
    for (const auto& processor : m_processors) {
        if (processor->isActive()) {
            processor->process(samples, frames, channels);
        }
    }
    if (m_volume.isMuted()) {
        std::fill_n(samples, frames * channels, 0.0);
    } else if (m_volume.isActive()) {
        m_volume.process(samples, frames, channels);
    }
}

void PlaybackEngine::resetConversion() {
    m_rate.converter->reset();
    if (!m_rate.remodulating) {
        return;
    }
    // 重新開啟同一個組合：濾波歷史回到靜音碼。開裝置時開得了，這裡不會失敗
    if (auto opened = m_dsdToPcm->open(DsdFormat::from(m_status.sourceFormat), m_rate.pcm.rate);
        !opened) {
        failConverter(opened.error().message);
    }
}

} // namespace auralis::core
