/* AuralisPlayer 外掛 SDK：dsp 能力（訊號處理）。
 *
 * AuralisPluginInfo.type 是 "dsp" 時 capability 指向 AuralisDspPluginApi。一個 dsp 外掛提供
 * 下列一種或兩種：
 * - 固定框數處理（AuralisDspProcessorApi）：原地處理，進幾個樣本框就出幾個（例：等化器）。
 * - 取樣率轉換（AuralisRateConverterApi，升頻）：輸入與輸出框數不同，主程式同時最多用一個，
 *   排在所有固定框數處理之後、音量之前。
 *
 * 樣本：一律交錯（LRLR…）的 64 位元浮點（double），滿刻度 ±1.0；DSD 位元流不經過 dsp。
 *
 * 執行緒：
 * - outputFormat 與各 create 在主程式的非即時執行緒呼叫（可以配置記憶體）。
 * - process、drain、reset、latencyFrames 在解碼執行緒呼叫，同一個物件同一時間只有一條執行緒：
 *   不配置記憶體、不加鎖、不 I/O、不丟例外（失敗回傳錯誤碼，主程式只停用這個外掛，
 *   其他處理照常、播放不中斷）。
 */
#ifndef AURALIS_PLUGIN_DSP_H
#define AURALIS_PLUGIN_DSP_H

#include "common.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AuralisDspProcessor AuralisDspProcessor; /* 外掛定義，主程式只當不透明指標 */
typedef struct AuralisRateConverter AuralisRateConverter; /* 同上 */

/* ---- 固定框數處理 ---- */

/** 固定框數處理的函式表。 */
typedef struct AuralisDspProcessorApi {
    uint32_t structSize;
    /** 為 format（rate、channels 有意義；樣本一律是 64 位元浮點）建立一個處理器。
     *  每首曲目開始前一次（格式改變時重建）。 */
    AuralisResult(AURALIS_CALL* create)(const AuralisAudioFormat* format,
                                        AuralisDspProcessor** processor);
    void(AURALIS_CALL* destroy)(AuralisDspProcessor* processor);
    /** 原地處理 frames 個樣本框（samples 有 frames × channels 個值）。 */
    AuralisResult(AURALIS_CALL* process)(AuralisDspProcessor* processor, double* samples,
                                         int64_t frames);
    /** 清掉濾波狀態（跳轉、換曲不無縫時）。 */
    void(AURALIS_CALL* reset)(AuralisDspProcessor* processor);
    /** 最近一次失敗的原因，沒有時是空字串。 */
    const char*(AURALIS_CALL* lastError)(AuralisDspProcessor* processor);
} AuralisDspProcessorApi;

#define AURALIS_DSP_PROCESSOR_API_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisDspProcessorApi, lastError)

/* ---- 取樣率轉換 ---- */

/** 輸出裝置的能力（outputFormat 用）。 */
typedef struct AuralisDeviceCaps {
    uint32_t structSize;
    /** 裝置在獨占或 ASIO 下接受的 PCM 取樣率（Hz），rateCount 個，由小到大。 */
    const uint32_t* rates;
    uint32_t rateCount;
    /** 裝置能收的最大有效位元數。 */
    uint16_t maxBits;
    uint16_t reserved;
} AuralisDeviceCaps;

#define AURALIS_DEVICE_CAPS_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisDeviceCaps, reserved)

/** process 與 drain 的結果：用掉的輸入框數與寫出的輸出框數。 */
typedef struct AuralisProcessResult {
    uint32_t structSize;
    uint32_t reserved;
    int64_t consumed;
    int64_t produced;
} AuralisProcessResult;

#define AURALIS_PROCESS_RESULT_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisProcessResult, produced)

/** 取樣率轉換的函式表（主程式包成自己的取樣率轉換器，函式一一對應）。 */
typedef struct AuralisRateConverterApi {
    uint32_t structSize;
    /** 來源格式 source 在裝置 caps 上要轉成的輸出格式：成功時寫進 *output（主程式先填好
     *  output->structSize）。這首不轉換時回傳 AURALIS_ERR_UNSUPPORTED（主程式照原取樣率播）。 */
    AuralisResult(AURALIS_CALL* outputFormat)(const AuralisAudioFormat* source,
                                              const AuralisDeviceCaps* caps,
                                              AuralisAudioFormat* output);
    /** 建立 input → output 的轉換器（output 是 outputFormat 給的）。 */
    AuralisResult(AURALIS_CALL* create)(const AuralisAudioFormat* input,
                                        const AuralisAudioFormat* output,
                                        AuralisRateConverter** converter);
    void(AURALIS_CALL* destroy)(AuralisRateConverter* converter);
    /** 從 in（inFrames 框）轉出最多 outCapacity 框到 out；*result 寫用掉與寫出的框數
     *  （主程式先填好 result->structSize）。沒用完的輸入主程式下次再送。 */
    AuralisResult(AURALIS_CALL* process)(AuralisRateConverter* converter, const double* in,
                                         int64_t inFrames, double* out, int64_t outCapacity,
                                         AuralisProcessResult* result);
    /** 轉換器的延遲（輸出框數），主程式據此對齊播放位置。 */
    int64_t(AURALIS_CALL* latencyFrames)(AuralisRateConverter* converter);
    /** 曲尾推出濾波器裡剩下的樣本：寫出最多 outCapacity 框，result->consumed 為 0；
     *  主程式重複呼叫到 produced 為 0。 */
    AuralisResult(AURALIS_CALL* drain)(AuralisRateConverter* converter, double* out,
                                       int64_t outCapacity, AuralisProcessResult* result);
    /** 清掉濾波狀態（跳轉時）。 */
    void(AURALIS_CALL* reset)(AuralisRateConverter* converter);
    /** 最近一次失敗的原因，沒有時是空字串。 */
    const char*(AURALIS_CALL* lastError)(AuralisRateConverter* converter);
} AuralisRateConverterApi;

#define AURALIS_RATE_CONVERTER_API_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisRateConverterApi, lastError)

/* ---- 能力表 ---- */

/** dsp 類型的能力表（外掛的靜態資料）。沒提供的那一種是 NULL。 */
typedef struct AuralisDspPluginApi {
    uint32_t structSize;
    uint32_t reserved;
    const AuralisDspProcessorApi* processor;
    const AuralisRateConverterApi* rateConverter;
} AuralisDspPluginApi;

#define AURALIS_DSP_PLUGIN_API_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisDspPluginApi, rateConverter)

#ifdef __cplusplus
}
#endif

#endif /* AURALIS_PLUGIN_DSP_H */
