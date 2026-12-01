// PluginManager 的管理操作：匯入、移除、停用，與啟動時套用上次的待辦（T-127 從載入的檔拆出）。
#include "plugins/plugin_loader.h"
#include "plugins/plugin_manager.h"
#include "plugins/plugin_manager_keys.h"
#include "plugins/plugin_manifest.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace auralis::core {

using namespace plugin_keys;

namespace {

Error manageError(const QString& message, const char* call) {
    return Error{message, 0, QString::fromLatin1(call)};
}

} // namespace

void PluginManager::applyPending() const {
    const QString staging = m_pluginsDir + QLatin1Char('/') + kStagingName;
    QStringList keep;
    for (const QString& id : settingsList(kPendingRemoveKey)) {
        if (!isValidPluginId(id)) {
            continue;
        }
        QDir(staging + QLatin1Char('/') + id).removeRecursively();
        QDir folder(m_pluginsDir + QLatin1Char('/') + id);
        if (folder.exists() && !folder.removeRecursively()) {
            qCWarning(lcPlugins).noquote() << "移除外掛失敗，下次啟動再試：" << id;
            keep.append(id);
        } else {
            qCInfo(lcPlugins).noquote() << "已移除外掛：" << id;
        }
    }
    setSettingsList(kPendingRemoveKey, keep);

    // 匯入：先把舊的改名留著，新的換上去成功才刪舊的；失敗時換回舊的
    for (const QString& name : QDir(staging).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString source = staging + QLatin1Char('/') + name;
        if (!isValidPluginId(name)) {
            QDir(source).removeRecursively(); // 寫到一半的 <id>.tmp
            continue;
        }
        const QString target = m_pluginsDir + QLatin1Char('/') + name;
        const QString old = m_pluginsDir + QStringLiteral("/.old-") + name;
        QDir(old).removeRecursively();
        const bool hadOld = QFileInfo::exists(target);
        if (hadOld && !QDir().rename(target, old)) {
            qCWarning(lcPlugins).noquote() << "安裝外掛失敗（舊版換不掉），下次啟動再試：" << name;
            continue;
        }
        if (!QDir().rename(source, target)) {
            qCWarning(lcPlugins).noquote() << "安裝外掛失敗，下次啟動再試：" << name;
            if (hadOld) {
                QDir().rename(old, target);
            }
            continue;
        }
        QDir(old).removeRecursively();
        qCInfo(lcPlugins).noquote() << "已安裝外掛：" << name;
    }
}

Result<bool> PluginManager::importPlugin(const QString& manifestPath) {
    const auto manifest = readPluginManifest(manifestPath);
    if (!manifest) {
        return manifest.error();
    }
    const PluginManifest& m = manifest.value();
    PluginStatus check;
    check.type = m.type;
    if (!checkCompatible(check, m.abi, m.appMin, m.appMax)) {
        return manageError(check.reason, "PluginManager::importPlugin");
    }
    const QString sourceDir = QFileInfo(manifestPath).absolutePath();
    const QString sourceDll = sourceDir + QLatin1Char('/') + m.dll;
    if (!QFileInfo(sourceDll).isFile()) {
        return manageError(QStringLiteral("找不到外掛的 DLL：%1").arg(m.dll),
                           "PluginManager::importPlugin");
    }
    const QByteArray expected = officialHash(m.id);
    const auto actual = sha256OfFile(sourceDll);
    if (!actual) {
        return actual.error();
    }
    if (expected.isEmpty() || actual.value().compare(expected, Qt::CaseInsensitive) != 0) {
        return manageError(QStringLiteral("不是這個版本的官方外掛（檔案不符）"),
                           "PluginManager::importPlugin");
    }
    // 先寫 <id>.tmp，複製並再驗一次雜湊後才改名成 <id>：重新啟動時只會看到完整的一份
    const QString staging = m_pluginsDir + QLatin1Char('/') + kStagingName;
    const QString temp = staging + QLatin1Char('/') + m.id + QStringLiteral(".tmp");
    const QString target = staging + QLatin1Char('/') + m.id;
    QDir(temp).removeRecursively();
    if (!QDir().mkpath(temp) ||
        !QFile::copy(manifestPath, temp + QLatin1Char('/') + kManifestName) ||
        !QFile::copy(sourceDll, temp + QLatin1Char('/') + m.dll)) {
        QDir(temp).removeRecursively();
        return manageError(
            QStringLiteral("無法複製外掛到 %1").arg(QDir::toNativeSeparators(staging)),
            "PluginManager::importPlugin");
    }
    const auto copied = sha256OfFile(temp + QLatin1Char('/') + m.dll);
    if (!copied || copied.value().compare(expected, Qt::CaseInsensitive) != 0) {
        QDir(temp).removeRecursively();
        return manageError(QStringLiteral("複製後的外掛檔案不符，請再匯入一次"),
                           "PluginManager::importPlugin");
    }
    QDir(target).removeRecursively();
    if (!QDir().rename(temp, target)) {
        QDir(temp).removeRecursively();
        return manageError(QStringLiteral("無法安裝外掛（改名失敗）"),
                           "PluginManager::importPlugin");
    }
    QStringList removing = settingsList(kPendingRemoveKey);
    removing.removeAll(m.id);
    setSettingsList(kPendingRemoveKey, removing);
    qCInfo(lcPlugins).noquote() << "已匯入外掛，重新啟動後安裝：" << m.id << m.version;
    return true;
}

Result<bool> PluginManager::remove(const QString& id) {
    const QString staged = m_pluginsDir + QLatin1Char('/') + kStagingName + QLatin1Char('/') + id;
    const QString installed = m_pluginsDir + QLatin1Char('/') + id;
    if (!isValidPluginId(id) || (!QFileInfo::exists(staged) && !QFileInfo::exists(installed))) {
        return manageError(builtinFolder(id).isEmpty()
                               ? QStringLiteral("沒有安裝外掛 %1").arg(id)
                               : QStringLiteral("內建的外掛不能移除，可以停用"),
                           "PluginManager::remove");
    }
    QDir(staged).removeRecursively();
    if (QFileInfo::exists(installed)) {
        QStringList removing = settingsList(kPendingRemoveKey);
        if (!removing.contains(id)) {
            removing.append(id);
        }
        setSettingsList(kPendingRemoveKey, removing);
    }
    return true;
}

Result<bool> PluginManager::setEnabled(const QString& id, bool enabled) {
    const QString staged = m_pluginsDir + QLatin1Char('/') + kStagingName + QLatin1Char('/') + id;
    if (!isValidPluginId(id) ||
        (!QFileInfo::exists(staged) && !QFileInfo::exists(m_pluginsDir + QLatin1Char('/') + id) &&
         builtinFolder(id).isEmpty())) {
        return manageError(QStringLiteral("沒有安裝外掛 %1").arg(id), "PluginManager::setEnabled");
    }
    QStringList disabled = settingsList(kDisabledKey);
    disabled.removeAll(id);
    if (!enabled) {
        disabled.append(id);
    }
    setSettingsList(kDisabledKey, disabled);
    return true;
}

} // namespace auralis::core
