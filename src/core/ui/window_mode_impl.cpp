#include "ui/window_mode_impl.h"

#include <QLoggingCategory>

Q_LOGGING_CATEGORY(lcWindowMode, "auralis.ui")

namespace auralis::core {

WindowModeImpl::WindowModeImpl(const NavigatorImpl& navigator, Notifier& notifier, QObject* parent)
    : m_navigator(navigator), m_notifier(notifier) {
    setParent(parent);
}

void WindowModeImpl::setAlternateWindow(const QUrl& source) {
    setAlternateWindowFor(QString(), source);
}

void WindowModeImpl::setAlternateWindowFor(const QString& owner, const QUrl& source) {
    if (source == m_source) {
        m_owner = owner;
        return;
    }
    // 換掉或取消正在顯示的替代視窗：先回主視窗，殼才會收掉舊的那一個
    backToMain(false);
    m_owner = source.isEmpty() ? QString() : owner;
    m_source = source;
    emit availableChanged();
}

void WindowModeImpl::releaseOwner(const QString& owner) {
    if (m_source.isEmpty() || owner != m_owner) {
        return;
    }
    backToMain(true);
    m_owner.clear();
    m_source.clear();
    emit availableChanged();
}

bool WindowModeImpl::showAlternate() {
    // 全螢幕頁開著時不作用（快捷鍵與按鈕的規則；殼另外把 Ctrl+M 停用）
    if (m_source.isEmpty() || m_alternate || m_navigator.fullscreen()) {
        return false;
    }
    m_alternate = true;
    emit modeChanged();
    // 殼在 modeChanged 裡建立替代視窗；失敗時已經 reportFailure() 切回主視窗
    return m_alternate;
}

bool WindowModeImpl::showMain() {
    if (!m_alternate) {
        return false;
    }
    backToMain(false);
    return true;
}

void WindowModeImpl::reportFailure(const QString& detail) {
    qCWarning(lcWindowMode).noquote() << "替代視窗無法使用：" << m_source.toString() << detail;
    backToMain(true);
}

void WindowModeImpl::backToMain(bool notice) {
    if (!m_alternate) {
        return;
    }
    m_alternate = false;
    emit modeChanged();
    if (notice) {
        m_notifier.notify(tr("迷你播放器暫時無法使用。"));
    }
}

} // namespace auralis::core
