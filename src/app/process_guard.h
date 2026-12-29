// 主程式行程層級的防護（T-204）：DLL 的搜尋位置、Windows 工作階段結束的通知。
#pragma once

#include <QAbstractNativeEventFilter>
#include <QByteArray>

#include <functional>
#include <iterator>
#include <string>
#include <utility>

#include <windows.h>

namespace auralis::app {

/// 限制這個行程載入 DLL 的搜尋位置（P-146）：之後只給檔名的 LoadLibrary 與 DLL 的相依，只找程式
/// 資料夾、System32 與下面加的 Qt 資料夾，不找目前資料夾與 PATH（被放了同名 DLL 時不會載到）。
/// main 一開始、載入任何 Qt 外掛與第三方外掛之前呼叫。回傳 0，失敗時是 Windows 錯誤碼（照舊執行）。
inline DWORD restrictDllSearch() {
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)) {
        return GetLastError();
    }
    // Qt 的外掛到執行時才載入其他 Qt DLL（例如圖示用的 Qt6Svg）：安裝版的 Qt DLL 就在程式資料夾，
    // 開發建置的在 Qt 的 bin，所以加上已經載入的 Qt6Core 所在的資料夾
    HMODULE qtCore = GetModuleHandleW(L"Qt6Core.dll");
    if (qtCore == nullptr) {
        qtCore = GetModuleHandleW(L"Qt6Cored.dll");
    }
    wchar_t path[32768];
    const DWORD length =
        GetModuleFileNameW(qtCore, path, static_cast<DWORD>(std::size(path))); // 找不到時是主程式
    if (length == 0 || length >= std::size(path)) {
        return GetLastError();
    }
    const std::wstring file(path, length);
    return AddDllDirectory(file.substr(0, file.find_last_of(L'\\')).c_str()) != nullptr
               ? 0
               : GetLastError();
}

/// 登出或關機真的要結束這個程式時呼叫 ending（P-132）。Windows 在 WM_ENDSESSION 處理完後就可能直接
/// 結束行程，不保證走到 main 的結尾；Qt 的 commitDataRequest 在 WM_QUERYENDSESSION 就發（那時還可能
/// 被取消，取消時沒有訊號），aboutToQuit 則一般結束也會發，所以直接看 WM_ENDSESSION。
class SessionEndFilter final : public QAbstractNativeEventFilter {
public:
    explicit SessionEndFilter(std::function<void()> ending) : m_ending(std::move(ending)) {}

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr*) override {
        if (eventType == "windows_generic_MSG" && message != nullptr) {
            const MSG* msg = static_cast<const MSG*>(message);
            // wParam 是 FALSE＝登出被取消，程式繼續
            if (msg->message == WM_ENDSESSION && msg->wParam != FALSE) {
                m_ending();
            }
        }
        return false;
    }

private:
    std::function<void()> m_ending;
};

} // namespace auralis::app
