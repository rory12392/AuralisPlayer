#include "soxr_converter.h"

#include <soxr.h>

#include <cmath>
#include <cstring>
#include <exception>

namespace auralis::plugin::upsampler {

namespace {

/// 預熱送幾段最大長度的靜音：第一段填滿濾波器的前置區，之後幾段讓各級 FIFO 長到穩定的大小。
constexpr int kPrimeChunks = 4;

} // namespace

SoxrConverter::SoxrConverter(std::uint32_t inputRate, std::uint32_t outputRate, unsigned channels)
    : m_inputRate(inputRate), m_outputRate(outputRate), m_channels(channels) {
    if (inputRate == 0 || outputRate == 0 || channels == 0) {
        setError("取樣率或聲道數不對");
        return;
    }
    const double ratio = static_cast<double>(outputRate) / inputRate;
    m_maxOutFrames = static_cast<std::int64_t>(std::ceil(kMaxChunkFrames * ratio)) + 64;
    m_zeros.assign(static_cast<std::size_t>(kMaxChunkFrames) * channels, 0.0);
    m_primeOut.assign(static_cast<std::size_t>(m_maxOutFrames) * channels, 0.0);
    m_workerOut.assign(m_primeOut.size(), 0.0);

    for (soxr*& instance : m_instances) {
        instance = createInstance();
        if (instance == nullptr || !prime(instance, m_primeOut)) {
            return;
        }
    }
    // 兩個實例的預熱一樣，延遲也一樣；soxr_delay 是「還沒輸出的框數」，預熱的靜音都在裡面
    m_latency = static_cast<std::int64_t>(std::llround(soxr_delay(m_instances[0])));
    m_worker = std::thread([this] { spareWorker(); });
    m_ok = true;
}

SoxrConverter::~SoxrConverter() {
    if (m_worker.joinable()) {
        m_spare.store(kStop, std::memory_order_release);
        m_spare.notify_one();
        m_worker.join();
    }
    for (soxr* instance : m_instances) {
        if (instance != nullptr) {
            soxr_delete(instance);
        }
    }
}

soxr* SoxrConverter::createInstance() {
    // 品質：VHQ（28 位元精度、線性相位、通帶滾降 ≤ 0.01 dB），AC-20-2 的量測見測試
    const soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT64_I, SOXR_FLOAT64_I);
    const soxr_quality_spec_t quality = soxr_quality_spec(SOXR_VHQ, 0);
    // 單執行緒：解碼執行緒自己算，不讓 soxr 另開執行緒
    const soxr_runtime_spec_t runtime = soxr_runtime_spec(1);
    soxr_error_t err = nullptr;
    soxr* instance =
        soxr_create(m_inputRate, m_outputRate, m_channels, &err, &io, &quality, &runtime);
    if (err != nullptr) {
        setError(err);
        if (instance != nullptr) {
            soxr_delete(instance);
        }
        return nullptr;
    }
    return instance;
}

bool SoxrConverter::prime(soxr* instance, std::vector<double>& scratch) {
    for (int i = 0; i < kPrimeChunks; ++i) {
        std::size_t idone = 0;
        std::size_t odone = 0;
        const soxr_error_t err =
            soxr_process(instance, m_zeros.data(), static_cast<std::size_t>(kMaxChunkFrames),
                         &idone, scratch.data(), static_cast<std::size_t>(m_maxOutFrames), &odone);
        if (err != nullptr) {
            setError(err);
            return false;
        }
    }
    return true;
}

void SoxrConverter::spareWorker() {
    for (;;) {
        m_spare.wait(kSpareReady, std::memory_order_acquire);
        int state = m_spare.load(std::memory_order_acquire);
        if (state == kStop) {
            return;
        }
        if (state != kSpareDirty) {
            // kSpareFailed：準備失敗過，等 reset 自己處理（不再重試，避免空轉）
            m_spare.wait(state, std::memory_order_acquire);
            continue;
        }
        // 解碼執行緒在 kSpareDirty 時不換實例，所以這時讀 m_active 是安全的
        soxr* spare = m_instances[static_cast<std::size_t>(1 - m_active)];
        const bool ready = soxr_clear(spare) == nullptr && prime(spare, m_workerOut);
        int expected = kSpareDirty;
        // 結束要求可能在準備中途進來：那時交換失敗，下一圈看到 kStop 就離開
        m_spare.compare_exchange_strong(expected, ready ? kSpareReady : kSpareFailed,
                                        std::memory_order_acq_rel);
    }
}

bool SoxrConverter::process(const double* in, std::int64_t inFrames, double* out,
                            std::int64_t outCapacity, std::int64_t& consumed,
                            std::int64_t& produced) noexcept {
    consumed = 0;
    produced = 0;
    if (m_drained) {
        reset();
    }
    // 一次最多用掉 kMaxChunkFrames 框、寫出預熱時的長度，soxr 的 FIFO 才不會比預熱時大
    const std::int64_t ilen = inFrames < kMaxChunkFrames ? inFrames : kMaxChunkFrames;
    const std::int64_t olen = outCapacity < m_maxOutFrames ? outCapacity : m_maxOutFrames;
    std::size_t idone = 0;
    std::size_t odone = 0;
    const soxr_error_t err = soxr_process(m_instances[static_cast<std::size_t>(m_active)], in,
                                          static_cast<std::size_t>(ilen), &idone, out,
                                          static_cast<std::size_t>(olen), &odone);
    if (err != nullptr) {
        setError(err);
        return false;
    }
    consumed = static_cast<std::int64_t>(idone);
    produced = static_cast<std::int64_t>(odone);
    return true;
}

bool SoxrConverter::drain(double* out, std::int64_t outCapacity, std::int64_t& produced) noexcept {
    produced = 0;
    std::size_t odone = 0;
    // 輸入是 NULL＝曲尾：soxr 補零推出濾波器裡剩下的樣本，總輸出剛好是輸入框數 × 比率加上延遲
    const soxr_error_t err =
        soxr_process(m_instances[static_cast<std::size_t>(m_active)], nullptr, 0, nullptr, out,
                     static_cast<std::size_t>(outCapacity), &odone);
    m_drained = true;
    if (err != nullptr) {
        setError(err);
        return false;
    }
    produced = static_cast<std::int64_t>(odone);
    return true;
}

void SoxrConverter::reset() noexcept {
    m_drained = false;
    if (m_spare.load(std::memory_order_acquire) == kSpareReady) {
        m_active = 1 - m_active;
        m_spare.store(kSpareDirty, std::memory_order_release);
        m_spare.notify_one();
        return;
    }
    // 備用的還沒準備好（連續兩次 reset 間隔太短，或準備失敗）：在這裡直接清，這時會配置記憶體。
    // 只在很少見的情況走到；清不成功時讓下一次 process 回報 soxr 的錯誤
    soxr* active = m_instances[static_cast<std::size_t>(m_active)];
    try {
        if (soxr_clear(active) == nullptr) {
            prime(active, m_primeOut);
        }
    } catch (const std::exception&) {
        setError("清除濾波狀態失敗");
    } catch (...) {
        setError("清除濾波狀態失敗");
    }
}

void SoxrConverter::setError(const char* message) noexcept {
    const std::size_t length = std::strlen(message);
    const std::size_t n = length < m_error.size() - 1 ? length : m_error.size() - 1;
    std::memcpy(m_error.data(), message, n);
    m_error[n] = '\0';
}

} // namespace auralis::plugin::upsampler
