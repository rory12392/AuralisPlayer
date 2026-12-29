#include "plugins/plugin_crash_guard.h"

#include "plugins/plugin_manager_keys.h"
#include "plugins/plugin_manifest.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>

namespace auralis::core {

namespace {

constexpr int kVersion = 1;
/// 標記與紀錄都很小；超過就當成損毀（不把整個大檔讀進來）。
constexpr qint64 kMaxFileSize = 1024 * 1024;
/// 日誌裡的標記名稱。
constexpr const char* kInitMarkerName = "初始化標記";
constexpr const char* kPlayingMarkerName = "播放中標記";

QString kindName(PluginCrashKind kind) {
    return kind == PluginCrashKind::SuspectedCrash ? QStringLiteral("suspectedCrash")
                                                   : QStringLiteral("initFailed");
}

std::optional<PluginCrashKind> kindFromName(const QString& name) {
    if (name == QLatin1String("initFailed")) {
        return PluginCrashKind::InitFailed;
    }
    if (name == QLatin1String("suspectedCrash")) {
        return PluginCrashKind::SuspectedCrash;
    }
    return std::nullopt;
}

bool isHash(const QString& text) {
    if (text.size() != 64) {
        return false;
    }
    for (const QChar c : text) {
        if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) ||
              (c >= QLatin1Char('a') && c <= QLatin1Char('f')))) {
            return false;
        }
    }
    return true;
}

/// 讀一個 JSON 物件（version 要對）；檔案不在、讀不到或格式錯時回傳 nullopt（後兩者寫日誌）。
std::optional<QJsonObject> readObject(const QString& path) {
    QFile file(path);
    if (!file.exists()) {
        return std::nullopt;
    }
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxFileSize) {
        qCWarning(lcPlugins).noquote() << "外掛的當掉標記讀不到，當成沒有：" << path;
        return std::nullopt;
    }
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject() ||
        document.object().value(QStringLiteral("version")).toInt() != kVersion) {
        qCWarning(lcPlugins).noquote() << "外掛的當掉標記格式錯誤，當成沒有：" << path;
        return std::nullopt;
    }
    return document.object();
}

/// 暫存檔再改名：當掉時只會留下完整的舊檔或新檔。
void writeObject(const QString& path, const QJsonObject& object) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(QJsonDocument(object).toJson(QJsonDocument::Compact)) < 0 || !file.commit()) {
        qCWarning(lcPlugins).noquote() << "寫不進外掛的當掉標記：" << path << file.errorString();
    }
}

/// 刪標記；what 是日誌裡的名稱。本來就不在也算成功；刪不掉時寫警告、回傳 false：呼叫端要記得
/// 之後再刪，不然下次啟動會誤判成當掉。
bool removeMarker(const QString& path, const char* what) {
    QFile marker(path);
    if (marker.remove() || !marker.exists()) {
        return true;
    }
    qCWarning(lcPlugins).noquote()
        << QStringLiteral("刪不掉%1 %2：").arg(QString::fromUtf8(what), QFileInfo(path).fileName())
        << marker.errorString();
    return false;
}

QJsonArray toArray(const QList<PluginMark>& plugins) {
    QJsonArray array;
    for (const PluginMark& mark : plugins) {
        array.append(QJsonObject{{QStringLiteral("id"), mark.id},
                                 {QStringLiteral("hash"), QString::fromLatin1(mark.hash)}});
    }
    return array;
}

/// 標記裡的外掛；任何一筆不合規則就整個當成損毀（空的）。
QList<PluginMark> marksFrom(const QJsonObject& marker, const QString& path) {
    QList<PluginMark> result;
    for (const QJsonValue& value : marker.value(QStringLiteral("plugins")).toArray()) {
        const QJsonObject item = value.toObject();
        const QString id = item.value(QStringLiteral("id")).toString();
        const QString hash = item.value(QStringLiteral("hash")).toString();
        if (!isValidPluginId(id) || !isHash(hash)) {
            qCWarning(lcPlugins).noquote() << "外掛的當掉標記格式錯誤，當成沒有：" << path;
            return {};
        }
        result.append({id, hash.toLatin1()});
    }
    return result;
}

} // namespace

QByteArray pluginFolderDigest(const PluginFileHashes& files) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    // QMap 依路徑排序，同一份清單一定得到同一個值
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        hash.addData(it.key().toUtf8());
        hash.addData(QByteArrayView("\n"));
        hash.addData(it.value());
        hash.addData(QByteArrayView("\n"));
    }
    return hash.result().toHex();
}

PluginCrashGuard::PluginCrashGuard(QString pluginsDir)
    : m_dir(std::move(pluginsDir)), m_session(QUuid::createUuid().toString(QUuid::WithoutBraces)) {}

QString PluginCrashGuard::initMarkerPath() const {
    return m_dir + QStringLiteral("/crash-init.json");
}

QString PluginCrashGuard::playingMarkerPath() const {
    return m_dir + QStringLiteral("/crash-playing.json");
}

QString PluginCrashGuard::recordPath() const {
    return m_dir + QStringLiteral("/crash-disabled.json");
}

QList<AutoDisabledPlugin> PluginCrashGuard::recover() {
    m_disabled.clear();
    if (const auto record = readObject(recordPath())) {
        const QJsonObject plugins = record->value(QStringLiteral("plugins")).toObject();
        for (auto it = plugins.constBegin(); it != plugins.constEnd(); ++it) {
            const QJsonObject item = it.value().toObject();
            const QString hash = item.value(QStringLiteral("hash")).toString();
            const auto kind = kindFromName(item.value(QStringLiteral("kind")).toString());
            if (isValidPluginId(it.key()) && isHash(hash) && kind) {
                m_disabled.insert(it.key(), {hash.toLatin1(), *kind});
            }
        }
    }
    QList<AutoDisabledPlugin> recovered;
    if (m_observeOnly) {
        return recovered;
    }
    // 回傳標記是不是還留著（刪不掉）
    const auto take = [&](const QString& path, PluginCrashKind kind, const char* what) {
        if (!QFileInfo::exists(path)) {
            return false;
        }
        if (const auto marker = readObject(path)) {
            const QString session = marker->value(QStringLiteral("session")).toString();
            for (const PluginMark& mark : marksFrom(*marker, path)) {
                const auto existing = m_disabled.constFind(mark.id);
                if (existing != m_disabled.cend() && existing->hash == mark.hash) {
                    continue;
                }
                m_disabled.insert(mark.id, {mark.hash, kind});
                recovered.append({mark.id, {}, kind});
                qCWarning(lcPlugins).noquote()
                    << "上次執行（工作階段" << session << "）異常結束，自動停用第三方外掛"
                    << mark.id << kindName(kind);
            }
        }
        return !removeMarker(path, what);
    };
    // 兩個標記都列到同一個外掛時，以初始化沒有完成為準（比較確定）
    m_initLeft = take(initMarkerPath(), PluginCrashKind::InitFailed, kInitMarkerName);
    m_playingLeft = take(playingMarkerPath(), PluginCrashKind::SuspectedCrash, kPlayingMarkerName);
    if (!recovered.isEmpty()) {
        saveRecord();
    }
    return recovered;
}

std::optional<PluginCrashKind> PluginCrashGuard::autoDisabled(const QString& id,
                                                              const QByteArray& hash) {
    const auto it = m_disabled.constFind(id);
    if (it == m_disabled.cend()) {
        return std::nullopt;
    }
    if (it->hash != hash) {
        // 外掛換了檔案：不沿用這個停用
        qCInfo(lcPlugins).noquote() << "第三方外掛" << id << "的檔案變了，取消自動停用";
        m_disabled.remove(id);
        saveRecord();
        return std::nullopt;
    }
    return it->kind;
}

bool PluginCrashGuard::clear(const QString& id) {
    if (m_disabled.remove(id) == 0) {
        return false;
    }
    saveRecord();
    return true;
}

void PluginCrashGuard::beginInit(const QString& phase, const QList<PluginMark>& plugins) {
    if (m_observeOnly) {
        return;
    }
    m_initLeft = false; // 換成有效的標記：endInit 之前不能刪
    writeObject(initMarkerPath(), {{QStringLiteral("version"), kVersion},
                                   {QStringLiteral("session"), m_session},
                                   {QStringLiteral("phase"), phase},
                                   {QStringLiteral("plugins"), toArray(plugins)}});
}

void PluginCrashGuard::endInit() {
    if (!m_observeOnly) {
        m_initLeft = !removeMarker(initMarkerPath(), kInitMarkerName);
    }
}

void PluginCrashGuard::setPlaying(const QList<PluginMark>& plugins) {
    if (m_observeOnly) {
        return;
    }
    if (m_initLeft) {
        m_initLeft = !removeMarker(initMarkerPath(), kInitMarkerName);
    }
    if (plugins.isEmpty()) {
        // 刪不掉時旗標留著：下次停止播放或程式結束前會再刪
        if ((m_playingWritten || m_playingLeft) &&
            removeMarker(playingMarkerPath(), kPlayingMarkerName)) {
            m_playingWritten = false;
            m_playingLeft = false;
        }
        return;
    }
    if (m_playingWritten) {
        return;
    }
    writeObject(playingMarkerPath(), {{QStringLiteral("version"), kVersion},
                                      {QStringLiteral("session"), m_session},
                                      {QStringLiteral("plugins"), toArray(plugins)}});
    m_playingWritten = true;
}

void PluginCrashGuard::saveRecord() const {
    if (m_observeOnly) {
        return;
    }
    if (m_disabled.isEmpty()) {
        QFile::remove(recordPath());
        return;
    }
    QJsonObject plugins;
    for (auto it = m_disabled.cbegin(); it != m_disabled.cend(); ++it) {
        plugins.insert(it.key(),
                       QJsonObject{{QStringLiteral("hash"), QString::fromLatin1(it->hash)},
                                   {QStringLiteral("kind"), kindName(it->kind)}});
    }
    writeObject(recordPath(),
                {{QStringLiteral("version"), kVersion}, {QStringLiteral("plugins"), plugins}});
}

} // namespace auralis::core
