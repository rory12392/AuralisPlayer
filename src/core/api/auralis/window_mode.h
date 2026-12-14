#pragma once

#include <QObject>
#include <QUrl>

namespace auralis {

/// 視窗模式（US-24）：模組登記一個替代視窗（迷你播放器），使用者切過去時主視窗隱藏、
/// 切回來時替代視窗隱藏、主視窗回到原本的位置、大小與最大化狀態。
/// 替代視窗由核心建立（登記的是 QML 檔的網址，根物件要是 Window），所以建立失敗核心看得到。
/// 核心保證主視窗一定回得來：登記的模組 stop()、替代視窗建立失敗時核心切回主視窗並顯示通知
/// 「迷你播放器暫時無法使用。」；程式在替代視窗時結束，記住的是主視窗原本的狀態，
/// 下次啟動照舊開主視窗。替代視窗被系統關閉（Alt+F4、工作列「關閉視窗」）也是切回主視窗。
/// 由 ModuleHost::windowMode() 取得，核心擁有；QML 是單例 WindowMode（屬性 available、
/// alternate，方法 showAlternate()、showMain()）。
/// 執行緒：只在 UI 執行緒呼叫，訊號也在 UI 執行緒發出。
class WindowMode : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ hasAlternateWindow NOTIFY availableChanged)
    Q_PROPERTY(bool alternate READ isAlternate NOTIFY modeChanged)

public:
    ~WindowMode() override = default;
    WindowMode(const WindowMode&) = delete;
    WindowMode& operator=(const WindowMode&) = delete;

    /// 登記替代視窗（模組 start() 期間呼叫）；後登記的取代先登記的，空網址取消登記
    /// （正在替代視窗時先切回主視窗）。登記後主視窗播放列出現切換按鈕、Ctrl+M 生效。
    virtual void setAlternateWindow(const QUrl& source) = 0;
    virtual bool hasAlternateWindow() const = 0;
    /// 目前是不是在替代視窗（主視窗隱藏中）。
    virtual bool isAlternate() const = 0;

    /// 主視窗 → 替代視窗。沒有登記、已經在替代視窗、主視窗在全螢幕頁、或替代視窗建立失敗時
    /// 回傳 false（建立失敗時主視窗不動、顯示通知）。
    Q_INVOKABLE virtual bool showAlternate() = 0;
    /// 替代視窗 → 主視窗（替代視窗的「回到主視窗」與 Ctrl+M 呼叫）；不在替代視窗時回傳 false。
    Q_INVOKABLE virtual bool showMain() = 0;

signals:
    void availableChanged();
    void modeChanged();

protected:
    WindowMode() = default;
};

} // namespace auralis
