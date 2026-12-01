#pragma once

#include <auralis/audio_processor.h>

#include <atomic>
#include <climits>
#include <mutex>
#include <vector>

namespace auralis::core {

/// ProcessorChain 的實作：保存模組註冊的工廠，播放每首曲目時建立一組新的處理器。
/// 也保存取樣率轉換器（同時最多一個）與它的世代：每次設定都換一個世代，PlaybackService 輪詢時
/// 比對開始播放時用的世代，知道要不要從目前位置重開。
class ProcessorChainImpl final : public ProcessorChain {
public:
    ProcessorChainImpl() = default;

    using ProcessorChain::add; // 不帶權重的版本（覆寫會遮住基底的同名函式）
    void add(std::shared_ptr<IProcessorFactory> factory, int order) override;
    void setRateConverter(std::shared_ptr<RateConverter> converter) override;
    void requestRedo() noexcept override;
    /// 重做要求的世代：每次 requestRedo() 加一。引擎與 PlaybackService 各自記下看過的值，
    /// 比對就知道有沒有新的要求（任何執行緒，只讀原子變數）。
    quint64 redoGeneration() const noexcept {
        return m_redoGeneration.load(std::memory_order_acquire);
    }
    /// 依排序權重各建立一個處理器（解碼執行緒；工廠回傳 nullptr 的略過）。
    /// 只建權重 >= minOrder 的（DSD 轉 PCM 不套用 ReplayGain，只建等化器起的）。
    std::vector<std::unique_ptr<IProcessor>> createAll(int minOrder = INT_MIN) const;

    /// 目前的轉換器與它的世代（任何非即時執行緒）。
    struct ConverterRef {
        std::shared_ptr<RateConverter> converter;
        quint64 generation = 0;
    };
    ConverterRef rateConverter() const;
    /// 轉換器回報錯誤時核心自己關掉它：目前還是 failed 才清掉（模組已經換成別的就不動）。
    /// 回傳有沒有清掉。
    bool clearRateConverter(const RateConverter* failed);

private:
    struct Entry {
        int order = 0;
        std::shared_ptr<IProcessorFactory> factory;
    };

    mutable std::mutex m_mutex;
    /// 依 order 由小到大排好；同 order 照註冊順序。
    std::vector<Entry> m_factories;
    std::shared_ptr<RateConverter> m_converter;
    quint64 m_converterGeneration = 0;
    std::atomic<quint64> m_redoGeneration{0};
};

} // namespace auralis::core
