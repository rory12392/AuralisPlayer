// 播放引擎開裝置：依曲目格式準備處理器、取樣率轉換器或 DSD 包裝器，開裝置、配置緩衝與靜音。
// play() 的呼叫端執行緒或解碼執行緒（換格式時）呼叫，音訊執行緒沒在跑；
// padSilence() 例外（即時路徑）。
#include "audio/playback_engine.h"

#include <QCoreApplication>

#include <algorithm>
#include <cstring>

namespace auralis::core {

namespace {

/// 環形緩衝的長度（秒）：要蓋過介面卡頓、掃描等造成的解碼延遲。
constexpr int kBufferMilliseconds = 500;

/// 處理器以外、輸出端改變訊號的原因（AC-02-3）：裝置不收浮點時浮點被轉成整數（有損格式在獨占模式）、
/// 後端（共享模式）。都在處理器、升頻與音量之後發生，所以排在原因的最後（T-194）。
/// DSD 包裝器轉 PCM 發生在處理器之前，另外記在 dsdReason。
QStringList pathReasons(const PlaybackEngine::Status& status, const IOutputBackend& backend,
                        const DsdSink* dsdSink) {
    QStringList reasons;
    if (dsdSink == nullptr && status.outputFormat.isFloat && !status.deviceFormat.isFloat) {
        reasons << QCoreApplication::translate("PlaybackEngine", "浮點轉成 %1 bit 整數")
                       .arg(status.deviceFormat.bits);
    }
    if (const QString change = backend.signalChange(); !change.isEmpty()) {
        reasons << change;
    }
    return reasons;
}

} // namespace

void PlaybackEngine::setDsdSink(std::shared_ptr<DsdSink> sink) {
    m_dsdSink = std::move(sink);
}

Result<PlaybackEngine::Status> PlaybackEngine::openOutput(const AudioFormat& sourceFormat,
                                                          const TrackRef& track,
                                                          IOutputBackend& backend) {
    m_dsdPathRejected = false;
    Status status;
    status.sourceFormat = sourceFormat;
    status.outputFormat = sourceFormat;
    status.backend = backend.name();

    qint64 outputChunkFrames = kChunkFrames;
    std::shared_ptr<DsdSink> dsdSink;
    OutputPlan plan;
    const DsdFormat dsd = DsdFormat::from(sourceFormat);
    if (dsd.isValid()) {
        // DSD 不經過轉換器；DoP、原生 DSD 也不經處理器（任何改動都會把位元流變成噪音），
        // 轉 PCM 的輸出可以經處理器（ReplayGain 除外）與音量
        if (!m_dsdSink) {
            return Error{QStringLiteral("沒有 DSD 包裝器（進階輸出模組未啟用）"), 0,
                         QStringLiteral("PlaybackEngine::play")};
        }
        if (auto checked = checkDsdPath(backend); !checked) {
            return checked.error();
        }
        auto opened = m_dsdSink->open(dsd);
        if (!opened) {
            return opened.error();
        }
        status.outputFormat = opened.value();
        outputChunkFrames = m_dsdSink->maxOutputFrames(kChunkFrames);
        dsdSink = m_dsdSink;
        status.volumeAvailable = prepareDsdVolume(status.outputFormat, outputChunkFrames);
        replaceProcessors(status.outputFormat, track, true, status.volumeAvailable);
        plan.output = status.outputFormat;
        plan.state = m_converter ? RateConversionStatus::State::Dsd : plan.state;
        m_converting = false;
    } else {
        queryDeviceCaps(backend, sourceFormat.channels);
        auto prepared = preparePcmOutput(sourceFormat, backend, status, outputChunkFrames);
        if (!prepared) {
            return prepared.error();
        }
        plan = prepared.value();
        if (plan.state == RateConversionStatus::State::ToDsd) {
            dsdSink = m_dsdSink; // 調變成 DSD：轉換器之後接 DSD 包裝器（同 US-04 的 DSD 路徑）
        }
        replaceProcessors(sourceFormat, track, false, false);
    }

    // 以轉換後的格式開不了（例：裝置在高取樣率只收較低的位元數）：這首退回原取樣率重開，升頻對
    // 這首不作用，不當成不能播；同一次播放裡之後的曲目也不再試這個格式（planOutput）
    const auto openDevice = [&]() -> Result<AudioFormat> {
        auto opened = backend.open(status.outputFormat);
        if (opened || dsdSink || !m_converting ||
            backend.lastErrorKind() != OutputErrorKind::FormatNotSupported) {
            return opened;
        }
        m_rejectedOutput = status.outputFormat;
        m_converting = false;
        plan = OutputPlan{sourceFormat, false, RateConversionStatus::State::NotHigher};
        status.outputFormat = sourceFormat;
        m_volume.prepare(sourceFormat);
        outputChunkFrames = kChunkFrames;
        return backend.open(sourceFormat);
    };
    auto device = openDevice();
    if (!device) {
        return device.error();
    }
    if (!dsdSink && m_converter && m_caps.rates.isEmpty()) {
        // 開了才知道能力的後端（ASIO 外掛：不為了問能力另外 init 驅動）：開了之後再問一次，
        // 目標格式不同就在開始播放前以新格式重開一次（T-143）。之後同一個裝置的能力由後端記住，
        // 換曲時開裝置前就問得到，不再重開
        queryDeviceCaps(backend, sourceFormat.channels);
        if (!m_caps.rates.isEmpty() && !(planOutput(sourceFormat).output == plan.output)) {
            backend.close();
            auto replanned = preparePcmOutput(sourceFormat, backend, status, outputChunkFrames);
            if (!replanned) {
                return replanned.error();
            }
            plan = replanned.value();
            if (plan.state == RateConversionStatus::State::ToDsd) {
                dsdSink = m_dsdSink;
            }
            device = openDevice();
            if (!device) {
                return device.error();
            }
        }
    }
    status.deviceFormat = device.value();
    status.pathReasons = pathReasons(status, backend, dsdSink.get());
    status.dsdReason = dsdSink ? dsdSink->reason() : QString();
    applyPlan(status, plan);
    m_activeDsdSink = std::move(dsdSink);

    // 播放中不再配置：緩衝都在這裡一次配好
    const int outputFrameBytes = status.outputFormat.bytesPerFrame();
    const qint64 bufferFrames = framesPerSecond(status.outputFormat) * kBufferMilliseconds / 1000;
    const qint64 minFrames = outputChunkFrames * 4;
    m_ring = std::make_unique<RingBuffer>(static_cast<std::size_t>(
        (bufferFrames > minFrames ? bufferFrames : minFrames) * outputFrameBytes));
    m_readBuffer.assign(static_cast<std::size_t>(kChunkFrames * sourceFormat.bytesPerFrame()),
                        std::byte{0});
    if (m_activeDsdSink) {
        m_dsdBuffer.assign(static_cast<std::size_t>(outputChunkFrames * outputFrameBytes),
                           std::byte{0});
    } else {
        m_floatBuffer.assign(static_cast<std::size_t>(kChunkFrames * sourceFormat.channels), 0.0);
        // 處理器設定改變時重做緩衝的接續處交叉淡化（輸出格式的舊資料＋兩份浮點）
        const qint64 fade = framesPerSecond(status.outputFormat) * kRedoFadeMs / 1000;
        m_fadeOld.assign(static_cast<std::size_t>(fade * outputFrameBytes), std::byte{0});
        m_fadeFloat.assign(static_cast<std::size_t>(fade * status.outputFormat.channels * 2), 0.0);
    }
    m_fadeFrames = 0;
    m_fadePos = 0;
    m_outputFrameBytes = outputFrameBytes;
    // 輸出監看：送到裝置的是 PCM 才給資料（DSD 轉 PCM 是 PCM）；DoP、原生 DSD 直通與轉換器調變成
    // DSD 只回報沒有資料（AC-23-4，D-233）
    using MonitorKind = OutputMonitorImpl::Kind;
    MonitorKind monitorKind = MonitorKind::Pcm;
    if (m_activeDsdSink) {
        monitorKind = m_converting                       ? MonitorKind::ConverterDsd
                      : m_activeDsdSink->convertsToPcm() ? MonitorKind::Pcm
                                                         : MonitorKind::DsdPassthrough;
    }
    m_monitor.configure(monitorKind, status.outputFormat,
                        static_cast<qint64>(m_ring->capacity()) / outputFrameBytes);
    prepareSilence();
    {
        const std::lock_guard lock(m_stateMutex);
        m_status = status;
    }
    return status;
}

Result<PlaybackEngine::OutputPlan> PlaybackEngine::preparePcmOutput(const AudioFormat& sourceFormat,
                                                                    const IOutputBackend& backend,
                                                                    Status& status,
                                                                    qint64& outputChunkFrames) {
    OutputPlan plan = planOutput(sourceFormat);
    const bool toDsd = plan.state == RateConversionStatus::State::ToDsd;
    if (toDsd) {
        if (auto checked = checkDsdOutput(plan.output, backend); !checked) {
            return checked.error();
        }
    }
    m_converting = plan.convert && startConverter(sourceFormat, plan.output);
    if (!m_converting && plan.convert) {
        // 轉換器準備失敗：裝置以原取樣率開，但不送資料（canProduce 不成立），等上層看到錯誤
        // 關掉轉換器、通知，再從目前位置重開
        plan = OutputPlan{sourceFormat, false, RateConversionStatus::State::NotHigher};
    }
    status.outputFormat = plan.output;
    // 音量接在轉換器之後，用輸出的格式（斜坡長度以輸出取樣率算）
    m_volume.prepare(status.outputFormat);
    outputChunkFrames = m_converting ? m_convertCapacity : kChunkFrames;
    if (m_converting && toDsd) {
        // 調變成 DSD：轉換器的 DSD 框經包裝器（DoP、原生 DSD）交給後端；調變後的位元流不能調音量，
        // 音量在轉換器之前以來源格式處理（AC-28-4）
        auto opened = m_dsdSink->open(DsdFormat::from(plan.output));
        if (!opened) {
            m_dsdPathRejected = true;
            return opened.error();
        }
        m_dsdOutput = plan.output;
        status.outputFormat = opened.value();
        m_volume.prepare(sourceFormat);
        outputChunkFrames = m_dsdSink->maxOutputFrames(m_convertCapacity);
    }
    return plan;
}

Result<bool> PlaybackEngine::checkDsdPath(const IOutputBackend& backend) {
    // 不改變位元流的包裝器（DoP、原生 DSD）要位元完美的路徑：經混音器（共享模式）DoP 封包
    // 會變成噪音，所以不開裝置、不送出，由上層跳過這首（模組還沒把包裝器換成轉 PCM 時）
    const QString change = backend.signalChange();
    if (change.isEmpty() || !m_dsdSink || !m_dsdSink->reason().isEmpty()) {
        return true;
    }
    m_dsdPathRejected = true;
    return Error{QCoreApplication::translate("PlaybackEngine",
                                             "%1會改動 DSD 位元流，請把 DSD 輸出改成「轉 PCM」")
                     .arg(change),
                 0, QStringLiteral("PlaybackEngine::play")};
}

void PlaybackEngine::prepareSilence() {
    // 解碼執行緒、音訊執行緒沒在跑：可以配置。DSD 轉一個區塊的靜音碼（整數個 DSD 樣本框，
    // 不記狀態的包裝器轉出的封包會依序重複，例：DoP 的標記 0x05、0xFA）
    m_silence.clear();
    m_silenceFrames = 0;
    m_ringFramesOut = 0;
    m_silencePhase = 0;
    if (!m_activeDsdSink) {
        return;
    }
    std::memset(m_readBuffer.data(), 0x69, m_readBuffer.size());
    // 調變成 DSD 時讀檔的緩衝是 PCM 的大小：靜音碼的框數以放得下的 DSD 框與包裝器的緩衝為限
    const qint64 dsdFrames = m_converting ? std::min({kChunkFrames, m_convertCapacity,
                                                      static_cast<qint64>(m_readBuffer.size()) /
                                                          std::max(1, m_dsdOutput.bytesPerFrame())})
                                          : kChunkFrames;
    const qint64 frames =
        m_activeDsdSink->convert(m_readBuffer.data(), dsdFrames, m_dsdBuffer.data());
    m_silence.assign(m_dsdBuffer.begin(), m_dsdBuffer.begin() + frames * m_outputFrameBytes);
    m_silenceFrames = frames;
}

void PlaybackEngine::padSilence(std::byte* dest, std::size_t bytes) noexcept {
    // 即時路徑：只複製開裝置時準備好的靜音，不配置
    if (m_silenceFrames == 0) {
        std::memset(dest, 0, bytes);
        return;
    }
    const auto frameBytes = static_cast<std::size_t>(m_outputFrameBytes);
    while (bytes > 0) {
        const std::size_t room =
            static_cast<std::size_t>(m_silenceFrames - m_silencePhase) * frameBytes;
        const std::size_t n = std::min(bytes, room);
        std::memcpy(dest, m_silence.data() + m_silencePhase * m_outputFrameBytes, n);
        dest += n;
        bytes -= n;
        m_silencePhase = (m_silencePhase + static_cast<qint64>(n / frameBytes)) % m_silenceFrames;
    }
}

} // namespace auralis::core
