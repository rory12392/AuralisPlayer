#include "offline_paths.h"

#include <auralis/content_path.h>

#include <QDir>
#include <QFileInfo>

namespace auralis::app {

namespace {

QString normalized(const QString& path, const QString& workingDir) {
    const QString absolute =
        QDir::isAbsolutePath(path) ? path : workingDir + QLatin1Char('/') + path;
    return QDir::toNativeSeparators(QDir::cleanPath(absolute));
}

/// path 在 root 底下（不含 root 本身）；兩者都已正規化，Windows 路徑不分大小寫。
bool isUnder(const QString& path, const QString& root) {
    if (root.isEmpty()) {
        return false;
    }
    const QString prefix = root.endsWith(QLatin1Char('\\')) ? root : root + QLatin1Char('\\');
    return path.startsWith(prefix, Qt::CaseInsensitive);
}

Error rejected(const QString& message) {
    return Error{message, 0, QStringLiteral("checkRenderOutput")};
}

QString statusText(ContentPathStatus status) {
    switch (status) {
    case ContentPathStatus::NetworkPath:
        return QStringLiteral("是網路路徑");
    case ContentPathStatus::DevicePath:
        return QStringLiteral("是裝置路徑");
    case ContentPathStatus::DeviceName:
        return QStringLiteral("含裝置名稱");
    case ContentPathStatus::ProtocolPrefix:
        return QStringLiteral("帶協定前綴");
    case ContentPathStatus::LinkInPath:
        return QStringLiteral("經過符號連結或 junction（另一邊可能在允許的資料夾外面）");
    case ContentPathStatus::NotFound:
        return QStringLiteral("上層資料夾不存在或讀不到");
    case ContentPathStatus::InvalidPath:
    case ContentPathStatus::Usable:
        break;
    }
    return QStringLiteral("不是有效的本機路徑（含不允許的字元或替代資料流）");
}

} // namespace

Result<QString> checkRenderOutput(const QString& path, const QString& workingDir,
                                  const RenderOutputRules& rules) {
    const QString output = normalized(path, workingDir);
    const QString suffix = QFileInfo(output).suffix().toLower();
    if (suffix != QLatin1String("wav") && suffix != QLatin1String("dsf")) {
        return rejected(
            QStringLiteral("--out 的副檔名要是 .wav（PCM）或 .dsf（DSD）：%1").arg(output));
    }
    QString root;
    QStringList roots;
    for (const QString& allowed : rules.allowedRoots) {
        if (allowed.isEmpty()) {
            continue;
        }
        const QString candidate = normalized(allowed, workingDir);
        roots << candidate;
        if (root.isEmpty() && isUnder(output, candidate)) {
            root = candidate;
        }
    }
    if (root.isEmpty()) {
        return rejected(QStringLiteral("輸出只能放在資料夾或研究資料夾底下（%1），拒絕：%2")
                            .arg(roots.join(QStringLiteral("、")), output));
    }
    for (const QString& forbidden : rules.forbiddenRoots) {
        const QString folder = normalized(forbidden, workingDir);
        if (isUnder(output, folder) || output.compare(folder, Qt::CaseInsensitive) == 0) {
            return rejected(QStringLiteral("不能寫進音樂資料夾（%1）：%2").arg(folder, output));
        }
    }
    if (!rules.input.isEmpty() &&
        output.compare(normalized(rules.input, workingDir), Qt::CaseInsensitive) == 0) {
        return rejected(QStringLiteral("輸出不能是輸入檔本身：%1").arg(output));
    }
    // 起點之後一層一層看目錄項目（不跟隨連結）；字串上的網路、裝置路徑在查詢前就拒絕
    const ContentPathCheck file = checkContentPath(output, root);
    if (file.usable()) {
        if (QFileInfo(file.path).isDir()) {
            return rejected(QStringLiteral("輸出路徑是資料夾：%1").arg(output));
        }
        if (!rules.overwrite) {
            return rejected(
                QStringLiteral("輸出檔已存在（要取代請加 --overwrite）：%1").arg(output));
        }
        return file.path;
    }
    if (file.status != ContentPathStatus::NotFound) {
        return rejected(QStringLiteral("輸出路徑%1：%2").arg(statusText(file.status), output));
    }
    // 檔案還不存在：往上找到存在的那一層（同樣不能經過連結），再建出中間的資料夾
    const QString parent = QDir::toNativeSeparators(QFileInfo(output).absolutePath());
    QString existing = parent;
    while (true) {
        const ContentPathCheck level = checkContentPath(existing, root);
        if (level.usable()) {
            break;
        }
        if (level.status != ContentPathStatus::NotFound || !isUnder(existing, root)) {
            return rejected(
                QStringLiteral("輸出路徑%1：%2").arg(statusText(level.status), existing));
        }
        existing = QDir::toNativeSeparators(QFileInfo(existing).absolutePath());
    }
    if (!QDir().mkpath(parent)) {
        return rejected(QStringLiteral("無法建立資料夾：%1").arg(parent));
    }
    const ContentPathCheck created = checkContentPath(parent, root);
    if (!created.usable()) {
        return rejected(QStringLiteral("輸出路徑%1：%2").arg(statusText(created.status), parent));
    }
    return QDir::toNativeSeparators(QDir(created.path).filePath(QFileInfo(output).fileName()));
}

} // namespace auralis::app
