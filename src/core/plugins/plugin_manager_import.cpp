// PluginManager 的匯入：檢視、匯入（官方與第三方）、重新確認（T-207 從管理操作的檔拆出）。
#include "platform/remove_tree.h"
#include "plugins/plugin_loader.h"
#include "plugins/plugin_manager.h"
#include "plugins/plugin_manager_keys.h"
#include "plugins/plugin_manifest.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>

namespace auralis::core {

using namespace plugin_keys;

QString PluginManager::importProblem(const QString& sourceDir, const PluginManifest& manifest,
                                     PluginFileHashes& files) const {
    const QString caseProblem = officialCaseProblem(manifest.id);
    if (!caseProblem.isEmpty()) {
        return caseProblem;
    }
    PluginStatus check;
    check.type = manifest.type;
    check.thirdParty = officialHash(manifest.id).isEmpty();
    if (!checkCompatible(check, manifest.abi, manifest.appMin, manifest.appMax)) {
        return check.reason;
    }
    const QString sourceDll = sourceDir + QLatin1Char('/') + manifest.dll;
    if (!QFileInfo(sourceDll).isFile()) {
        return QStringLiteral("找不到外掛的 DLL：%1").arg(manifest.dll);
    }
    if (check.thirdParty) {
        // 確認綁整個資料夾：連結、太多檔案這類算不出清單的，先在這裡擋
        const auto hashes = hashPluginFolder(sourceDir);
        if (!hashes) {
            return hashes.error().message;
        }
        // 顯示給使用者看的 id、名稱要來自清單裡的那一份，不是讀完之後才被換掉的（P-140）
        if (hashOfFileName(hashes.value(), kManifestName) != manifest.sha256) {
            return QStringLiteral("讀到的內容和外掛資料夾裡的 plugin.json 不同，請再匯入一次");
        }
        files = hashes.value();
        return {};
    }
    const auto actual = sha256OfFile(sourceDll, kMaxPluginFileBytes);
    if (!actual) {
        return actual.error().message;
    }
    if (actual.value().compare(officialHash(manifest.id), Qt::CaseInsensitive) != 0) {
        return QStringLiteral("不是這個版本的官方外掛（檔案不符）");
    }
    return {};
}

Result<PluginInspection> PluginManager::inspectPlugin(const QString& manifestPath) const {
    const auto manifest = readPluginManifest(manifestPath);
    if (!manifest) {
        return manifest.error();
    }
    const PluginManifest& m = manifest.value();
    PluginInspection info;
    info.id = m.id;
    info.name = m.name;
    info.type = m.type;
    info.version = m.version;
    info.abi = m.abi;
    info.appAbi = static_cast<int>(AURALIS_PLUGIN_ABI_VERSION);
    info.folder = QDir::cleanPath(QFileInfo(manifestPath).absolutePath());
    // 只差大小寫的官方 id 也算官方：不開第三方的確認，直接顯示不能匯入的原因
    info.official = !officialHash(m.id).isEmpty() || !officialCaseProblem(m.id).isEmpty();
    PluginFileHashes files;
    info.reason = importProblem(info.folder, m, files);
    info.importable = info.reason.isEmpty();
    if (info.importable && !info.official) {
        info.digest = pluginFolderDigest(files);
    }
    return info;
}

Result<bool> PluginManager::importPlugin(const QString& manifestPath, bool thirdPartyConfirmed) {
    return importFolder(manifestPath, thirdPartyConfirmed, nullptr);
}

Result<bool> PluginManager::importPlugin(const QString& manifestPath,
                                         const PluginConfirmation& confirmed) {
    return importFolder(manifestPath, true, &confirmed);
}

Result<bool> PluginManager::importFolder(const QString& manifestPath, bool thirdPartyConfirmed,
                                         const PluginConfirmation* confirmed) {
    const auto manifest = readPluginManifest(manifestPath);
    if (!manifest) {
        return manifest.error();
    }
    const PluginManifest& m = manifest.value();
    const QString sourceDir = QFileInfo(manifestPath).absolutePath();
    const QString changed = QStringLiteral("外掛在確認之後被改了，請再匯入一次");
    // 先比 id：換成官方外掛的 id 也不能改走官方的路，使用者確認的不是它
    if (confirmed != nullptr && confirmed->id != m.id) {
        return manageError(changed, "PluginManager::importPlugin");
    }
    PluginFileHashes files;
    const QString problem = importProblem(sourceDir, m, files);
    if (!problem.isEmpty()) {
        return manageError(problem, "PluginManager::importPlugin");
    }
    const QString linked = linkedFolderProblem();
    if (!linked.isEmpty()) {
        return manageError(linked + QStringLiteral("，不能匯入"), "PluginManager::importPlugin");
    }
    const QByteArray expected = officialHash(m.id);
    if (expected.isEmpty()) {
        if (!thirdPartyConfirmed) {
            return manageError(QStringLiteral("第三方外掛要先確認警告才能安裝"),
                               "PluginManager::importPlugin");
        }
        if (confirmed != nullptr && confirmed->digest != pluginFolderDigest(files)) {
            return manageError(changed, "PluginManager::importPlugin");
        }
        return importThirdParty(sourceDir, m, files);
    }
    const QString sourceDll = sourceDir + QLatin1Char('/') + m.dll;
    // 先寫 <id>.tmp，複製並再驗一次雜湊後才改名成 <id>：重新啟動時只會看到完整的一份
    const QString staging = m_pluginsDir + QLatin1Char('/') + kStagingName;
    const QString temp = staging + QLatin1Char('/') + m.id + QStringLiteral(".tmp");
    const QString target = staging + QLatin1Char('/') + m.id;
    removePluginPath(temp);
    // 建資料夾與寫檔也從資料夾往下逐層相對開（P-150）：檢查之後 .staging 被換成連結也不寫到另一邊
    const QString base = QFileInfo(m_pluginsDir).path();
    if (copyFileNoFollow(base, manifestPath, temp + QLatin1Char('/') + kManifestName,
                         kMaxPluginFileBytes) < 0 ||
        copyFileNoFollow(base, sourceDll, temp + QLatin1Char('/') + m.dll, kMaxPluginFileBytes) <
            0) {
        removePluginPath(temp);
        return manageError(
            QStringLiteral("無法複製外掛到 %1").arg(QDir::toNativeSeparators(staging)),
            "PluginManager::importPlugin");
    }
    const auto copied = sha256OfFile(temp + QLatin1Char('/') + m.dll, kMaxPluginFileBytes);
    if (!copied || copied.value().compare(expected, Qt::CaseInsensitive) != 0) {
        removePluginPath(temp);
        return manageError(QStringLiteral("複製後的外掛檔案不符，請再匯入一次"),
                           "PluginManager::importPlugin");
    }
    removePluginPath(target);
    if (!movePluginPath(temp, target)) {
        removePluginPath(temp);
        return manageError(QStringLiteral("無法安裝外掛（改名失敗）"),
                           "PluginManager::importPlugin");
    }
    QStringList removing = settingsList(kPendingRemoveKey);
    removing.removeAll(m.id);
    setSettingsList(kPendingRemoveKey, removing);
    qCInfo(lcPlugins).noquote() << "已匯入外掛，重新啟動後安裝：" << m.id << m.version;
    return true;
}

Result<bool> PluginManager::importThirdParty(const QString& sourceDir,
                                             const PluginManifest& manifest,
                                             const PluginFileHashes& source,
                                             const PluginSizeLimits& limits) {
    // 和官方外掛一樣先寫 <id>.tmp 再改名；確認紀錄記的是複製進來那份的清單
    const QString staging = m_pluginsDir + QLatin1Char('/') + kStagingName;
    const QString temp = staging + QLatin1Char('/') + manifest.id + QStringLiteral(".tmp");
    const QString target = staging + QLatin1Char('/') + manifest.id;
    removePluginPath(temp);
    const QString base = QFileInfo(m_pluginsDir).path();
    qint64 remaining = limits.folderBytes; // 檢查之後變大的檔案也不會寫超過上限（P-144）
    bool copied = true;
    for (auto it = source.begin(); copied && it != source.end(); ++it) {
        const qint64 bytes = copyFileNoFollow(base, sourceDir + QLatin1Char('/') + it.key(),
                                              temp + QLatin1Char('/') + it.key(),
                                              std::min(remaining, limits.fileBytes));
        copied = bytes >= 0;
        remaining -= bytes;
    }
    if (!copied) {
        removePluginPath(temp);
        return manageError(
            QStringLiteral("無法複製外掛到 %1").arg(QDir::toNativeSeparators(staging)),
            "PluginManager::importPlugin");
    }
    const auto result = hashPluginFolder(temp, limits);
    if (!result || result.value() != source) {
        // 複製途中原本的資料夾被改了：使用者確認的不是這一份
        removePluginPath(temp);
        return manageError(QStringLiteral("複製後的外掛檔案和原本的不同，請再匯入一次"),
                           "PluginManager::importPlugin");
    }
    removePluginPath(target);
    if (!movePluginPath(temp, target)) {
        removePluginPath(temp);
        return manageError(QStringLiteral("無法安裝外掛（改名失敗）"),
                           "PluginManager::importPlugin");
    }
    const auto trusted = updatePluginTrust(trustPath(), manifest.id, &result.value());
    if (!trusted) {
        removePluginPath(target);
        return trusted.error();
    }
    QStringList removing = settingsList(kPendingRemoveKey);
    removing.removeAll(manifest.id);
    setSettingsList(kPendingRemoveKey, removing);
    qCInfo(lcPlugins).noquote() << "已確認並匯入第三方外掛，重新啟動後安裝：" << manifest.id
                                << manifest.version;
    return true;
}

Result<bool> PluginManager::reconfirmPlugin(const PluginConfirmation& confirmed) {
    const QString& id = confirmed.id;
    const QString folder = m_pluginsDir + QLatin1Char('/') + id;
    if (!isValidPluginId(id) || !officialHash(id).isEmpty()) {
        return manageError(QStringLiteral("官方外掛不需要確認"), "PluginManager::reconfirmPlugin");
    }
    const QString caseProblem = officialCaseProblem(id);
    if (!caseProblem.isEmpty()) {
        return manageError(caseProblem, "PluginManager::reconfirmPlugin");
    }
    if (!QFileInfo(folder).isDir()) {
        return manageError(QStringLiteral("沒有安裝外掛 %1").arg(id),
                           "PluginManager::reconfirmPlugin");
    }
    const auto manifest = readPluginManifest(folder + QLatin1Char('/') + kManifestName);
    if (!manifest) {
        return manifest.error();
    }
    if (manifest.value().id != id) {
        return manageError(
            QStringLiteral("plugin.json 的 id（%1）和資料夾名稱不同").arg(manifest.value().id),
            "PluginManager::reconfirmPlugin");
    }
    const auto hashes = hashPluginFolder(folder);
    if (!hashes) {
        return hashes.error();
    }
    if (confirmed.digest != pluginFolderDigest(hashes.value())) {
        return manageError(QStringLiteral("外掛在確認之後被改了，請再確認一次"),
                           "PluginManager::reconfirmPlugin");
    }
    const auto trusted = updatePluginTrust(trustPath(), id, &hashes.value());
    if (!trusted) {
        return trusted.error();
    }
    if (!m_reconfirmed.contains(id)) {
        m_reconfirmed.append(id);
    }
    qCInfo(lcPlugins).noquote() << "已重新確認第三方外掛，重新啟動後載入：" << id;
    return true;
}

} // namespace auralis::core
