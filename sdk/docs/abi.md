# 介面與 ABI

外掛和主程式之間的契約是 **ABI 2**：只用 C 型別、固定的呼叫慣例，每個結構都帶自己的大小。契約的正本是 `sdk/include/auralis_plugin/` 的三個標頭。

| 標頭 | 內容 |
|---|---|
| `common.h` | ABI 版本 `AURALIS_SDK_ABI_VERSION`、呼叫慣例 `AURALIS_CALL`、匯出 `AURALIS_PLUGIN_EXPORT`、錯誤碼、樣本格式 `AuralisAudioFormat`、主程式給外掛的服務 `AuralisHostApi`、進入點與 `AuralisPluginInfo` |
| `output.h` | `output` 類型的能力表（工廠、後端、`render` 來源），見 [輸出外掛](output.md) |
| `dsp.h` | `dsp` 類型的能力表（固定框數處理、取樣率轉換、裝置能力），見 [處理器外掛](processor.md) |

標頭用 C 與 C++ 都能編（`extern "C"`），只依賴 `<stddef.h>`、`<stdint.h>`。

## 進入點

DLL 只需要匯出一個函式：

```c
AURALIS_PLUGIN_EXPORT AuralisResult AURALIS_CALL
auralis_plugin_entry2(const AuralisHostApi* host, const AuralisPluginInfo** info);
```

- 名稱固定是 `auralis_plugin_entry2`（`AURALIS_PLUGIN_ENTRY2_NAME`）。用 C++ 寫時記得 `extern "C"`，否則名稱會被修飾，主程式找不到。
- 主程式在 UI 執行緒、程式啟動時呼叫一次。`host` 到程式結束都有效。
- 成功時把 `*info` 設成外掛的 `AuralisPluginInfo`、回傳 `AURALIS_OK`。
- 外掛應檢查 `host->structSize`（至少 `AURALIS_HOST_API_MIN_SIZE`）與 `host->abiVersion`；不認得時回傳 `AURALIS_ERR_UNSUPPORTED`，主程式在外掛清單顯示「版本不符」（外掛不支援這一版主程式的介面）。回其他錯誤碼時顯示「載入失敗」。

`AuralisPluginInfo`：

| 欄位 | 內容 |
|---|---|
| `structSize` | `sizeof(AuralisPluginInfo)` |
| `abiVersion` | `AURALIS_SDK_ABI_VERSION`（建置時的版本）。和主程式不同時拒載（版本不符） |
| `id`、`type` | 和 `plugin.json` 的 `id`、`type` 相同；`type` 是 `AURALIS_PLUGIN_TYPE_OUTPUT`（`"output"`）或 `AURALIS_PLUGIN_TYPE_DSP`（`"dsp"`），和 `plugin.json` 不同時拒載 |
| `capability` | 依類型的能力表：`output` 指向 `AuralisOutputPluginApi`，`dsp` 指向 `AuralisDspPluginApi` |

`AuralisPluginInfo` 與能力表（以及裡面的字串、函式表）是外掛的**靜態資料**，到 DLL 卸載都要有效。主程式載入外掛後到程式結束都不卸載 DLL。

主程式給外掛的 `AuralisHostApi`：

| 欄位 | 內容 |
|---|---|
| `structSize`、`abiVersion` | 主程式建置時的大小與 ABI 版本 |
| `log(level, message)` | 寫進主程式的日誌（`AURALIS_LOG_DEBUG`／`INFO`／`WARNING`，UTF-8）。任何**非即時**執行緒都可以呼叫；即時路徑不得呼叫 |

## 只開放兩種類型

`plugin.json` 與 `AuralisPluginInfo.type` 只能是 `output` 或 `dsp`。其他字串（包括主程式內部預留的 `decoder`、`ui`）一律拒載，清單顯示這一版不支援這個類型。

## 版本與相容規則

### ABI 版本

`AURALIS_SDK_ABI_VERSION` 目前是 **2**。只有**改變既有欄位的意義或刪欄位**時才加一；這時舊外掛明確拒載（版本不符），不會帶著錯誤的版面被呼叫。ABI 1 的外掛（匯出 `auralis_plugin_entry`、沒有參數）主程式認得但不呼叫，直接顯示版本不符。

`plugin.json` 的 `abi` 也要寫 2：主程式在開 DLL 之前先看它，不符就不載入（見 [打包與安裝](packaging.md)）。

### structSize 與加欄位

ABI 版本不升也能加功能，靠的是每個結構第一個欄位的 `structSize`：

1. **每個結構的第一個欄位是 `uint32_t structSize`**，填 `sizeof(這個結構)`（你建置時的版本）。主程式交給你的結構也一樣，主程式先填好它自己的大小。
2. **新欄位只加在結構最後面**；不刪、不改順序、不改型別。
3. **讀的一方用 `AURALIS_HAS_FIELD(ptr, Type, field)`** 判斷對方的結構有沒有某個欄位（`structSize` 涵蓋整個欄位才算有）。沒有的欄位當成 0 或 NULL，也就是「不支援」或「不知道」。函式指標欄位即使存在也可能是 NULL，呼叫前兩個都要檢查。
4. **`structSize` 比 ABI 2 第一版還小時整個拒絕**。各結構第一版的大小是 `*_MIN_SIZE` 巨集（例：`AURALIS_PLUGIN_INFO_MIN_SIZE`、`AURALIS_OUTPUT_BACKEND_API_MIN_SIZE`、`AURALIS_DEVICE_CAPS_MIN_SIZE`）。載入時主程式檢查進入點交出的資訊與能力表，任何一張比它需要的小 → 清單顯示「版本不符」（外掛的某一張表比這一版需要的小）。
5. `*_MIN_SIZE` 不隨之後加的欄位改變：它永遠是第一版的大小。

對外掛作者的實際意義：

- **用新的 SDK 建置、讀舊的主程式**：主程式交來的結構可能沒有新欄位。讀主程式的結構（`AuralisHostApi`、`AuralisDeviceCaps`、`AuralisOutputFactoryParams` 等）之前，先用 `AURALIS_HAS_FIELD` 看。
- **用舊的 SDK 建置、給新的主程式**：照樣能載入；主程式看到你的表沒有新欄位，就當你不支援那個功能。
- **寫進主程式交來的結構**（例：`deviceCaps` 的 `caps`、`open` 的 `actual`）：只寫 `structSize` 涵蓋的欄位，不寫超過它的記憶體。

### ABI 2 之後加的欄位

這些欄位是照上面的規則加的，ABI 版本仍是 2、`*_MIN_SIZE` 不變；讀之前要用 `AURALIS_HAS_FIELD`，函式欄位另外檢查 NULL：

| 結構 | 欄位 | 誰寫、誰讀 | 說明 |
|---|---|---|---|
| `AuralisOutputBackendApi` | `deviceCaps` | 外掛提供，主程式呼叫 | 裝置在某聲道數下的能力，可以是 NULL，見 [輸出外掛](output.md#裝置能力) |
| `AuralisDeviceCaps` | `dsdRates`、`dsdRateCount` | 輸出外掛寫、取樣率轉換外掛讀 | 收得下的 DSD 位元率；不知道時 0 |
| `AuralisRateConverterApi` | `statusMessage` | 外掛提供，主程式呼叫 | 給使用者看的狀態一句話，可以是 NULL，見 [處理器外掛](processor.md#statusmessage) |

## 呼叫慣例

所有函式指標與進入點都用 `AURALIS_CALL`（Windows 上是 `__cdecl`）。x64 Windows 只有一種呼叫慣例，寫出來是為了其他平台與 32 位元。主程式目前只有 Windows x64 版，外掛也要建成 x64。

## 錯誤碼

函式回傳 `AuralisResult`（`int32_t`）：`AURALIS_OK`（0）或下列負值。訊息另由那個物件的 `lastError` 取得（有的話）。

| 錯誤碼 | 意思 |
|---|---|
| `AURALIS_ERR_FAILED` | 其他原因 |
| `AURALIS_ERR_INVALID_ARGUMENT` | 參數不對（NULL、範圍外、`structSize` 太小） |
| `AURALIS_ERR_UNSUPPORTED` | 不支援這個操作或情況（例：升頻外掛對這首不升頻；進入點不認得主程式的服務表） |
| `AURALIS_ERR_FORMAT_NOT_SUPPORTED` | 裝置不支援這個取樣率或位元深度：主程式跳過這首，不重取樣 |
| `AURALIS_ERR_DEVICE_BUSY` | 裝置被別的程式佔用 |
| `AURALIS_ERR_DEVICE_LOST` | 裝置被拔除或停用 |
| `AURALIS_ERR_NOT_FOUND` | 找不到（例：裝置 id 不存在） |
| `AURALIS_ERR_OUT_OF_MEMORY` | 配置記憶體失敗 |
| `AURALIS_ERR_EXCEPTION` | 外掛內部丟出例外，已在邊界內接住 |
| `AURALIS_ERR_BUFFER_TOO_SMALL` | 輸出緩衝不夠大 |
| `AURALIS_ERR_BAD_STATE` | 物件目前的狀態不能做這件事（例：沒有 `open` 就 `start`） |

主程式依錯誤碼決定怎麼處理（例：輸出的 `FORMAT_NOT_SUPPORTED` 跳過這首，`DEVICE_BUSY`／`DEVICE_LOST` 停止並顯示原因），所以請回最貼切的那一個，不要一律回 `FAILED`。

### 例外不得穿過邊界

外掛的**每個函式都要在自己裡面接住所有例外**，轉成 `AURALIS_ERR_EXCEPTION` 回傳（沒有回傳值的函式就吞掉並記下原因）。C++ 例外穿過 C 介面是未定義行為，主程式不保證能接住。

```cpp
AuralisResult AURALIS_CALL myOpen(AuralisOutputBackend* b, const AuralisAudioFormat* req,
                                  AuralisAudioFormat* actual) {
    try {
        return b->open(*req, *actual);
    } catch (...) {
        b->rememberError(std::current_exception());
        return AURALIS_ERR_EXCEPTION;
    }
}
```

即時路徑上的函式（輸出的 `render` 回呼所在的執行緒、處理器的 `process`／`drain`／`reset`／`latencyFrames`）本來就不能丟例外，也不應該需要 `try`（見 [即時路徑規則](realtime.md)）。

主程式在呼叫進入點時另外有結構化例外（SEH）保護，但那只是最後一道防線，不能取代上面的規則；外掛當掉時主程式怎麼處理見 [生命週期與執行緒](lifecycle.md#外掛出錯或當掉時)。

## 字串

一律 **UTF-8、以 0 結尾**，兩個方向都一樣（外掛回傳的名稱、錯誤訊息、`log` 與 `notice` 的訊息）。

## 所有權

- **外掛回傳的字串與陣列屬於外掛**，有效到同一個物件的下一次呼叫或物件釋放為止（各函式另有規定時照它）。主程式要保留就自己複製，不釋放外掛的記憶體。
- **`AuralisPluginInfo` 與能力表**（及其中的字串）是外掛的靜態資料，到 DLL 卸載都有效。
- **外掛建立的物件**（工廠、後端、處理器、轉換器）由主程式呼叫**同一張表的 `destroy`** 釋放，只釋放一次。
- **主程式傳進來的指標**（格式、裝置能力、緩衝、回呼）只在那一次呼叫期間有效，除非函式說明另有規定（例：輸出的 `start` 收到的 `AuralisRenderSource` 有效到 `stop` 回傳）。
- 兩邊都不釋放對方的記憶體；不要假設兩邊用同一個 C 執行階段或同一個堆積。
- 建立物件的函式（`createFactory`、`create`）**失敗時不要交出物件**：自己釋放已經建了一半的東西，並把輸出參數設成 NULL。

## 樣本格式

`AuralisAudioFormat`（`common.h`）：樣本一律交錯（LRLR…）、小端序。

| 欄位 | 內容 |
|---|---|
| `rate` | 取樣率（Hz）；DSD 位元流時是 0 |
| `bits` | 有效位元數 |
| `container` | 每個樣本在記憶體中佔的位元數（16 或 32） |
| `channels` | 聲道數 |
| `isFloat` | 1：浮點；0：整數 |
| `dsdRate` | DSD 取樣率（Hz，DSD64 是 2822400）；PCM 是 0 |

整數樣本左對齊放在容器裡（24 位元是 container 32、bits 24，低 8 位元為 0）；浮點是 container 32、bits 32、isFloat 1。處理器外掛另外一律用 64 位元浮點，見 [處理器外掛](processor.md)。
