#include "ui/guarded_call.h"

#include <QLoggingCategory>

#include <exception>

Q_LOGGING_CATEGORY(lcGuardedCall, "auralis.ui")

namespace auralis::core {

bool guardedCall(const QString& what, const std::function<void()>& call) {
    try {
        call();
        return true;
    } catch (const std::exception& error) {
        qCWarning(lcGuardedCall).noquote() << what << "失敗：" << error.what();
    } catch (...) {
        qCWarning(lcGuardedCall).noquote() << what << "失敗（不明的例外）";
    }
    return false;
}

} // namespace auralis::core
