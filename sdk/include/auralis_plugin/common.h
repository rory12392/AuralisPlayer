/* AuralisPlayer 外掛 SDK：外掛和主程式之間的 C 契約（ABI 2），所有能力共用的部分。
 *
 * 只用 C 型別，C 與 C++ 都能編。外掛 DLL 只匯出一個函式 auralis_plugin_entry2，
 * 回傳 AuralisPluginInfo；依 type 的能力表在 output.h、dsp.h。
 * 給外掛作者的說明（生命週期、即時路徑規則、plugin.json 與安裝）在 sdk/README.md 與 sdk/docs/；
 * 和這些註解不一致時以註解為準。
 *
 * 向後相容的規則（之後的版本照這個加欄位，不改既有欄位）：
 * - 每個結構的第一個欄位是 structSize，填 sizeof(這個結構)（建置時的版本）。
 * - 新欄位只加在結構最後面；不刪、不改順序、不改型別。
 * - 讀的一方用 AURALIS_HAS_FIELD 判斷對方有沒有某個欄位；沒有的欄位當成 0 或 NULL（不支援）。
 * - structSize 比 ABI 2 第一版還小（各結構的 *_MIN_SIZE）時整個拒絕：不是這個 ABI 的結構。
 * - 改變既有欄位的意義或刪欄位時 AURALIS_SDK_ABI_VERSION 加一，舊外掛明確拒載。
 *
 * 呼叫慣例：所有函式指標都是 AURALIS_CALL（x64 Windows 只有一種，寫出來給其他平台與 32 位元）。
 *
 * 例外：外掛的每個函式都要在自己裡面接住所有例外（C++ 例外、SEH 以外的錯誤），
 * 轉成 AURALIS_ERR_EXCEPTION 回傳；例外不得穿過這個邊界。即時路徑的函式（output 的 render、
 * dsp 的 process）本來就不能丟例外。
 *
 * 字串：一律 UTF-8、以 0 結尾。
 * 所有權：
 * - 外掛回傳的字串與陣列屬於外掛，有效到「同一個物件的下一次呼叫」或物件釋放為止；
 *   AuralisPluginInfo 與能力表（及其中的字串）是外掛的靜態資料，到 DLL 卸載都有效。
 *   主程式要保留就自己複製，不釋放外掛的記憶體。
 * - 外掛建立的物件（工廠、後端、處理器）由主程式呼叫同一張表的 destroy 釋放，只釋放一次。
 * - 主程式傳進來的指標（格式、裝置能力、緩衝、回呼）只在那一次呼叫期間有效，
 *   除非函式說明另有規定（例：output 的 render 來源有效到 stop 回傳）。
 * 執行緒：見各函式說明；沒寫的一律只在主程式的 UI 執行緒呼叫。
 */
#ifndef AURALIS_PLUGIN_COMMON_H
#define AURALIS_PLUGIN_COMMON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 這份 SDK 的 ABI 版本。外掛把它填進 AuralisPluginInfo.abiVersion 與 plugin.json 的 abi。 */
#define AURALIS_SDK_ABI_VERSION 2u

#if defined(_WIN32)
#define AURALIS_CALL __cdecl
#define AURALIS_PLUGIN_EXPORT __declspec(dllexport)
#else
#define AURALIS_CALL
#define AURALIS_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

/** 結構裡到 field 為止（含）的大小。 */
#define AURALIS_SIZE_THROUGH(Type, field) (offsetof(Type, field) + sizeof(((Type*)0)->field))
/** ptr 指向的結構（對方建置時的版本）有沒有 field：structSize 涵蓋整個欄位才算有。 */
#define AURALIS_HAS_FIELD(ptr, Type, field)                                                        \
    ((ptr) != NULL && (size_t)(ptr)->structSize >= AURALIS_SIZE_THROUGH(Type, field))

/* ---- 錯誤碼 ---- */

/** 函式結果：AURALIS_OK 或下列負值。訊息另由物件的 lastError 取得（有的話）。 */
typedef int32_t AuralisResult;

#define AURALIS_OK 0
/** 其他原因。 */
#define AURALIS_ERR_FAILED (-1)
/** 參數不對（NULL、範圍外、structSize 太小）。 */
#define AURALIS_ERR_INVALID_ARGUMENT (-2)
/** 外掛不支援這個操作或這個格式以外的情況（例：升頻外掛對這首不升頻）。 */
#define AURALIS_ERR_UNSUPPORTED (-3)
/** 裝置不支援這個取樣率或位元深度（主程式跳過這首，不重取樣）。 */
#define AURALIS_ERR_FORMAT_NOT_SUPPORTED (-4)
/** 裝置被別的程式佔用。 */
#define AURALIS_ERR_DEVICE_BUSY (-5)
/** 裝置被拔除或停用。 */
#define AURALIS_ERR_DEVICE_LOST (-6)
/** 找不到（例：裝置 id 不存在）。 */
#define AURALIS_ERR_NOT_FOUND (-7)
/** 配置記憶體失敗。 */
#define AURALIS_ERR_OUT_OF_MEMORY (-8)
/** 外掛內部丟出例外，已在邊界內接住。 */
#define AURALIS_ERR_EXCEPTION (-9)
/** 輸出緩衝不夠大。 */
#define AURALIS_ERR_BUFFER_TOO_SMALL (-10)
/** 物件目前的狀態不能做這件事（例：沒有 open 就 start）。 */
#define AURALIS_ERR_BAD_STATE (-11)

/* ---- 共用的資料結構 ---- */

/** 樣本格式（對應主程式的 AudioFormat）。樣本一律交錯（LRLR…）、小端序；
 *  整數樣本左對齊放在容器裡（24 位元是 container 32、bits 24，低 8 位元為 0）；
 *  浮點是 container 32、bits 32、isFloat 1；dsp 能力的 64 位元浮點另外說明。
 *  DSD 位元流時 dsdRate 不是 0（DSD64 為 2822400）、rate 是 0。 */
typedef struct AuralisAudioFormat {
    uint32_t structSize;
    /** 取樣率（Hz）。 */
    uint32_t rate;
    /** 有效位元數。 */
    uint16_t bits;
    /** 每個樣本在記憶體中佔的位元數（16 或 32）。 */
    uint16_t container;
    uint16_t channels;
    /** 1：浮點樣本；0：整數。 */
    uint16_t isFloat;
    /** DSD 取樣率（Hz）；PCM 是 0。 */
    uint32_t dsdRate;
} AuralisAudioFormat;

#define AURALIS_AUDIO_FORMAT_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisAudioFormat, dsdRate)

/* ---- 主程式給外掛的服務 ---- */

#define AURALIS_LOG_DEBUG 0
#define AURALIS_LOG_INFO 1
#define AURALIS_LOG_WARNING 2

/** 主程式傳給進入點的服務表，到程式結束都有效。 */
typedef struct AuralisHostApi {
    uint32_t structSize;
    /** 主程式的 AURALIS_SDK_ABI_VERSION。 */
    uint32_t abiVersion;
    /** 寫進主程式的日誌（level 是 AURALIS_LOG_*）。任何非即時執行緒；即時路徑不得呼叫。 */
    void(AURALIS_CALL* log)(int32_t level, const char* message);
} AuralisHostApi;

#define AURALIS_HOST_API_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisHostApi, log)

/* ---- 進入點 ---- */

/** 外掛的類型字串（和 plugin.json 的 type 相同）。 */
#define AURALIS_PLUGIN_TYPE_OUTPUT "output"
#define AURALIS_PLUGIN_TYPE_DSP "dsp"

/** 進入點交出的外掛資訊，是外掛的靜態資料（到 DLL 卸載都有效，主程式不釋放）。 */
typedef struct AuralisPluginInfo {
    uint32_t structSize;
    /** 外掛建置時的 AURALIS_SDK_ABI_VERSION；和主程式不同時拒載（版本不符）。 */
    uint32_t abiVersion;
    /** 外掛 id 與類型（和 plugin.json 的 id、type 相同）。 */
    const char* id;
    const char* type;
    /** 依類型的能力表：output 是 AuralisOutputPluginApi，dsp 是 AuralisDspPluginApi。 */
    const void* capability;
} AuralisPluginInfo;

#define AURALIS_PLUGIN_INFO_MIN_SIZE AURALIS_SIZE_THROUGH(AuralisPluginInfo, capability)

/** ABI 2 進入點的名稱（ABI 1 是 auralis_plugin_entry，沒有參數；主程式靠名稱分出兩者，
 *  不呼叫 ABI 1 的進入點就能拒載）。 */
#define AURALIS_PLUGIN_ENTRY2_NAME "auralis_plugin_entry2"

/** 進入點：成功時把 *info 設成外掛資訊並回傳 AURALIS_OK；失敗回傳錯誤碼（主程式停用這個外掛、
 *  記下原因）。只在 UI 執行緒、程式啟動時呼叫一次。host 到程式結束都有效。
 *  外掛應檢查 host->abiVersion 與 structSize，不認得時回傳 AURALIS_ERR_UNSUPPORTED。 */
typedef AuralisResult(AURALIS_CALL* AuralisPluginEntry2Fn)(const AuralisHostApi* host,
                                                           const AuralisPluginInfo** info);

#ifdef __cplusplus
}
#endif

#endif /* AURALIS_PLUGIN_COMMON_H */
