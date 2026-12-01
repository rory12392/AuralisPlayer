// 升頻外掛測試的共用工具（T-130）：直接載入 AuralisUpsampler.dll、取 C 函式表，不經主程式。
#pragma once

#include <auralis_plugin/dsp.h>

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace auralis::test::upsampler {

/// 載入外掛 DLL（和主程式同樣的旗標：相依的 soxr.dll 從外掛資料夾找），取 dsp 能力表。
/// DLL 到測試行程結束都不卸載。
inline const AuralisPluginInfo& pluginInfo() {
    static const AuralisPluginInfo* info = [] {
        // LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 要反斜線的絕對路徑（CMake 給的是正斜線）
        std::wstring path = AURALIS_UPSAMPLER_DLL;
        for (wchar_t& c : path) {
            c = c == L'/' ? L'\\' : c;
        }
        HMODULE dll = LoadLibraryExW(
            path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dll == nullptr) {
            throw std::runtime_error("載入 AuralisUpsampler.dll 失敗：" +
                                     std::to_string(GetLastError()));
        }
        auto entry = reinterpret_cast<AuralisPluginEntry2Fn>(
            GetProcAddress(dll, AURALIS_PLUGIN_ENTRY2_NAME));
        if (entry == nullptr) {
            throw std::runtime_error("找不到 auralis_plugin_entry2");
        }
        static const AuralisHostApi host{sizeof(AuralisHostApi), AURALIS_SDK_ABI_VERSION, nullptr};
        const AuralisPluginInfo* result = nullptr;
        if (entry(&host, &result) != AURALIS_OK || result == nullptr) {
            throw std::runtime_error("進入點失敗");
        }
        return result;
    }();
    return *info;
}

inline AuralisPluginEntry2Fn pluginEntry() {
    pluginInfo();
    return reinterpret_cast<AuralisPluginEntry2Fn>(
        GetProcAddress(GetModuleHandleW(L"AuralisUpsampler.dll"), AURALIS_PLUGIN_ENTRY2_NAME));
}

inline const AuralisRateConverterApi& api() {
    const auto* dsp = static_cast<const AuralisDspPluginApi*>(pluginInfo().capability);
    return *dsp->rateConverter;
}

inline AuralisAudioFormat pcm(uint32_t rate, uint16_t channels, uint16_t bits = 24) {
    AuralisAudioFormat format{};
    format.structSize = sizeof(AuralisAudioFormat);
    format.rate = rate;
    format.bits = bits;
    format.container = bits > 16 ? 32 : 16;
    format.channels = channels;
    return format;
}

inline AuralisProcessResult emptyResult() {
    AuralisProcessResult result{};
    result.structSize = sizeof(AuralisProcessResult);
    return result;
}

/// 一個轉換器（測試結束時 destroy）。process／drain 失敗時丟例外，測試直接失敗。
class Converter {
public:
    Converter(uint32_t inRate, uint32_t outRate, uint16_t channels) : m_channels(channels) {
        const AuralisAudioFormat in = pcm(inRate, channels);
        const AuralisAudioFormat out = pcm(outRate, channels);
        if (api().create(&in, &out, &m_converter) != AURALIS_OK) {
            throw std::runtime_error(std::string("create 失敗：") + api().lastError(nullptr));
        }
        m_ratio = static_cast<double>(outRate) / inRate;
    }
    ~Converter() { api().destroy(m_converter); }
    Converter(const Converter&) = delete;
    Converter& operator=(const Converter&) = delete;

    AuralisRateConverter* get() const { return m_converter; }
    int64_t latency() const { return api().latencyFrames(m_converter); }
    void reset() { api().reset(m_converter); }

    /// 照主程式的方式送：每段 chunk 框，輸出容量是一段轉出來的量加上餘量；回傳寫出的框數。
    /// 輸出接在 out 後面。
    int64_t feed(const std::vector<double>& in, std::vector<double>& out, int64_t chunk = 4096) {
        const int64_t frames = static_cast<int64_t>(in.size()) / m_channels;
        const int64_t capacity = static_cast<int64_t>(std::ceil(chunk * m_ratio)) + 1 + 512;
        std::vector<double> buffer(static_cast<std::size_t>(capacity * m_channels));
        int64_t total = 0;
        for (int64_t offset = 0; offset < frames;) {
            const int64_t n = frames - offset < chunk ? frames - offset : chunk;
            for (int64_t done = 0; done < n;) {
                AuralisProcessResult r = emptyResult();
                check(api().process(m_converter, in.data() + (offset + done) * m_channels, n - done,
                                    buffer.data(), capacity, &r));
                if (r.consumed == 0 && r.produced == 0) {
                    throw std::runtime_error("轉換器不吃也不吐");
                }
                append(buffer, r.produced, out);
                total += r.produced;
                done += r.consumed;
            }
            offset += n;
        }
        return total;
    }

    /// 曲尾：重複 drain 到 produced 為 0；回傳 drain 寫出的框數。
    int64_t drain(std::vector<double>& out, int64_t capacity = 8192) {
        std::vector<double> buffer(static_cast<std::size_t>(capacity * m_channels));
        int64_t total = 0;
        for (;;) {
            AuralisProcessResult r = emptyResult();
            check(api().drain(m_converter, buffer.data(), capacity, &r));
            if (r.produced == 0) {
                return total;
            }
            append(buffer, r.produced, out);
            total += r.produced;
        }
    }

private:
    void check(AuralisResult result) const {
        if (result != AURALIS_OK) {
            throw std::runtime_error(std::string("轉換失敗：") + api().lastError(m_converter));
        }
    }
    void append(const std::vector<double>& buffer, int64_t frames, std::vector<double>& out) const {
        out.insert(out.end(), buffer.begin(), buffer.begin() + frames * m_channels);
    }

    AuralisRateConverter* m_converter = nullptr;
    uint16_t m_channels;
    double m_ratio = 1.0;
};

/// 取出交錯樣本裡的一個聲道。
inline std::vector<double> channel(const std::vector<double>& interleaved, uint16_t channels,
                                   uint16_t index) {
    std::vector<double> result(interleaved.size() / channels);
    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i] = interleaved[i * channels + index];
    }
    return result;
}

} // namespace auralis::test::upsampler
