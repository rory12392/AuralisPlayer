#pragma once

#include "ui/ui_registry_impl.h"

#include <auralis/notifier.h>
#include <auralis/window_mode.h>

#include <QString>
#include <QUrl>

namespace auralis::core {

/// WindowMode 的實作：記住登記的替代視窗與目前模式。真正建立、顯示、隱藏視窗的是主視窗殼
/// （QML 的 WindowStateKeeper 跟著 modeChanged 做）；殼建立失敗或替代視窗被系統關閉時呼叫
/// reportFailure()，這裡切回主視窗並顯示通知。只在 UI 執行緒使用。
class WindowModeImpl final : public WindowMode {
    Q_OBJECT
    Q_PROPERTY(QUrl source READ source NOTIFY availableChanged)

public:
    WindowModeImpl(const NavigatorImpl& navigator, Notifier& notifier, QObject* parent = nullptr);

    void setAlternateWindow(const QUrl& source) override;
    bool hasAlternateWindow() const override { return !m_source.isEmpty(); }
    bool isAlternate() const override { return m_alternate; }
    bool showAlternate() override;
    bool showMain() override;

    /// 登記的替代視窗（殼依這個建立）；沒有登記時空的。
    QUrl source() const { return m_source; }

    /// 模組入口用：記下是哪個模組登記的，那個模組 stop() 後由 releaseOwner 收回。
    void setAlternateWindowFor(const QString& owner, const QUrl& source);
    /// 模組 stop() 之後（或 start() 失敗後）呼叫：是它登記的就取消登記；正在替代視窗時切回主視窗
    /// 並顯示通知。
    void releaseOwner(const QString& owner);

    /// 殼回報：替代視窗建立失敗（載入錯誤、根物件不是 Window）或被系統關閉後切不回去。
    /// 切回主視窗、寫日誌、顯示通知「迷你播放器暫時無法使用。」。
    Q_INVOKABLE void reportFailure(const QString& detail);

private:
    /// 切回主視窗（不在替代視窗時不做事），notice 為 true 時顯示通知。
    void backToMain(bool notice);

    const NavigatorImpl& m_navigator;
    Notifier& m_notifier;
    QString m_owner;
    QUrl m_source;
    bool m_alternate = false;
};

} // namespace auralis::core
