#pragma once

#include <auralis/audio_output.h>
#include <auralis/rate_converter.h>

#include <QString>

#include <atomic>
#include <memory>
#include <thread>

namespace auralis::app {

/// 離線算圖（AC-26-2）的輸出：收下播放引擎送出的資料。
class OfflineSink {
public:
    virtual ~OfflineSink() = default;
    /// 引擎開「裝置」時（play() 的呼叫端執行緒）：輸出的格式。不收時回傳 Error，引擎不開始播。
    virtual Result<bool> begin(const AudioFormat& format) = 0;
    /// frames 個樣本框（begin() 的格式，不含引擎補的靜音）。在後端自己的一般執行緒呼叫，
    /// 可以 I/O。寫不出去時回傳 false，後端停止取資料、playbackError() 回報 error()。
    virtual bool write(const std::byte* data, qint64 frames) = 0;
    /// write() 失敗的原因。
    virtual QString error() const = 0;
};

/// 不開裝置的輸出後端：在一般執行緒盡快向引擎要資料，只把真正來自曲目的部分交給 OfflineSink，
/// 引擎補的靜音（緩衝暫時沒資料時）丟掉，所以輸出就是處理鏈的輸出、不受解碼速度影響。
/// 引擎的即時路徑規則不變（render 照舊不配置、不加鎖）；這個後端的執行緒不是即時執行緒，
/// 寫檔在這裡做。
class OfflineBackend final : public IOutputBackend, public DeviceCapsSource {
public:
    /// sink 要活得比後端久。
    explicit OfflineBackend(OfflineSink& sink);
    ~OfflineBackend() override;

    QString name() const override;
    /// 只開一次：同一首中途要換格式（重開裝置）時拒絕，離線算圖一個檔只有一種格式。
    Result<AudioFormat> open(const AudioFormat& requested) override;
    Result<bool> start(IRenderSource& source) override;
    /// 等執行緒把手上的那一段交給 OfflineSink 才回傳。
    void stop() noexcept override;
    void close() noexcept override;
    std::optional<OutputError> playbackError() const override;
    /// 回報給轉換器的能力：PCM 44.1–768 kHz、32 位元，原生 DSD64–DSD512（輸出格式由轉換器
    /// 自己的設定決定，不受某一台裝置限制）。
    DeviceCaps deviceCaps(quint16 channels) override;

    /// 已交給 OfflineSink 的樣本框數。
    qint64 writtenFrames() const noexcept { return m_written.load(std::memory_order_acquire); }

private:
    void run(IRenderSource* source);

    OfflineSink& m_sink;
    AudioFormat m_format;
    bool m_opened = false;
    std::unique_ptr<std::byte[]> m_period;
    qint64 m_periodFrames = 0;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_failed{false};
    std::atomic<qint64> m_written{0};
};

} // namespace auralis::app
