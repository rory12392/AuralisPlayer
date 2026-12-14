#pragma once

// 視窗模式的 Qt Quick Test（tst_window_mode，T-162）：WindowMode 單例背後是核心真的那一份；
// QML 以 windowModeProbe 模擬模組登記替代視窗（這個資料夾裡的檔名）與模組停用。

#include "ui/window_mode_impl.h"

#include <QObject>
#include <QString>
#include <QUrl>

namespace auralis::test {

class WindowModeProbe : public QObject {
    Q_OBJECT

public:
    core::WindowModeImpl* mode = nullptr;

    /// file：這個資料夾裡的檔名；空字串＝取消登記。
    Q_INVOKABLE void registerWindow(const QString& file) {
        const QUrl source = file.isEmpty()
                                ? QUrl()
                                : QUrl::fromLocalFile(QStringLiteral(QUICK_TEST_SOURCE_DIR) +
                                                      QLatin1Char('/') + file);
        mode->setAlternateWindowFor(QStringLiteral("TEST"), source);
    }
    /// 登記的模組 stop()。
    Q_INVOKABLE void stopModule() { mode->releaseOwner(QStringLiteral("TEST")); }
};

} // namespace auralis::test
