# 處理器外掛（`dsp`）

處理器外掛在播放時處理聲音。標頭：`<auralis_plugin/dsp.h>`。

`AuralisPluginInfo.type` 是 `"dsp"` 時，`capability` 指向 `AuralisDspPluginApi`：

| 欄位 | 內容 |
|---|---|
| `reserved` | 填 0 |
| `processor` | 固定框數處理的函式表；不提供時 NULL |
| `rateConverter` | 取樣率轉換的函式表；不提供時 NULL |

一個外掛可以提供其中一種或兩種。表不是 NULL 時，它的 `structSize` 要至少是 `AURALIS_DSP_PROCESSOR_API_MIN_SIZE`／`AURALIS_RATE_CONVERTER_API_MIN_SIZE`，否則整個外掛拒載。

## 樣本

處理器一律處理**交錯（LRLR…）的 64 位元浮點**（`double`），滿刻度 ±1.0，和來源的位元深度無關。DSD 位元流不經過處理器。

處理順序：ReplayGain → 固定框數處理（例：等化器）→ 取樣率轉換 → 音量。只要有作用中的處理器，輸出就不是位元完美（主程式最後抖動回輸出位元深度，見 [即時路徑規則](realtime.md#位元完美)）。

## 固定框數處理（`AuralisDspProcessorApi`）

原地處理，進幾個樣本框就出幾個（例：等化器、交叉饋送）。

| 函式 | 執行緒 | 內容 |
|---|---|---|
| `create(format, &processor)` | 非即時 | 為 `format` 建立處理器；`rate`、`channels` 有意義，樣本一律是 64 位元浮點。每首曲目開始前一次，格式改變時重建。在這裡配置好所有緩衝 |
| `destroy` | 非即時 | 釋放 |
| `process(samples, frames)` | 解碼執行緒 | 原地處理 `frames` 個樣本框（`samples` 有 `frames × channels` 個值） |
| `reset` | 解碼執行緒 | 清掉濾波狀態（跳轉、換曲不無縫時） |
| `lastError` | 非即時 | 最近一次失敗的原因，沒有時是空字串 |

`process` 與 `reset` 照 [即時路徑規則](realtime.md)：不配置、不加鎖、不 I/O、不丟例外。`process` 回錯時主程式只停用這個外掛，其他處理照常、播放不中斷。

完整可建置的例子：[`sdk/examples/gain/`](../examples/gain/README.md)（固定增益，只提供固定框數處理）。

建議 `lastError` 也接受 NULL（`create` 失敗、還沒有物件時），回傳外掛層級的最後一個錯誤；取樣率轉換那一邊主程式就是這樣問的。

## 取樣率轉換（`AuralisRateConverterApi`）

升頻或降頻：輸入與輸出框數不同。主程式同時最多用一個取樣率轉換器，排在所有固定框數處理之後、音量之前。使用者在設定頁選擇用哪一個外掛升頻、上限取樣率（192／384／768 kHz）。

### outputFormat：決定輸出格式

`outputFormat(source, caps, &output)`（非即時執行緒，可以配置）：來源格式 `source` 在裝置能力 `caps` 上要轉成什麼格式。成功時寫進 `*output`（主程式先填好 `output->structSize`），主程式就用這個格式開裝置。

- 這首不轉換時回 `AURALIS_ERR_UNSUPPORTED`，主程式照原取樣率播。其他錯誤碼也照原取樣率播。
- `caps->rates` 是裝置收得下、而且**已經濾掉超過使用者上限**的取樣率；`rateCount` 為 0 表示不知道。只從這個清單裡挑。
- 讀 `caps->dsdRates`／`dsdRateCount` 前用 `AURALIS_HAS_FIELD(caps, AuralisDeviceCaps, dsdRateCount)` 確認（後來加的欄位；沒有就當 0）。
- 主程式在預開下一首時就問下一首的輸出格式；相鄰曲目輸出格式相同時保留濾波狀態直接接續（無縫）。
- `outputFormat` 不帶轉換器參數，除了播放，設定頁也會用假想的裝置能力問它，所以它**可能和同一個外掛的 `create`、`process` 等其他函式同時進行**。和那些函式共用的狀態要自己保護，而且不能讓 `process` 等鎖。主程式不會同時呼叫兩次 `outputFormat`。

#### 輸出 DSD（PCM 轉 DSD 的調變器）

輸出也可以是 DSD：`rate` 0、`dsdRate` 是 `caps->dsdRates` 裡的一個、`bits` 1、`container` 32。這時：

- 主程式把轉換器的輸出當 DSD 來源送出（DoP 或原生 DSD）；音量在轉換器之前以 PCM 處理。
- `process` 與 `drain` 的 `out` 是 **DSD 框**：一框是每聲道 32 個 DSD 位元（4 位元組），聲道以 4 位元組交錯，先到的位元在最高位（MSB first）。`out` 的型別仍是 `double*`，外掛轉成 `uint8_t*` 寫；`outCapacity` 與 `produced` 以 DSD 框計。
- `dsdRate` 不在 `caps->dsdRates` 裡，或使用者的 DSD 輸出方式是「轉 PCM」（這時 `dsdRateCount` 是 0）時，主程式不自動降速，這首當成裝置不支援而跳過。

### 轉換

| 函式 | 執行緒 | 內容 |
|---|---|---|
| `create(input, output, &converter)` | 非即時 | 建立 `input → output` 的轉換器（`output` 是 `outputFormat` 給的）。在這裡配置好所有緩衝 |
| `destroy` | 非即時 | 釋放 |
| `process(in, inFrames, out, outCapacity, &result)` | 解碼執行緒 | 從 `in`（`inFrames` 框）轉出最多 `outCapacity` 框到 `out`；`result` 寫 `consumed`（用掉的輸入框數）與 `produced`（寫出的輸出框數），主程式先填好 `result->structSize`。沒用完的輸入主程式下次再送 |
| `latencyFrames` | 解碼執行緒 | 轉換器的延遲（輸出框數），主程式據此對齊播放位置與歌詞 |
| `drain(out, outCapacity, &result)` | 解碼執行緒 | 曲尾推出濾波器裡剩下的樣本：寫出最多 `outCapacity` 框，`result->consumed` 為 0；主程式重複呼叫到 `produced` 為 0 |
| `reset` | 解碼執行緒 | 清掉濾波狀態（跳轉時） |
| `lastError(converter)` | 非即時 | 最近一次失敗的原因，沒有時是空字串。**`create` 失敗時主程式以 NULL 呼叫它**取原因，請處理 NULL |
| `statusMessage()` | UI 執行緒 | （後來加的欄位，可以是 NULL）見下 |

- `process`、`drain`、`reset`、`latencyFrames` 照 [即時路徑規則](realtime.md)。
- `drain` 推完之後，主程式可能不呼叫 `reset` 就直接送下一段資料；外掛要自己處理（例：在 `drain` 結束時重設狀態）。
- `process` 或 `drain` 回錯時，主程式停止送轉換後的資料、丟掉還沒播的部分，以目前位置用原取樣率重開裝置繼續播。

### statusMessage

`const char* statusMessage(void)` 是 ABI 2 之後加的欄位：主程式用 `AURALIS_HAS_FIELD(api, AuralisRateConverterApi, statusMessage)` 確認、再檢查不是 NULL；沒提供就當沒有訊息。

- 回傳目前要讓使用者知道、但**不是錯誤**的一句話（UTF-8；例：「GPU 不能用，改用 CPU」）；沒有時回 NULL 或空字串。主程式顯示在通知列，同一句不重複顯示；**情況沒變時請一直回同一句**。
- **不帶轉換器參數**：說的是整個外掛的狀態，主程式不必知道目前是哪一個轉換器物件。
- 主程式在 UI 執行緒呼叫：升頻狀態改變時（建立轉換器後、停止時）與播放中約每秒一次。它**可能和同一個外掛的其他任何函式**（`create`、`destroy`、`reset`、`process` 等）**同時進行**，外掛要自己讓它執行緒安全（例：原子變數指向靜態字串）。
- 回傳的字串由外掛持有，有效到下一次呼叫 `statusMessage`。
