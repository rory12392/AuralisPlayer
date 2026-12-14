// PluginManager 的管理操作：匯入、移除、停用，與啟動時套用上次的待辦（T-127 從載入的檔拆出）。
#include "platform/remove_tree.h"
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

bool PluginManager::removePluginPath(const QString& path) const {
    // 從資料夾（settings.ini 所在）往下逐層開：plugins、.staging 本身是連結時不刪
    return removeTreeNoFollow(QFileInfo(m_pluginsDir).path(), path);
}

bool PluginManager::movePluginPath(const QString& from, const QString& to) const {
    // 改名也逐層相對開：開頭檢查過之後 .staging 被換成連結，也不會把外面的資料夾搬進來
    return moveNoFollow(QFileInfo(m_pluginsDir).path(), from, to);
}

QString PluginManager::linkedFolderProblem() const {
    for (const QString& folder : {m_pluginsDir, m_pluginsDir + QLatin1Char('/') + kStagingName}) {
        const QFileInfo info(folder);
        if (info.isSymLink() || info.isJunction()) {
            return QStringLiteral("外掛資料夾 %1 是捷徑連結").arg(QDir::toNativeSeparators(folder));
        }
    }
    return {};
}

void PluginManager::applyPending() const {
    const QString staging = m_pluginsDir + QLatin1Char('/') + kStagingName;
    const QString linked = linkedFolderProblem();
    if (!linked.isEmpty()) {
        // 改名、刪除都會碰到連結的另一邊：這次不做，待辦留著，連結拿掉後下次啟動再做
        qCWarning(lcPlugins).noquote() << linked << "，這次不套用外掛的匯入與移除";
        return;
    }
    QStringList keep;
    for (const QString& id : settingsList(kPendingRemoveKey)) {
        if (!isValidPluginId(id)) {
            continue;
        }
        // 不跟進連結：外掛可以在 . 開頭的子資料夾放指到別處（例如音樂資料夾）的 junction
        removePluginPath(staging + QLatin1Char('/') + id);
        if (!removePluginPath(m_pluginsDir + QLatin1Char('/') + id)) {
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
            removePluginPath(source); // 寫到一半的 <id>.tmp
            continue;
        }
        if (!officialCaseProblem(name).isEmpty()) {
            // 修正前匯入的：換上去會換掉同一個資料夾裡使用者匯入的官方外掛（NTFS 不分大小寫）
            qCWarning(lcPlugins).noquote() << "不安裝和官方外掛只差大小寫的外掛：" << name;
            removePluginPath(source);
            continue;
        }
        const QString target = m_pluginsDir + QLatin1Char('/') + name;
        const QString old = m_pluginsDir + QStringLiteral("/.old-") + name;
        removePluginPath(old);
        const bool hadOld = QFileInfo::exists(target);
        if (hadOld && !movePluginPath(target, old)) {
            qCWarning(lcPlugins).noquote() << "安裝外掛失敗（舊版換不掉），下次啟動再試：" << name;
            continue;
        }
        if (!movePluginPath(source, target)) {
            qCWarning(lcPlugins).noquote() << "安裝外掛失敗，下次啟動再試：" << name;
            if (hadOld) {
                movePluginPath(old, target);
            }
            continue;
        }
        removePluginPath(old);
        qCInfo(lcPlugins).noquote() << "已安裝外掛：" << name;
    }
}

QString PluginManager::officialCaseProblem(const QString& id) const {
    for (const OfficialPlugin& plugin : m_official) {
        if (plugin.id != id && plugin.id.compare(id, Qt::CaseInsensitive) == 0) {
            return QStringLiteral("外掛 id「%1」和官方外掛「%2」只差大小寫，不能使用")
                .arg(id, plugin.id);
        }
    }
    return {};
}

QString PluginManager::importProblem(const QString& sourceDir,
                                     const PluginManifest& manifest) const {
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
        return hashes ? QString() : hashes.error().message;
    }
    const auto actual = sha256OfFile(sourceDll);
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
    info.reason = importProblem(info.folder, m);
    info.importable = info.reason.isEmpty();
    return info;
}

Result<bool> PluginManager::importPlugin(const QString& manifestPath, bool thirdPartyConfirmed) {
    const auto manifest = readPluginManifest(manifestPath);
    if (!manifest) {
        return manifest.error();
    }
    const PluginManifest& m = manifest.value();
    const QString sourceDir = QFileInfo(manifestPath).absolutePath();
    const QString problem = importProblem(sourceDir, m);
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
        return importThirdParty(sourceDir, m);
    }
    const QString sourceDll = sourceDir + QLatin1Char('/') + m.dll;
    // 先寫 <id>.tmp，複製並再驗一次雜湊後才改名成 <id>：重新啟動時只會看到完整的一份
    const QString staging = m_pluginsDir + QLatin1Char('/') + kStagingName;
    const QString temp = staging + QLatin1Char('/') + m.id + QStringLiteral(".tmp");
    const QString target = staging + QLatin1Char('/') + m.id;
    removePluginPath(temp);
    if (!QDir().mkpath(temp) ||
        !QFile::copy(manifestPath, temp + QLatin1Char('/') + kManifestName) ||
        !QFile::copy(sourceDll, temp + QLatin1Char('/') + m.dll)) {
        removePluginPath(temp);
        return manageError(
            QStringLiteral("無法複製外掛到 %1").arg(QDir::toNativeSeparators(staging)),
            "PluginManager::importPlugin");
    }
    const auto copied = sha256OfFile(temp + QLatin1Char('/') + m.dll);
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
                                             const PluginManifest& manifest) {
    const auto source = hashPluginFolder(sourceDir);
    if (!source) {
        return source.error();
    }
    // 和官方外掛一樣先寫 <id>.tmp 再改名；確認紀錄記的是複製進來那份的清單
    const QString staging = m_pluginsDir + QLatin1Char('/') + kStagingName;
    const QString temp = staging + QLatin1Char('/') + manifest.id + QStringLiteral(".tmp");
    const QString target = staging + QLatin1Char('/') + manifest.id;
    removePluginPath(temp);
    bool copied = QDir().mkpath(temp);
    for (auto it = source.value().begin(); copied && it != source.value().end(); ++it) {
        const QString destination = temp + QLatin1Char('/') + it.key();
        copied = QDir().mkpath(QFileInfo(destination).absolutePath()) &&
                 QFile::copy(sourceDir + QLatin1Char('/') + it.key(), destination);
    }
    if (!copied) {
        removePluginPath(temp);
        return manageError(
            QStringLiteral("無法複製外掛到 %1").arg(QDir::toNativeSeparators(staging)),
            "PluginManager::importPlugin");
    }
    const auto result = hashPluginFolder(temp);
    if (!result || result.value() != source.value()) {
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

Result<bool> PluginManager::reconfirmPlugin(const QString& id) {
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

Result<bool> PluginManager::remove(const QString& id) {
    const QString staged = m_pluginsDir + QLatin1Char('/') + kStagingName + QLatin1Char('/') + id;
    const QString installed = m_pluginsDir + QLatin1Char('/') + id;
    if (!isValidPluginId(id) || (!QFileInfo::exists(staged) && !QFileInfo::exists(installed))) {
        return manageError(builtinFolder(id).isEmpty()
                               ? QStringLiteral("沒有安裝外掛 %1").arg(id)
                               : QStringLiteral("內建的外掛不能移除，可以停用"),
                           "PluginManager::remove");
    }
    // 確認紀錄馬上刪：之後同一個 id 再出現（重新匯入、手動放回）都要重新確認
    const auto untrusted = updatePluginTrust(trustPath(), id, nullptr);
    if (!untrusted) {
        return untrusted.error();
    }
    m_reconfirmed.removeAll(id);
    removePluginPath(staged);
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
    } else {
        // 手動重新啟用也清掉當掉偵測的自動停用（AC-25-3）
        m_crash.clear(id);
    }
    setSettingsList(kDisabledKey, disabled);
    return true;
}

void PluginManager::modulesStarted() {
    if (!m_activeThirdParty.isEmpty()) {
        m_crash.endInit();
    }
}

void PluginManager::setPlaying(bool playing) {
    m_crash.setPlaying(playing ? m_activeThirdParty : QList<PluginMark>{});
}

} // namespace auralis::core
