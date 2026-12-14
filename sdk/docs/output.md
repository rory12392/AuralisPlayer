# 輸出外掛（`output`）

輸出外掛提供一條**輸出路徑**（例：ASIO），出現在主程式的輸出選單，和內建的 WASAPI 並列。標頭：`<auralis_plugin/output.h>`。

`AuralisPluginInfo.type` 是 `"output"` 時，`capability` 指向 `AuralisOutputPluginApi`：

| 欄位 | 內容 |
|---|---|
| `flags` | `AURALIS_OUTPUT_*` 旗標；`AURALIS_OUTPUT_NATIVE_DSD`：這條輸出路徑能收原生 DSD |
| `createFactory(params, &factory)` | 建立工廠（一條輸出路徑）。UI 執行緒、模組啟動時呼叫。失敗時主程式不註冊這條輸出路徑 |
| `factoryApi`、`backendApi` | 工廠與後端的函式表（靜態資料） |

三張表的 `structSize` 都要至少是 `AURALIS_OUTPUT_PLUGIN_API_MIN_SIZE`、`AURALIS_OUTPUT_FACTORY_API_MIN_SIZE`、`AURALIS_OUTPUT_BACKEND_API_MIN_SIZE`，否則整個外掛拒載。

## 物件關係

```
外掛 → 工廠（一條輸出路徑，列出裝置）→ 後端（一個開啟中的裝置）
後端：create → open → start → 播放 → stop → close →（可以再 open）→ destroy
```

工廠要在它建立的後端**全部 destroy 之後**才會被 destroy。

## 建立工廠的參數

`AuralisOutputFactoryParams`（主程式填，只在 `createFactory` 呼叫期間有效，要保留的值自己複製）：

| 欄位 | 內容 |
|---|---|
| `window` | 主視窗的 HWND（給驅動初始化用）；0 時自己用桌面視窗 |
| `noticeContext`、`notice` | 給使用者的提示（例：原生 DSD 不能用、改送 DoP）。`notice` 可以是 NULL（不提示）；在任何非即時執行緒呼叫，主程式自己轉回 UI 執行緒；`message` 只在呼叫期間有效。結構本身只在 `createFactory` 期間有效，但 `noticeContext` 與 `notice` 的值可以保存，到工廠 destroy 之前都能用 |

讀 `notice` 前用 `AURALIS_HAS_FIELD(params, AuralisOutputFactoryParams, notice)` 確認。

## 工廠（`AuralisOutputFactoryApi`）

| 函式 | 內容 |
|---|---|
| `destroy` | 釋放工廠 |
| `name` | 輸出路徑的名稱（例：ASIO） |
| `note` | 輸出面板裝置列右側的能力說明（例：「位元完美」）；空字串或 NULL 時不顯示 |
| `devices(&devices, &count)` | 列出目前可用的裝置。`*devices` 是 `count` 個連續的 `AuralisOutputDevice`，每個的大小是 `devices[0].structSize`（主程式照這個大小走陣列）；有效到下一次呼叫 `devices` 或 `destroy`。沒有裝置時 `count` 為 0，不是錯誤 |
| `create(deviceId, &backend)` | 建立指定裝置的後端（還沒開啟）；裝置不存在時 `AURALIS_ERR_NOT_FOUND` |
| `lastError` | 最近一次在這個工廠失敗的原因，沒有時是空字串 |

`AuralisOutputDevice`：`id`（後端自己的裝置識別，例：驅動的 CLSID）、`name`（給使用者看的名稱）。

## 後端（`AuralisOutputBackendApi`）

| 函式 | 內容 |
|---|---|
| `destroy` | 釋放後端（自己先 stop、close） |
| `name` | 給日誌與輸出狀態看的名稱 |
| `open(requested, &actual)` | 以 `requested`（來源的原生格式）開裝置，**不重取樣**。成功時把實際開啟的格式寫進 `*actual`（主程式先填好 `actual->structSize`）。細節見下 |
| `start(source)` | 開始在音訊執行緒呼叫 `source->render`。`source` 與它的 `context` 在 `stop` 回傳前都有效 |
| `stop` | 停止呼叫 `render`；**回傳時保證音訊執行緒不會再碰 `source`**。沒有 start 時什麼都不做 |
| `close` | 釋放裝置。沒有 open 時什麼都不做 |
| `playbackError(&message)` | 播放中裝置失敗的種類，見下 |
| `signalChange` | 這條輸出路徑本身會改變訊號時的原因（列進輸出狀態的「非位元完美」原因）；不改變時是空字串 |
| `lastError` | 最近一次在這個後端失敗的原因，沒有時是空字串 |
| `deviceCaps(channels, &caps)` | （後來加的欄位，可以是 NULL）裝置的能力，見 [裝置能力](#裝置能力) |

### open 與格式

- `render` 交出的資料一律是 `requested` 的排列（交錯、左對齊在容器裡，見 [介面與 ABI](abi.md#樣本格式)）；裝置要的打包方式（例：非交錯、不同容器）由後端自己轉換。
- 裝置不支援這個取樣率或位元深度：回 `AURALIS_ERR_FORMAT_NOT_SUPPORTED`，主程式跳過這首（不重取樣）。
- `requested` 是 DSD 格式（`dsdRate` 不是 0）時是要求**原生 DSD**。驅動不接受時，外掛可以改送 DoP：`*actual` 寫 PCM（DSD 率 ÷ 16、24 位元），並呼叫 `notice` 告訴使用者。
- `open`、`start` 失敗的錯誤碼分種類：`FORMAT_NOT_SUPPORTED`（跳過這首）、`DEVICE_BUSY`、`DEVICE_LOST`（停止並顯示原因），其他的一律當一般失敗。

### render

`AuralisRenderSource.render(context, dest, frames)`：主程式把 `frames` 個樣本框寫進 `dest`，不夠的部分補靜音，所以 `dest` 一定被填滿；回傳值是其中真正來自曲目的框數。後端在自己的音訊執行緒呼叫它，這條執行緒照 [即時路徑規則](realtime.md)。

### 播放中的失敗

裝置在播放中失敗時（拔除、被搶走），後端停止呼叫 `render`，並讓 `playbackError` 回傳錯誤碼與原因（`*message` 有效到下一次呼叫這個後端）。主程式在非即時執行緒輪詢它；沒有失敗時回 `AURALIS_OK`。`stop`、`close` 之後仍可讀，下一次 `open` 清掉。

## 裝置能力

`deviceCaps(backend, channels, caps)` 是 ABI 2 之後加的欄位：主程式先用 `AURALIS_HAS_FIELD(api, AuralisOutputBackendApi, deviceCaps)` 確認、再檢查不是 NULL。沒提供的外掛照樣能用，只是升頻外掛不知道裝置收得下哪些取樣率（照原取樣率播）。

主程式先填好 `caps->structSize`。成功時後端寫：

| 欄位 | 內容 |
|---|---|
| `rates`、`rateCount` | 裝置在 `channels` 聲道時接受的 PCM 取樣率（Hz，由小到大），陣列由後端持有，有效到下一次呼叫這個後端 |
| `maxBits` | 裝置能收的最大有效位元數 |
| `dsdRates`、`dsdRateCount` | **只在 `caps` 有這兩個欄位時寫**（`AURALIS_HAS_FIELD(caps, AuralisDeviceCaps, dsdRateCount)`）：後端以**原生 DSD** 收得下的 DSD 位元率（Hz，例：DSD128 是 5644800，由小到大），陣列同 `rates` 由後端持有。DoP 由主程式依 `rates` 換算，後端不用算。不知道或不支援原生 DSD 時 0；沒寫的主程式也當成不知道 |

規則：

- 不知道時（例：還沒 open、共享模式）`rateCount` 為 0。
- **只回報已經開啟的裝置**：不要為了問能力另外初始化驅動（有的驅動後開的會接手裝置）。
- 主程式在 `open` 之前與之後各可能問一次；開了才知道、而且目標格式不同時，主程式會重開一次。
- 舊外掛的 `structSize` 不含這個欄位：主程式當成不知道。

## 旗標與原生 DSD

`flags` 有 `AURALIS_OUTPUT_NATIVE_DSD` 時，這條輸出路徑才提供「原生 DSD」這個 DSD 輸出方式，使用者選了它，主程式才會把 DSD 格式送進 `open`；沒有這個旗標時，這條路徑上的 DSD 只會以 DoP（PCM）或轉 PCM 送來。DSD 位元流的排法：每聲道 32 個 DSD 位元（4 位元組）一框、聲道以 4 位元組交錯、先到的位元在最高位（MSB first）。後端自己補的靜音請用 DSD 靜音碼 0x69（原生）或 DoP 靜音封包（改送 DoP 時），不要補 0。
