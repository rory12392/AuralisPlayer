/* AuralisPlayer 外掛 SDK：output 能力（輸出路徑，例：ASIO）。
 *
 * AuralisPluginInfo.type 是 "output" 時 capability 指向 AuralisOutputPluginApi。
 * 物件關係：外掛 → 工廠（一個輸出路徑，列出裝置）→ 後端（一個開啟中的裝置）。
 * 後端的生命週期：create → open → start → 播放 → stop → close →（可再 open）→ destroy。
 *
 * 執行緒：
 * - createFactory 只在 UI 執行緒、模組啟動時呼叫。
 * - 工廠的 devices、create、name、note 與後端的 open、start、stop、close、playbackError、
 *   signalChange 在主程式的非即時執行緒呼叫（同一個物件同一時間只有一條執行緒）。
 *   工廠與後端的 destroy、lastError，後端的 name、deviceCaps 也一樣（不一定是 UI 執行緒）。
 * - 後端在自己的即時音訊執行緒（驅動的回呼）呼叫 AuralisRenderSource.render。那條執行緒要登記
 *   MMCSS「Pro Audio」，並遵守即時路徑規則：不配置記憶體、不加鎖、不 I/O、不呼叫主程式的其他函式
 *   （含 AuralisHostApi.log）、不丟例外。
 * 說明文件：sdk/docs/output.md。
 */
#ifndef AURALIS_PLUGIN_OUTPUT_H
#define AURALIS_PLUGIN_OUTPUT_H

#include "common.h"
#include "dsp.h" /* AuralisDeviceCaps（後端表的 deviceCaps，T-143） */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AuralisOutputFactory AuralisOutputFactory; /* 外掛定義，主程式只當不透明指標 */
typedef struct AuralisOutputBackend AuralisOutputBackend; /* 同上 */

/** 一個可選的輸出裝置。 */
typedef struct AuralisOutputDevice {
    uint32_t structSize;
    /** 後端自己的裝置識別（例：ASIO 驅動的 CLSID）。 */
    const char* id;
    /** 給使用者看的名稱。 */
    const char* name;
} AuralisOutputDevice;

#define AURALIS_OUTPUT_DEVICE_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisOutputDevice, name)

/** 主程式在即時音訊執行緒取資料的來源。
 *  render：把 frames 個樣本框寫進 dest（格式是 open 收到的 requested），不夠的部分補靜音，
 *  所以 dest 一定被填滿；回傳其中真正來自曲目的樣本框數。即時路徑。 */
typedef struct AuralisRenderSource {
    uint32_t structSize;
    void* context;
    int64_t(AURALIS_CALL* render)(void* context, void* dest, int64_t frames);
} AuralisRenderSource;

#define AURALIS_RENDER_SOURCE_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisRenderSource, render)

/** 建立工廠的參數。 */
typedef struct AuralisOutputFactoryParams {
    uint32_t structSize;
    /** 主視窗的 HWND（給驅動 init；0 時外掛自己用桌面視窗）。 */
    uintptr_t window;
    /** 原生 DSD 不能用、改送 DoP 時給使用者的提示（UTF-8）。任何非即時執行緒呼叫，
     *  主程式自己轉回 UI 執行緒；message 只在呼叫期間有效。可以是 NULL（不提示）。
     *  這個結構只在 createFactory 期間有效；noticeContext 與 notice 的值可以保存，到工廠 destroy
     *  之前都能用。 */
    void* noticeContext;
    void(AURALIS_CALL* notice)(void* context, const char* message);
} AuralisOutputFactoryParams;

#define AURALIS_OUTPUT_FACTORY_PARAMS_MIN_SIZE                                                     \
    AURALIS_SIZE_THROUGH(AuralisOutputFactoryParams, notice)

/** 工廠的函式表。 */
typedef struct AuralisOutputFactoryApi {
    uint32_t structSize;
    /** 釋放工廠。它建立的後端要先全部 destroy。 */
    void(AURALIS_CALL* destroy)(AuralisOutputFactory* factory);
    /** 輸出路徑的名稱（例：ASIO）。 */
    const char*(AURALIS_CALL* name)(AuralisOutputFactory* factory);
    /** 輸出面板裝置列右側的能力說明（例：「位元完美」）；空字串或 NULL 時不顯示。 */
    const char*(AURALIS_CALL* note)(AuralisOutputFactory* factory);
    /** 列出目前可用的裝置（可能要問系統）。*devices 是 count 個連續的 AuralisOutputDevice，
     *  每個的大小是 devices[0].structSize（主程式照這個大小走陣列）；有效到下一次呼叫 devices
     *  或 destroy。沒有裝置時 count 為 0（不是錯誤）。 */
    AuralisResult(AURALIS_CALL* devices)(AuralisOutputFactory* factory,
                                         const AuralisOutputDevice** devices, uint32_t* count);
    /** 建立指定裝置的後端（還沒開啟）；裝置不存在時回傳 AURALIS_ERR_NOT_FOUND。 */
    AuralisResult(AURALIS_CALL* create)(AuralisOutputFactory* factory, const char* deviceId,
                                        AuralisOutputBackend** backend);
    /** 最近一次在這個工廠失敗的原因（給日誌與介面），沒有時是空字串。 */
    const char*(AURALIS_CALL* lastError)(AuralisOutputFactory* factory);
} AuralisOutputFactoryApi;

#define AURALIS_OUTPUT_FACTORY_API_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisOutputFactoryApi, lastError)

/** 後端的函式表。open、start 失敗的錯誤碼分出種類：AURALIS_ERR_FORMAT_NOT_SUPPORTED（跳過這首）、
 *  AURALIS_ERR_DEVICE_BUSY、AURALIS_ERR_DEVICE_LOST（停止並顯示原因），其他的一律當成一般失敗。 */
typedef struct AuralisOutputBackendApi {
    uint32_t structSize;
    /** 釋放後端（會先 stop、close）。 */
    void(AURALIS_CALL* destroy)(AuralisOutputBackend* backend);
    /** 給日誌與輸出狀態看的名稱。 */
    const char*(AURALIS_CALL* name)(AuralisOutputBackend* backend);
    /** 以 requested（來源的原生格式）開啟裝置，不重取樣；render 交出的一律是 requested 的排列，
     *  裝置要的打包方式由後端自己轉換。成功時把裝置實際開啟的格式寫進 *actual
     *  （主程式先填好 actual->structSize）。requested 是 DSD 格式時是原生 DSD：
     *  驅動不接受時外掛改送 DoP、*actual 是 PCM（DSD ÷ 16、24 位元），並呼叫 notice。 */
    AuralisResult(AURALIS_CALL* open)(AuralisOutputBackend* backend,
                                      const AuralisAudioFormat* requested,
                                      AuralisAudioFormat* actual);
    /** 開始從 source 取資料。source 與它的 context 在 stop 回傳前都有效。 */
    AuralisResult(AURALIS_CALL* start)(AuralisOutputBackend* backend,
                                       const AuralisRenderSource* source);
    /** 停止呼叫 render，回傳時保證音訊執行緒不會再碰 source。沒有 start 時什麼都不做。 */
    void(AURALIS_CALL* stop)(AuralisOutputBackend* backend);
    /** 釋放裝置。沒有 open 時什麼都不做。 */
    void(AURALIS_CALL* close)(AuralisOutputBackend* backend);
    /** 播放中裝置失敗的種類：沒有失敗時回傳 AURALIS_OK；否則回傳錯誤碼、*message 是原因
     *  （有效到下一次呼叫這個後端）。這時後端已經不再呼叫 render。非即時執行緒輪詢；
     *  stop、close 後仍可讀，下一次 open 清掉。 */
    AuralisResult(AURALIS_CALL* playbackError)(AuralisOutputBackend* backend, const char** message);
    /** 輸出路徑本身會改變訊號時的原因（列進輸出狀態的非位元完美原因）；不改變時是空字串。 */
    const char*(AURALIS_CALL* signalChange)(AuralisOutputBackend* backend);
    /** 最近一次在這個後端失敗的原因，沒有時是空字串。 */
    const char*(AURALIS_CALL* lastError)(AuralisOutputBackend* backend);
    /** （T-143 加的欄位，可以是 NULL）裝置在 channels 聲道時的能力，給取樣率轉換器決定升頻目標
     *  （US-20）。主程式先填好 caps->structSize；成功時寫 rates、rateCount、maxBits，rates 指向
     *  後端自己的陣列，有效到下一次呼叫這個後端。不知道時（例：還沒 open、共享模式）
     *  rateCount 為 0。只回報已經開啟的裝置：不為了問能力另外初始化驅動
     *  （有的驅動後開的會接手裝置）。主程式在 open 之前與之後各可能問一次；
     *  開了才知道、而且目標格式不同時主程式會重開一次。
     *  caps 有 dsdRates 欄位時（AURALIS_HAS_FIELD）另寫後端以原生 DSD 收得下的 DSD 位元率
     *  （DoP 由主程式依 rates 換算，後端不用算；T-157），陣列同 rates 由後端持有；
     *  不知道或不支援原生 DSD 時 dsdRateCount 為 0，沒寫的主程式也當成不知道。
     *  舊外掛的 structSize 不含這個欄位，主程式當成不知道（照原取樣率播）。 */
    AuralisResult(AURALIS_CALL* deviceCaps)(AuralisOutputBackend* backend, uint16_t channels,
                                            AuralisDeviceCaps* caps);
} AuralisOutputBackendApi;

#define AURALIS_OUTPUT_BACKEND_API_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisOutputBackendApi, lastError)

/** output 能力的旗標。 */
#define AURALIS_OUTPUT_NATIVE_DSD 0x1u /* 這個輸出路徑能收原生 DSD */

/** output 類型的能力表（外掛的靜態資料）。 */
typedef struct AuralisOutputPluginApi {
    uint32_t structSize;
    /** AURALIS_OUTPUT_* 旗標。 */
    uint32_t flags;
    /** 建立輸出路徑的工廠，主程式把它包成自己的輸出路徑。 */
    AuralisResult(AURALIS_CALL* createFactory)(const AuralisOutputFactoryParams* params,
                                               AuralisOutputFactory** factory);
    /** 工廠與後端的函式表（外掛的靜態資料）。 */
    const AuralisOutputFactoryApi* factoryApi;
    const AuralisOutputBackendApi* backendApi;
} AuralisOutputPluginApi;

#define AURALIS_OUTPUT_PLUGIN_API_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisOutputPluginApi, backendApi)

#ifdef __cplusplus
}
#endif

#endif /* AURALIS_PLUGIN_OUTPUT_H */
