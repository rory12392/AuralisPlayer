// 播放引擎的取樣率轉換（US-20）：開裝置前決定輸出格式、在解碼執行緒經轉換器、曲尾與換格式前
// 推出群延遲、出錯時停止送出；以及處理器的建立（DSD 轉 PCM 的輸出也經處理器，ReplayGain 除外）。
// 處理順序：處理器（ReplayGain 100 → 等化器 200）→ 轉換器 → 音量（AC-21-7）。
// 都在解碼執行緒或 play() 的呼叫端執行緒（不是即時執行緒）：process、drain 之外可以配置。
#include "audio/playback_engine.h"

#include <QCoreApplication>
#include <QLoggingCategory>

#include <algorithm>
#include <cstring>
#include <iterator>

Q_DECLARE_LOGGING_CATEGORY(lcEngine)

namespace auralis::core {

namespace {

/// 轉換器一次寫出的框數比「區塊 × 倍率」多留的餘量（濾波器的延遲線一次吐出來時）。
constexpr qint64 kConvertMargin = 256;
/// DSD 轉 PCM 的輸出經的處理器只建權重大於 ReplayGain（100）的：DSD 不套用 ReplayGain。
constexpr int kDsdPcmMinOrder = 101;
/// PCM 轉 DSD 時問包裝器的 DSD 位元率：DSD64、DSD128、DSD256、DSD512。
constexpr quint32 kDsdRates[] = {2822400, 5644800, 11289600, 22579200};
/// 核心送得出的 DSD 速率上限：不知道裝置能力時，轉換器回的 DSD 超過它就不採用（外掛違約）。
constexpr quint32 kMaxDsdRate = *std::max_element(std::begin(kDsdRates), std::end(kDsdRates));

/// 取樣率的 kHz 文字：44100 → 44.1、352800 → 352.8、96000 → 96。
QString khz(quint32 rate) {
    return QString::number(rate / 1000.0, 'g', 6);
}

/// rates 裡有比 source 高的同族取樣率（source 的 2 的次方倍）。
bool hasHigherFamilyRate(quint32 source, const QList<quint32>& rates) {
    return source > 0 && std::any_of(rates.begin(), rates.end(), [source](quint32 rate) {
               const quint32 ratio = rate / source;
               return rate > source && rate % source == 0 && (ratio & (ratio - 1)) == 0;
           });
}

} // namespace

void PlaybackEngine::queryDeviceCaps(IOutputBackend& backend, quint16 channels) {
    m_rate.caps = {};
    if (!m_rate.converter) {
        return; // 沒有轉換器時不問（獨占裝置要一個一個格式問系統）
    }
    if (auto* source = dynamic_cast<DeviceCapsSource*>(&backend)) {
        m_rate.caps = source->deviceCaps(channels);
    }
    // DSD 速率換成「經目前的包裝器收得下的」（PCM 轉 DSD 用）：DoP 看包成的 PCM 取樣率在不在
    // rates 裡，原生 DSD 看後端回報的。轉 PCM、沒有包裝器、會改動訊號的路徑（共享模式）時不收
    const QList<quint32> native = m_rate.caps.dsdRates;
    m_rate.caps.dsdRates.clear();
    if (!m_dsdSink || m_dsdSink->convertsToPcm() || !backend.signalChange().isEmpty()) {
        return;
    }
    for (const quint32 rate : kDsdRates) {
        auto opened = m_dsdSink->open(DsdFormat{rate, channels});
        if (!opened) {
            continue;
        }
        const AudioFormat& wrapped = opened.value();
        const bool accepted = wrapped.dsdRate != 0 ? native.contains(rate)
                                                   : m_rate.caps.rates.contains(wrapped.rate) &&
                                                         (m_rate.caps.maxBits == 0 ||
                                                          m_rate.caps.maxBits >= wrapped.bits);
        if (accepted) {
            m_rate.caps.dsdRates.append(rate);
        }
    }
}

Result<bool> PlaybackEngine::checkDsdOutput(const AudioFormat& output,
                                            const IOutputBackend& backend) {
    // 轉換器輸出 DSD 時：裝置收不下就照 AC-02-2 跳過這首（不自動降速），也不把調變過的 DSD 再轉回
    // PCM；DoP、原生 DSD 遇到會改動訊號的路徑由 checkDsdPath 擋
    const auto reject = [this](const QString& message) -> Result<bool> {
        m_dsdPathRejected = true;
        return Error{message, 0, QStringLiteral("PlaybackEngine::play")};
    };
    if (!m_dsdSink) {
        return reject(QCoreApplication::translate(
            "PlaybackEngine", "沒有 DSD 包裝器（進階輸出模組未啟用），無法送出 PCM 轉 DSD"));
    }
    if (m_dsdSink->convertsToPcm()) {
        return reject(QCoreApplication::translate(
            "PlaybackEngine",
            "PCM 轉 DSD 要以 DoP 或原生 DSD 送出，請把 DSD 輸出改成 DoP 或原生 DSD"));
    }
    if (auto checked = checkDsdPath(backend); !checked) {
        return checked;
    }
    // 後端什麼能力都沒回報（ASIO 這次執行還沒開過、舊外掛）是不知道、不是不收：照 DSD 格式開，
    // 裝置真的不收時由開裝置的 FormatNotSupported 照 AC-02-2 跳過（T-158）
    if (!m_rate.caps.dsdRates.contains(output.dsdRate) && !m_rate.caps.rates.isEmpty()) {
        return reject(QCoreApplication::translate("PlaybackEngine", "裝置不支援 DSD%1")
                          .arg(DsdFormat::from(output).multiplier()));
    }
    return true;
}

qint64 PlaybackEngine::converterLatency() const noexcept {
    if (!m_rate.converting) {
        return 0;
    }
    // 調變成 DSD 時延遲是 DSD 框，換成緩衝裡的框（DoP 一個 DSD 框包成兩框）
    const qint64 latency = m_rate.converter->latencyFrames();
    return m_activeDsdSink ? latency * framesPerSecond(m_status.outputFormat) /
                                 std::max<qint64>(1, framesPerSecond(m_rate.dsdOutput))
                           : latency;
}

PlaybackEngine::OutputPlan PlaybackEngine::planOutput(const AudioFormat& source) {
    OutputPlan plan;
    plan.output = source;
    if (!m_rate.converter || m_rate.failed.load(std::memory_order_acquire)) {
        return plan;
    }
    plan.state = RateConversionStatus::State::NotHigher;
    const std::optional<AudioFormat> out = m_rate.converter->outputFormat(source, m_rate.caps);
    // 不轉換的兩種原因分開（T-197）：轉換器不給格式而裝置有更高的同族取樣率、或給了不採用的
    // 格式是 Unsupported；給的格式不高於來源、或裝置本來就沒有更高的是 NotHigher
    if (!out) {
        if (hasHigherFamilyRate(source.rate, m_rate.caps.rates)) {
            plan.state = RateConversionStatus::State::Unsupported;
        }
        return plan;
    }
    // 轉換器只能改取樣率與位元深度，或調變成 DSD：聲道不同、PCM 沒有比來源高的不採用
    if (!out->isValid() || out->channels != source.channels) {
        plan.state = RateConversionStatus::State::Unsupported;
        return plan;
    }
    // 這次播放中以這個格式開不了裝置的也不採用（openOutput 退回原取樣率，NotHigher）；
    // 超過 DSD 速率上限而記下的照第一次的 Unsupported
    if (*out == m_rate.rejectedOutput) {
        if (out->dsdRate > kMaxDsdRate) {
            plan.state = RateConversionStatus::State::Unsupported;
        }
        return plan;
    }
    if (out->dsdRate != 0) {
        // PCM 轉 DSD：DSD 框的排法（rate 0、bits 1、container 32）；送不送得出由 openOutput 判斷
        if (out->rate != 0 || out->bits != 1 || out->container != 32) {
            plan.state = RateConversionStatus::State::Unsupported;
            return plan;
        }
        // 不知道能力時照 DSD 直接開（T-158），但超過核心的速率上限不開：當成不採用的格式，
        // 記成這次播放不再試的格式，警告只寫一次
        if (m_rate.caps.rates.isEmpty() && out->dsdRate > kMaxDsdRate) {
            qCWarning(lcEngine).noquote()
                << QStringLiteral("轉換器輸出 DSD 速率 %1 超過上限 %2，照原取樣率播")
                       .arg(out->dsdRate)
                       .arg(kMaxDsdRate);
            m_rate.rejectedOutput = *out;
            plan.state = RateConversionStatus::State::Unsupported;
            return plan;
        }
        plan.state = RateConversionStatus::State::ToDsd;
    } else if (out->rate <= source.rate) {
        return plan;
    } else {
        plan.state = RateConversionStatus::State::Converting;
    }
    plan.output = *out;
    plan.convert = true;
    return plan;
}

bool PlaybackEngine::startConverter(const AudioFormat& input, const AudioFormat& output) {
    auto prepared = m_rate.converter->prepare(input, output);
    if (!prepared) {
        failConverter(prepared.error().message);
        return false;
    }
    // 播放中 process 不配置：輸出的緩衝在這裡配好（一個來源區塊轉出來的量加上餘量）。
    // DSD 輸出以 DSD 框計（每聲道 4 位元組，放得進同樣框數的浮點緩衝）
    m_rate.capacity = kChunkFrames * framesPerSecond(output) / std::max<quint32>(1, input.rate) +
                      1 + kConvertMargin;
    m_rate.chunkFrames = m_rate.capacity;
    m_rate.buffer.assign(static_cast<std::size_t>(m_rate.capacity * output.channels), 0.0);
    m_rate.bytes.assign(static_cast<std::size_t>(m_rate.capacity * output.bytesPerFrame()),
                        std::byte{0});
    if (output.dsdRate != 0 && m_activeDsdSink && m_outputFrameBytes > 0) {
        // 同一個裝置接續、來源取樣率不同：包裝器的緩衝跟著一次轉出的框數放大（開裝置時另外配）
        const auto need = static_cast<std::size_t>(
            m_activeDsdSink->maxOutputFrames(m_rate.capacity) * m_outputFrameBytes);
        if (m_dsdBuffer.size() < need) {
            m_dsdBuffer.assign(need, std::byte{0});
        }
    }
    if (m_floatBuffer.size() < static_cast<std::size_t>(kChunkFrames * input.channels)) {
        m_floatBuffer.assign(static_cast<std::size_t>(kChunkFrames * input.channels), 0.0);
    }
    return true;
}

bool PlaybackEngine::convertChunk(const double* samples, qint64 frames, int channels) {
    for (qint64 offset = 0; offset < frames;) {
        const RateConvertResult r = m_rate.converter->process(
            samples + offset * channels, frames - offset, m_rate.buffer.data(), m_rate.capacity);
        if (r.error != 0 || r.consumed < 0 || r.produced < 0 || r.produced > m_rate.capacity ||
            r.consumed > frames - offset) {
            failConverter(m_rate.converter->lastError());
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
        const RateConvertResult r = m_rate.converter->drain(m_rate.buffer.data(), m_rate.capacity);
        if (r.error != 0 || r.produced < 0 || r.produced > m_rate.capacity) {
            failConverter(m_rate.converter->lastError());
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
    // 等緩衝有一次寫出的空間（一個來源區塊可能分幾次轉出來；DSD 是包裝後的框數）
    const qint64 ringFrames = m_activeDsdSink ? m_activeDsdSink->maxOutputFrames(frames) : frames;
    while (m_ring->writable() < static_cast<std::size_t>(ringFrames * m_outputFrameBytes)) {
        if (m_stopDecoding.load(std::memory_order_acquire)) {
            return false;
        }
        std::this_thread::sleep_for(kFullWait);
    }
    if (m_activeDsdSink) {
        // 轉換器輸出 DSD 框：經包裝器（DoP、原生 DSD）寫進緩衝；音量已在轉換器之前，不抖動
        const qint64 out = m_activeDsdSink->convert(
            reinterpret_cast<const std::byte*>(m_rate.buffer.data()), frames, m_dsdBuffer.data());
        writeToRing(m_dsdBuffer.data(), out);
        return true;
    }
    if (m_volume.isMuted()) {
        // 0%：數位靜音（全 0，不加抖動）
        std::memset(m_rate.bytes.data(), 0,
                    static_cast<std::size_t>(frames * format.bytesPerFrame()));
    } else {
        if (m_volume.isActive()) {
            m_volume.process(m_rate.buffer.data(), frames, format.channels);
        }
        fromDouble(m_rate.buffer.data(), format, frames, m_rate.bytes.data(), m_dither);
    }
    writeToRing(m_rate.bytes.data(), frames);
    return true;
}

void PlaybackEngine::failConverter(QString message) {
    if (message.isEmpty()) {
        message = QCoreApplication::translate("PlaybackEngine", "取樣率轉換器回報錯誤");
    }
    {
        const std::lock_guard lock(m_stateMutex);
        m_rate.error = std::move(message);
    }
    // 緩衝裡剩下的照常送完；之後補的靜音是刻意的（上層會重開），不算欠載
    m_requests.switching.store(true, std::memory_order_release);
    m_rate.failed.store(true, std::memory_order_release);
}

void PlaybackEngine::applyPlan(Status& status, const OutputPlan& plan) const {
    RateConversionStatus rate;
    rate.state = plan.state;
    rate.sourceRate =
        status.sourceFormat.rate > 0 ? status.sourceFormat.rate : status.sourceFormat.dsdRate;
    rate.outputRate =
        status.deviceFormat.rate > 0 ? status.deviceFormat.rate : status.deviceFormat.dsdRate;
    if (plan.state == RateConversionStatus::State::Converting ||
        plan.state == RateConversionStatus::State::NotHigher ||
        plan.state == RateConversionStatus::State::Unsupported) {
        rate.deviceRates = m_rate.caps.rates;
    }
    status.rateReason.clear();
    status.rateDetail.clear();
    if (plan.state == RateConversionStatus::State::ToDsd) {
        status.rateDetail = QStringLiteral("DSD%1").arg(DsdFormat::from(plan.output).multiplier());
        // 經 DoP 或原生 DSD 都回報調變出來的 DSD 位元率
        rate.outputRate = plan.output.dsdRate;
        status.rateReason = QCoreApplication::translate("PlaybackEngine", "PCM 轉 DSD（調變）");
    }
    if (plan.state == RateConversionStatus::State::DsdRemodulated) {
        // 三個速率寫在同一項（AC-31-2）；經 DoP 或原生 DSD 都回報調變出來的 DSD 位元率
        rate.outputRate = plan.output.dsdRate;
        rate.intermediateRate = plan.pcm.rate;
        status.rateDetail = QStringLiteral("DSD%1").arg(DsdFormat::from(plan.output).multiplier());
        status.rateReason =
            QCoreApplication::translate("PlaybackEngine", "DSD%1 → PCM %2 kHz → %3（重新調變）")
                .arg(DsdFormat::from(status.sourceFormat).multiplier())
                .arg(khz(plan.pcm.rate), status.rateDetail);
    }
    status.rate = rate;
    if (plan.state == RateConversionStatus::State::Converting) {
        status.rateReason = QCoreApplication::translate("PlaybackEngine", "升頻 %1 → %2 kHz")
                                .arg(khz(status.sourceFormat.rate), khz(plan.output.rate));
        status.rateDetail =
            QStringLiteral("%1 → %2 kHz").arg(khz(status.sourceFormat.rate), khz(plan.output.rate));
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
    // 前一首還在緩衝裡、還在聽：和換掉處理器在同一把鎖內留下它的清單，下一首的標記放進來之前
    // status() 才不會讀到下一首的
    if (!m_marks.empty()) {
        m_marks.back().status.processors = activeProcessors();
        m_marks.back().decoded = true;
    }
    m_processors.swap(processors);
}

} // namespace auralis::core
