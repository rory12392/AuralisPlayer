// PluginManager 的實作檔（載入、匯入、管理操作）共用的設定鍵、檔名、錯誤與日誌分類。核心內部用。
#pragma once

#include <auralis/result.h>

#include <QLoggingCategory>
#include <QString>

Q_DECLARE_LOGGING_CATEGORY(lcPlugins)

namespace auralis::core::plugin_keys {

inline const QString kDisabledKey = QStringLiteral("plugins/disabled");
inline const QString kPendingRemoveKey = QStringLiteral("plugins/pendingRemove");
inline const QString kManifestName = QStringLiteral("plugin.json");
inline const QString kStagingName = QStringLiteral(".staging");

inline Error manageError(const QString& message, const char* call) {
    return Error{message, 0, QString::fromLatin1(call)};
}

} // namespace auralis::core::plugin_keys
