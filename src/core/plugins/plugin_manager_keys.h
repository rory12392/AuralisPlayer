// PluginManager 的兩個實作檔（載入、管理操作）共用的設定鍵、檔名與日誌分類。核心內部用。
#pragma once

#include <QLoggingCategory>
#include <QString>

Q_DECLARE_LOGGING_CATEGORY(lcPlugins)

namespace auralis::core::plugin_keys {

inline const QString kDisabledKey = QStringLiteral("plugins/disabled");
inline const QString kPendingRemoveKey = QStringLiteral("plugins/pendingRemove");
inline const QString kManifestName = QStringLiteral("plugin.json");
inline const QString kStagingName = QStringLiteral(".staging");

} // namespace auralis::core::plugin_keys
