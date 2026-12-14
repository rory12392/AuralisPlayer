# AuralisPlayer 外掛 SDK

這個資料夾是給**外掛作者**的：寫一個 DLL，讓 AuralisPlayer 多一條輸出路徑，或在播放時處理聲音。

- 外掛是一般的 Windows x64 DLL，和主程式之間只用 **C 型別**的契約（ABI 2），用 C 或 C++ 寫都可以，不必用和主程式相同的編譯器或 Qt。
- 開放給第三方的類型只有兩種：
  - **輸出**（`output`）：一條輸出路徑（例：ASIO），列出裝置、開裝置、在自己的音訊執行緒向主程式取資料。
  - **處理器**（`dsp`）：固定框數處理（進幾個樣本框就出幾個，例：等化器）與取樣率轉換（升頻），一個外掛可以提供其中一種或兩種。
- 外掛在**主程式的行程裡**執行，和主程式同權限。使用者匯入第三方外掛時會先看到警告並確認（見 [打包與安裝](docs/packaging.md)）。

## 怎麼開始

1. 把 `sdk/include/` 加進編譯器的 include 路徑，`#include <auralis_plugin/output.h>` 或 `<auralis_plugin/dsp.h>`（兩者都會帶進 `common.h`）。在這個 repo 裡用 CMake 時，連結 `auralis::plugin_sdk`（只有標頭）。
2. 匯出一個函式 `auralis_plugin_entry2`，交出 `AuralisPluginInfo` 與你那一型的能力表（見 [介面與 ABI](docs/abi.md)）。
3. 照 [生命週期與執行緒](docs/lifecycle.md) 實作各函式；音訊執行緒與解碼執行緒上的函式照 [即時路徑規則](docs/realtime.md)。
4. 寫 `plugin.json`，和 DLL 放在同一個資料夾，在設定頁「外掛」匯入（見 [打包與安裝](docs/packaging.md)）。

最小的進入點長這樣（處理器外掛，只提供固定框數處理）：

```c
#include <auralis_plugin/dsp.h>

static const AuralisDspProcessorApi kProcessor = { sizeof(AuralisDspProcessorApi),
    myCreate, myDestroy, myProcess, myReset, myLastError };
static const AuralisDspPluginApi kDsp = { sizeof(AuralisDspPluginApi), 0, &kProcessor, NULL };
static const AuralisPluginInfo kInfo = { sizeof(AuralisPluginInfo), AURALIS_SDK_ABI_VERSION,
    "MyEqualizer", AURALIS_PLUGIN_TYPE_DSP, &kDsp };

AURALIS_PLUGIN_EXPORT AuralisResult AURALIS_CALL auralis_plugin_entry2(
    const AuralisHostApi* host, const AuralisPluginInfo** info) {
    if (host == NULL || info == NULL || host->structSize < AURALIS_HOST_API_MIN_SIZE ||
        host->abiVersion != AURALIS_SDK_ABI_VERSION) {
        return AURALIS_ERR_UNSUPPORTED;
    }
    *info = &kInfo;
    return AURALIS_OK;
}
```

## 文件

| 文件 | 內容 |
|---|---|
| [介面與 ABI](docs/abi.md) | 三個標頭、進入點、`structSize` 與加欄位的相容規則、錯誤碼、例外邊界、字串與所有權 |
| [生命週期與執行緒](docs/lifecycle.md) | 什麼時候載入、呼叫順序、物件的建立與釋放、各函式在哪條執行緒、外掛當掉時主程式怎麼處理 |
| [即時路徑規則](docs/realtime.md) | 音訊回呼與解碼執行緒上不能做的事，以及為什麼 |
| [輸出外掛](docs/output.md) | `output` 類型：工廠、後端、`render`、錯誤種類、裝置能力（含 DSD） |
| [處理器外掛](docs/processor.md) | `dsp` 類型：固定框數處理、取樣率轉換、DSD 輸出、`statusMessage` |
| [打包與安裝](docs/packaging.md) | 資料夾結構、`plugin.json` 各欄位、匯入、第三方確認與重新確認 |

標頭本身（`sdk/include/auralis_plugin/*.h`）的註解是契約的正本；文件和標頭不一致時以標頭為準。

## 範例

[`examples/gain/`](examples/gain/README.md)：最小的處理器外掛（id `ExampleGain`，把聲音乘上 0.5，約 -6 dB），用 C++ 寫，只用 `sdk/include/`。

1. **建置**：`cmake -S sdk/examples/gain -B build-example`，再 `cmake --build build-example`（Windows x64 的 MSVC 環境；只用 `sdk/` 這個資料夾，不需要建置主程式、也不需要 Qt）。
2. **得到外掛資料夾**：`build-example/ExampleGain/`，裡面是 `ExampleGain.dll` 與 `plugin.json`。
3. **安裝**：設定頁「外掛」→「匯入」→ 選那個 `plugin.json`。會先看到第三方外掛的警告，確認後安裝；重新啟動後清單上標示「第三方」、已啟用（見 [打包與安裝](docs/packaging.md)）。

想寫自己的外掛時，把這個資料夾複製出去當起點，改掉 id（`plugin.json` 的 `id`、`dll` 與程式裡的 `AuralisPluginInfo.id`）。

## 授權

SDK 標頭與範例以 GNU General Public License 第 3 版（GPL-3.0-only）散布，和主程式 AuralisPlayer 相同。
