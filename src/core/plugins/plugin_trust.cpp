// 第三方外掛的確認紀錄：資料夾的雜湊清單與 trust.json 的讀寫（T-176，US-25）。
#include "plugins/plugin_trust.h"

#include "plugins/plugin_loader.h"
#include "plugins/plugin_manager_keys.h"
#include "plugins/plugin_manifest.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>

namespace auralis::core {

namespace {

/// 外掛資料夾的上限：正常的外掛只有幾個檔案，設上限避免把整顆硬碟當成外掛來算。
constexpr int kMaxFiles = 512;
constexpr int kMaxDepth = 8;
/// trust.json 上限（每個外掛幾百位元組）。
constexpr qint64 kMaxTrustBytes = 4 * 1024 * 1024;
constexpr int kTrustVersion = 1;

Error trustError(const QString& message, const char* call) {
    return Error{message, 0, QString::fromLatin1(call)};
}

/// 確認範圍內的檔案：相對路徑 → 絕對路徑，與列出時的總大小。
struct FolderFiles {
    QMap<QString, QString> paths;
    qint64 bytes = 0;
};

/// 列出確認範圍內的檔案並檢查數量、深度、連結與大小；不讀內容。
Result<bool> collectFiles(const QString& root, const QString& dir, int depth, qint64 maxFileBytes,
                          FolderFiles& out) {
    if (depth > kMaxDepth) {
        return trustError(QStringLiteral("外掛資料夾的子資料夾太深"), "hashPluginFolder");
    }
    const QFileInfoList entries = QDir(dir).entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::Name);
    for (const QFileInfo& entry : entries) {
        // 只有 . 開頭的資料夾不算；檔案照算：根目錄在 DLL 搜尋目錄內，.xxx.dll 也載入得到（P-141）
        if (entry.fileName().startsWith(QLatin1Char('.')) &&
            (entry.isDir() || entry.isJunction())) {
            continue;
        }
        const QString relative = QDir(root).relativeFilePath(entry.absoluteFilePath());
        // 連結的另一邊可以隨時換掉，也可能在別的磁碟或網路上：確認範圍只收真的在資料夾裡的檔案
        if (entry.isSymLink() || entry.isJunction()) {
            return trustError(
                QStringLiteral("外掛資料夾裡有捷徑連結（%1），不能確認").arg(relative),
                "hashPluginFolder");
        }
        if (entry.isDir()) {
            const auto nested =
                collectFiles(root, entry.absoluteFilePath(), depth + 1, maxFileBytes, out);
            if (!nested) {
                return nested.error();
            }
            continue;
        }
        if (out.paths.size() >= kMaxFiles) {
            return trustError(QStringLiteral("外掛資料夾的檔案太多（超過 %1 個）").arg(kMaxFiles),
                              "hashPluginFolder");
        }
        if (entry.size() > maxFileBytes) {
            return trustError(QStringLiteral("外掛的檔案 %1 超過 %2 MiB，不能確認")
                                  .arg(relative)
                                  .arg(maxFileBytes / (1024 * 1024)),
                              "hashPluginFolder");
        }
        out.bytes += entry.size();
        out.paths.insert(relative, entry.absoluteFilePath());
    }
    return true;
}

/// trust.json 裡的相對路徑：不能是絕對路徑、不能用 \ 或 :、不能有 .. 段。
bool isValidRelativePath(const QString& path) {
    if (path.isEmpty() || path.startsWith(QLatin1Char('/')) || path.contains(QLatin1Char('\\')) ||
        path.contains(QLatin1Char(':'))) {
        return false;
    }
    for (const QString& part : path.split(QLatin1Char('/'))) {
        if (part.isEmpty() || part == QStringLiteral(".") || part == QStringLiteral("..")) {
            return false;
        }
    }
    return true;
}

bool parseTrust(const QByteArray& bytes, QMap<QString, PluginFileHashes>& out, QString& error) {
    static const QRegularExpression hexHash(QStringLiteral("^[0-9a-f]{64}$"));
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        error = QStringLiteral("不是 JSON 物件：%1").arg(parseError.errorString());
        return false;
    }
    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("version")).toInt() != kTrustVersion ||
        !root.value(QStringLiteral("plugins")).isObject()) {
        error = QStringLiteral("缺少 version 1 或 plugins");
        return false;
    }
    const QJsonObject plugins = root.value(QStringLiteral("plugins")).toObject();
    for (auto it = plugins.begin(); it != plugins.end(); ++it) {
        const QJsonObject files = it.value().toObject().value(QStringLiteral("files")).toObject();
        if (!isValidPluginId(it.key()) || files.isEmpty()) {
            error = QStringLiteral("外掛「%1」的紀錄格式錯誤").arg(it.key());
            return false;
        }
        PluginFileHashes hashes;
        for (auto file = files.begin(); file != files.end(); ++file) {
            const QString hash = file.value().toString();
            if (!isValidRelativePath(file.key()) || !hexHash.match(hash).hasMatch()) {
                error = QStringLiteral("外掛「%1」的檔案紀錄格式錯誤").arg(it.key());
                return false;
            }
            hashes.insert(file.key(), hash.toLatin1());
        }
        out.insert(it.key(), hashes);
    }
    return true;
}

QByteArray serializeTrust(const QMap<QString, PluginFileHashes>& plugins) {
    QJsonObject entries;
    for (auto it = plugins.begin(); it != plugins.end(); ++it) {
        QJsonObject files;
        for (auto file = it.value().begin(); file != it.value().end(); ++file) {
            files.insert(file.key(), QString::fromLatin1(file.value()));
        }
        entries.insert(it.key(), QJsonObject{{QStringLiteral("files"), files}});
    }
    return QJsonDocument(QJsonObject{{QStringLiteral("version"), kTrustVersion},
                                     {QStringLiteral("plugins"), entries}})
        .toJson(QJsonDocument::Indented);
}

} // namespace

Result<PluginFileHashes> hashPluginFolder(const QString& folder, const PluginSizeLimits& limits) {
    const QString root = QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
    if (!QFileInfo(root).isDir()) {
        return trustError(QStringLiteral("找不到外掛資料夾"), "hashPluginFolder");
    }
    FolderFiles files;
    const auto listed = collectFiles(root, root, 0, limits.fileBytes, files);
    if (!listed) {
        return listed.error();
    }
    // 先看完全部的大小才開始讀：超過上限的外掛不必等它算完（在 UI 執行緒，P-144）
    if (files.bytes > limits.folderBytes) {
        return trustError(QStringLiteral("外掛資料夾的檔案加起來超過 %1 GiB，不能確認")
                              .arg(limits.folderBytes / (1024 * 1024 * 1024)),
                          "hashPluginFolder");
    }
    PluginFileHashes hashes;
    qint64 remaining = limits.folderBytes; // 列出之後才變大的，讀的時候也不超過上限
    for (auto it = files.paths.cbegin(); it != files.paths.cend(); ++it) {
        qint64 bytes = 0;
        const auto hash = sha256OfFile(it.value(), std::min(remaining, limits.fileBytes), &bytes);
        if (!hash) {
            return hash.error();
        }
        remaining -= bytes;
        hashes.insert(it.key(), hash.value());
    }
    return hashes;
}

QByteArray hashOfFileName(const PluginFileHashes& files, const QString& name) {
    if (const auto exact = files.constFind(name); exact != files.cend()) {
        return exact.value();
    }
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        if (it.key().compare(name, Qt::CaseInsensitive) == 0) {
            return it.value();
        }
    }
    return {};
}

PluginTrust readPluginTrust(const QString& path) {
    PluginTrust trust;
    QFile file(path);
    if (!file.exists()) {
        return trust;
    }
    trust.state = PluginTrust::State::Broken;
    if (!file.open(QIODevice::ReadOnly)) {
        trust.error = QStringLiteral("讀不到：%1").arg(file.errorString());
        return trust;
    }
    if (file.size() > kMaxTrustBytes) {
        trust.error = QStringLiteral("檔案太大");
        return trust;
    }
    if (!parseTrust(file.readAll(), trust.plugins, trust.error)) {
        trust.plugins.clear();
        return trust;
    }
    trust.state = PluginTrust::State::Ok;
    return trust;
}

Result<bool> updatePluginTrust(const QString& path, const QString& id,
                               const PluginFileHashes* files) {
    PluginTrust trust = readPluginTrust(path);
    if (trust.state == PluginTrust::State::Broken) {
        QFile existing(path);
        if (!existing.open(QIODevice::ReadOnly)) {
            return trustError(QStringLiteral("讀不到外掛的確認紀錄（%1）").arg(trust.error),
                              "updatePluginTrust");
        }
        existing.close();
        // 壞掉的紀錄不直接蓋掉：另存一份給人看，再從空的開始
        const QString backup =
            path + QStringLiteral(".broken-") +
            QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMddHHmmss"));
        if (!QFile::copy(path, backup)) {
            return trustError(QStringLiteral("外掛的確認紀錄格式錯誤，也無法另存備份"),
                              "updatePluginTrust");
        }
        qCWarning(lcPlugins).noquote() << "外掛的確認紀錄格式錯誤（" << trust.error << "），已另存"
                                       << QFileInfo(backup).fileName() << "，從空的紀錄開始";
    } else if (files == nullptr && !trust.plugins.contains(id)) {
        return false;
    }
    if (files != nullptr) {
        trust.plugins.insert(id, *files);
    } else {
        trust.plugins.remove(id);
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(serializeTrust(trust.plugins)) < 0 ||
        !out.commit()) {
        return trustError(QStringLiteral("無法寫入外掛的確認紀錄：%1").arg(out.errorString()),
                          "updatePluginTrust");
    }
    return true;
}

QString describeFileDifference(const PluginFileHashes& trusted, const PluginFileHashes& actual) {
    for (auto it = trusted.begin(); it != trusted.end(); ++it) {
        if (!actual.contains(it.key())) {
            return QStringLiteral("少了 %1").arg(it.key());
        }
        if (actual.value(it.key()) != it.value()) {
            return QStringLiteral("%1 的內容變了").arg(it.key());
        }
    }
    for (auto it = actual.begin(); it != actual.end(); ++it) {
        if (!trusted.contains(it.key())) {
            return QStringLiteral("新增了 %1").arg(it.key());
        }
    }
    return {};
}

} // namespace auralis::core
