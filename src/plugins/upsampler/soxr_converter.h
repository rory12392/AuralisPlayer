#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

// soxr.h 的 soxr_t 是指標型別，這裡只用前向宣告，外掛的其他檔不必 include soxr.h
struct soxr;

namespace auralis::plugin::upsampler {

/// 用 libsoxr 的取樣率轉換器（US-20 AC-20-1、AC-20-2）。對應外掛 SDK 的 AuralisRateConverter。
///
/// 解碼執行緒的函式（process、drain、reset、latencyFrames）不配置記憶體、不加鎖、不 I/O：
/// - soxr 的 soxr_clear 會釋放再重新配置，所以 reset 不呼叫它：建立時準備兩個 soxr 實例，
///   reset 換成備用的那個，用過的交給背景執行緒重新準備（只用原子變數交接）。
/// - 每個實例建立後先「預熱」：送幾段最大長度的靜音進去並取出輸出，soxr 內部的 FIFO 在這時就
///   長到最大，播放中不會再擴充；預熱留在濾波器裡的是靜音，所以延遲是確定的整數框數
///   （輸入的第一框在輸出裡晚 latencyFrames() 框出現），曲尾的 drain 把這段延遲推出來。
/// 同一個物件同一時間只有一條執行緒呼叫（主程式保證）。
class SoxrConverter {
public:
    /// 一次 process 最多用掉的輸入框數；預熱也用這個長度，FIFO 才夠大。
    static constexpr std::int64_t kMaxChunkFrames = 8192;

    /// 建立失敗時 error() 有原因、ok() 為 false。非即時執行緒（配置記憶體、建執行緒）。
    SoxrConverter(std::uint32_t inputRate, std::uint32_t outputRate, unsigned channels);
    ~SoxrConverter();
    SoxrConverter(const SoxrConverter&) = delete;
    SoxrConverter& operator=(const SoxrConverter&) = delete;

    bool ok() const noexcept { return m_ok; }
    const char* error() const noexcept { return m_error.data(); }

    /// 從 in（inFrames 框）轉出最多 outCapacity 框；回傳 false 時 error() 有原因。解碼執行緒。
    bool process(const double* in, std::int64_t inFrames, double* out, std::int64_t outCapacity,
                 std::int64_t& consumed, std::int64_t& produced) noexcept;
    /// 曲尾推出剩下的樣本（重複呼叫到 produced 為 0）。解碼執行緒。
    bool drain(double* out, std::int64_t outCapacity, std::int64_t& produced) noexcept;
    /// 清掉濾波狀態：換成已經準備好的備用實例。解碼執行緒。
    void reset() noexcept;
    /// 輸出框數的延遲（建立時決定，之後不變）。
    std::int64_t latencyFrames() const noexcept { return m_latency; }

private:
    enum SpareState : int { kSpareReady = 0, kSpareDirty = 1, kSpareFailed = 2, kStop = 3 };

    soxr* createInstance();
    bool prime(soxr* instance, std::vector<double>& scratch);
    void spareWorker();
    void setError(const char* message) noexcept;

    std::uint32_t m_inputRate;
    std::uint32_t m_outputRate;
    unsigned m_channels;
    /// 一次 process 最多寫出的框數（kMaxChunkFrames 轉出來的量加上餘量）。
    std::int64_t m_maxOutFrames = 0;
    std::int64_t m_latency = 0;
    bool m_ok = false;

    std::array<soxr*, 2> m_instances{};
    /// 解碼執行緒用的實例；備用的是另一個。只有解碼執行緒改它，而且只在備用的是 kSpareReady 時。
    int m_active = 0;
    /// 這個實例已經 drain 過（soxr 不能再收輸入），下一次 process 先 reset。
    bool m_drained = false;
    std::atomic<int> m_spare{kSpareReady};

    std::vector<double> m_zeros;
    /// 預熱用的輸出緩衝：建立時用 m_primeOut，背景執行緒用 m_workerOut，兩條執行緒不共用。
    std::vector<double> m_primeOut;
    std::vector<double> m_workerOut;
    std::thread m_worker;
    std::array<char, 256> m_error{};
};

} // namespace auralis::plugin::upsampler
