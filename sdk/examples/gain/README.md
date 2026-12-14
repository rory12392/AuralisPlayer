# 範例：音量減半（ExampleGain）

最小的處理器外掛（`dsp` 類型，只提供固定框數處理）：把每個樣本乘上 0.5（約 -6 dB）。用 C++ 寫，只 include `sdk/include/`，不連結主程式的任何東西。

| 檔案 | 內容 |
|---|---|
| `gain.cpp` | 進入點與處理器的函式表；`create` 示範在邊界內接住例外，`process`／`reset` 照即時路徑規則 |
| `plugin.json` | 外掛說明檔（id `ExampleGain`） |
| `CMakeLists.txt` | 建出 `ExampleGain.dll` 並把 `plugin.json` 複製到 DLL 旁邊 |

## 建置

需要 Windows x64 的 C++17 編譯器（例：Visual Studio 2022 的 MSVC）與 CMake 3.21 以上。在「x64 Native Tools Command Prompt」或已設定好 MSVC 環境的終端機：

```
cmake -S sdk/examples/gain -B build-example -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-example
```

用 Visual Studio 產生器也可以（`cmake -S sdk/examples/gain -B build-example -A x64`，再 `cmake --build build-example --config Release`）。

建置結果在 `build-example/ExampleGain/`：`ExampleGain.dll` 與 `plugin.json`，這個資料夾就是可以匯入的外掛（資料夾名稱等於 id）。Debug 建置還會有 `ExampleGain.pdb`，發佈時不必附上。

把範例複製到別處當起點時，用 `-DAURALIS_SDK_INCLUDE_DIR=<你的 sdk/include>` 指定 SDK 標頭的位置，並把 `plugin.json` 的 `id`、`dll`、`gain.cpp` 裡 `kInfo` 的 id 一起改掉（三者要相同，也不能用官方外掛的 id）。

## 安裝與確認

需要 AuralisPlayer 1.4.0 以上（第一個接受第三方外掛的版本；`plugin.json` 的 `appVersion.min`）。

1. 在設定頁「外掛」分區按「匯入」，選 `build-example/ExampleGain/plugin.json`。
2. 因為是第三方外掛，會先看到警告（來源未經驗證、和主程式同權限）；確認後才安裝。
3. 重新啟動 AuralisPlayer，清單上「範例：音量減半」標示「第三方」、狀態已啟用。

之後再建置一次（DLL 變了）時，已安裝的那份不會跟著變；要換新版就再匯入一次。手動改了 `<資料資料夾>\plugins\ExampleGain\` 裡的檔案，外掛會變成「檔案已變更」，要重新確認才會載入。細節見 [打包與安裝](../../docs/packaging.md)。

## 測試

主專案建置時會一起建這個範例（選項 `AURALIS_BUILD_SDK_EXAMPLES`，預設開），載入測試 `tests/sdk/` 走一遍第三方匯入、重新載入，再用它處理一段樣本確認音量減半。範例不放進主程式的打包，也不是官方外掛。

## 授權

GPL-3.0-only，和 AuralisPlayer 主程式相同。
