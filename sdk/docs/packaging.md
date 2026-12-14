# 打包與安裝

## 資料夾結構

一個外掛是一個資料夾，資料夾名稱等於外掛的 `id`：

```
MyEqualizer\
├─ plugin.json          說明檔（必要）
├─ MyEqualizer.dll      外掛 DLL（名稱寫在 plugin.json 的 dll）
├─ 相依的 DLL            放在外掛 DLL 旁邊（主程式只在這個資料夾與 System32 找相依 DLL）
├─ logo-dark.svg        標誌（選用）
└─ logo-light.svg
```

- 外掛 DLL 與相依 DLL 都要是 **Windows x64**。
- 相依 DLL 只會從這個資料夾與 System32 找，不會找 `PATH` 或目前目錄；不要依賴使用者另外安裝的 DLL（系統內建與 Microsoft Visual C++ 可轉散發套件除外：主程式本身也需要它，已經載入的會直接沿用）。
- **外掛執行時要寫的檔案（設定、快取、日誌）只放在自己資料夾裡名稱以 `.` 開頭的子資料夾**（例：`MyEqualizer\.cache\`），或資料夾以外的地方（例：`%LOCALAPPDATA%\<你的外掛>\`，並在說明裡寫清楚）。第三方外掛的確認綁定整個資料夾的內容（見下），只有 `.` 開頭的檔案與資料夾不算；寫在其他地方的任何檔案新增或改變，都會讓外掛在下一次啟動時停止載入。
- 資料夾裡**不能有符號連結或 junction**，檔案最多 512 個、子資料夾最多 8 層（`.` 開頭的不算）；超過時不能匯入。

## plugin.json

UTF-8 的 JSON，上限 64 KiB。除了 `logo` 之外全部必填；缺欄位或型別錯時整個外掛「格式錯誤」，不載入。

```json
{
  "id": "MyEqualizer",
  "name": "我的等化器",
  "type": "dsp",
  "version": "1.0.0",
  "appVersion": { "min": "1.4.0", "max": "1.4.0" },
  "abi": 2,
  "dll": "MyEqualizer.dll",
  "license": "MIT",
  "url": "https://example.com/my-equalizer",
  "logo": { "dark": "logo-dark.svg", "light": "logo-light.svg" }
}
```

| 欄位 | 型別 | 規則 |
|---|---|---|
| `id` | 字串 | 英數字、`-`、`_`，1–64 字；**要等於資料夾名稱**，也要等於 `AuralisPluginInfo.id`。不能用官方外掛的 id |
| `name` | 字串 | 顯示在設定頁外掛清單的名稱 |
| `type` | 字串 | `"output"` 或 `"dsp"`，要等於 `AuralisPluginInfo.type`；其他類型不載入 |
| `version` | 字串 | 外掛自己的版本，顯示在清單 |
| `appVersion` | 物件 | `min`、`max` 兩個字串都要有（主程式版本，例 `"1.4.0"`）。主程式版本低於 `min` 時「版本不符」。**第三方外掛不檢查 `max`**（相容性以 `abi` 為準）；官方外掛兩端都檢查 |
| `abi` | 整數 | 外掛建置時的 `AURALIS_SDK_ABI_VERSION`，目前是 `2`。和主程式不同時「版本不符」，在開 DLL 之前就判斷 |
| `dll` | 字串 | 只能是檔名（`.dll`，不能帶路徑或 `..`），DLL 在 `plugin.json` 旁邊 |
| `license` | 字串 | 外掛的授權（建議用 SPDX 識別碼，例 `MIT`、`GPL-3.0-only`） |
| `url` | 字串 | 外掛的網頁或原始碼位置 |
| `logo` | 物件，選填 | `dark`、`light` 兩個都要有：深色與淺色主題用的標誌檔名（只能是檔名，`.svg` 或 `.png`，在 `plugin.json` 旁邊）。格式不對時整個外掛格式錯誤；檔案不在時只顯示文字 |

## 安裝

使用者在設定頁的「外掛」分區按「匯入」，選外掛資料夾裡的 **`plugin.json`**。主程式：

1. 驗證 `plugin.json`（格式、類型、`abi`、主程式版本）；**這一步不執行外掛的任何程式碼**。
2. 第三方外掛先顯示警告並等使用者確認（見下）。
3. 把**整個外掛資料夾**（DLL、相依 DLL、標誌、授權檔與子資料夾；名稱以 `.` 開頭的檔案與資料夾除外）複製到主程式資料資料夾的 `plugins\` 底下（先放在暫存區，重新啟動時換上去），**下一次啟動**才載入。

主程式的資料資料夾：安裝版是 `%LOCALAPPDATA%\AuralisPlayer`，免安裝版是程式旁邊的 `data\`。外掛最後放在 `<資料資料夾>\plugins\<id>\`。

移除、停用、重新啟用也在設定頁做，同樣在下一次啟動生效。主程式不會從網路下載任何外掛。

## 第三方外掛的確認

不是隨主程式發佈的外掛都是**第三方外掛**，清單上標示「第三方」。

- **匯入時要使用者確認**：警告說明外掛來源未經驗證、外掛和主程式同權限（可以讀寫檔案與連網），不受 AuralisPlayer「只連 LRCLIB」的保證約束。使用者確認後才安裝。
- **確認綁定整個外掛資料夾**：主程式記下確認時資料夾裡**每個檔案**的相對路徑與 SHA-256（DLL、相依 DLL、`plugin.json`、標誌檔、授權檔，含子資料夾裡的；名稱以 `.` 開頭的檔案與資料夾不算，裡面的東西也不算），記在 `<資料資料夾>\plugins\trust.json`。確認的是**複製進主程式資料夾的那一份**。
- **內容變了要重新確認**：每次啟動都重算；任何檔案新增、刪除或內容改變，外掛就不載入（清單顯示檔案已變更），使用者在外掛分區重新確認後，下一次啟動才載入。發佈新版本時，使用者重新匯入即可。
- **官方外掛的 id 不能被第三方取得**：官方外掛一律以主程式內建的雜湊比對，使用官方 id 的第三方外掛不會因為使用者確認而被載入。
- 不要手動編輯 `trust.json`；它讀不到或格式錯時，主程式把所有第三方外掛都當成未確認。

## 範例

[`sdk/examples/gain/`](../examples/gain/README.md) 是可以建置的範例處理器外掛（id `ExampleGain`，音量減半），含 `plugin.json` 與 CMake 建置設定：

1. 建置：`cmake -S sdk/examples/gain -B build-example`，再 `cmake --build build-example`（需要 Windows x64 的 MSVC 環境；細節見範例的說明）。
2. 結果在 `build-example/ExampleGain/`（`ExampleGain.dll` 與 `plugin.json`），這個資料夾就是外掛。
3. 在設定頁「外掛」按「匯入」，選裡面的 `plugin.json`：會先看到第三方外掛的警告，確認後安裝，重新啟動後清單上標示「第三方」、已啟用。
