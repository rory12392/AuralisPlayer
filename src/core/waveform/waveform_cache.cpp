#include "waveform/waveform_cache.h"

#include "library/cue_tracks.h"
#include "library/file_enumerator.h"
#include "library/sqlite_connection.h"
#include "waveform/waveform_analyzer.h"

#include <auralis/library_query.h>

#include <QDateTime>
#include <QDir>

#include <windows.h>

#include <utility>

namespace auralis::core {

namespace {

bool addStamp(const QString& path, FileStamp& stamp) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(toLongPath(QDir::toNativeSeparators(path)).c_str(),
                              GetFileExInfoStandard, &data)) {
        return false;
    }
    // FILETIME 從 1601 年起、單位 100 奈秒
    constexpr qint64 kEpochDiff100ns = 116444736000000000LL;
    const qint64 ticks = (static_cast<qint64>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                         static_cast<qint64>(data.ftLastWriteTime.dwLowDateTime);
    stamp.size +=
        (static_cast<qint64>(data.nFileSizeHigh) << 32) | static_cast<qint64>(data.nFileSizeLow);
    stamp.mtimeNs += (ticks - kEpochDiff100ns) * 100;
    return true;
}

Result<std::unique_ptr<SqliteConnection>> openDatabase(const QString& path) {
    if (path.isEmpty()) {
        return Error{QStringLiteral("沒有資料庫"), 0, QStringLiteral("WaveformCache")};
    }
    return SqliteConnection::open(path);
}

} // namespace

std::optional<FileStamp> fileStamp(const TrackRef& track) {
    FileStamp stamp;
    if (!addStamp(track.path, stamp)) {
        return std::nullopt;
    }
    if (isCuePath(track.path)) {
        const auto cue = loadCue(track.path);
        if (!cue) {
            return std::nullopt;
        }
        for (const CueTrack& cueTrack : cue.value().sheet.tracks) {
            if (cueTrack.number == static_cast<int>(track.subsong)) {
                const auto file = static_cast<std::size_t>(cueTrack.fileIndex);
                return addStamp(cue.value().audioPaths[file], stamp) ? std::optional(stamp)
                                                                     : std::nullopt;
            }
        }
        return std::nullopt;
    }
    return stamp;
}

WaveformCache::WaveformCache(QString databasePath, int maxEntries)
    : m_databasePath(std::move(databasePath)), m_maxEntries(maxEntries) {}

Result<QByteArray> WaveformCache::find(const TrackRef& track, const FileStamp& stamp) const {
    auto db = openDatabase(m_databasePath);
    if (!db) {
        return db.error();
    }
    const QString key = pathKey(track.path);
    const auto subsong = static_cast<qint64>(track.subsong);
    const auto rows = db.value()->query(
        QStringLiteral("SELECT peaks FROM waveform_cache WHERE path_key = ? AND subsong = ? AND "
                       "file_size = ? AND file_mtime_ns = ? AND algorithm = ?"),
        {key, subsong, stamp.size, stamp.mtimeNs, kWaveformAlgorithm});
    if (!rows) {
        return rows.error();
    }
    if (rows.value().isEmpty()) {
        return QByteArray();
    }
    const QByteArray peaks = rows.value().constFirst().constFirst().toByteArray();
    if (peaks.size() != kWaveformPoints) {
        return QByteArray();
    }
    // 記不進使用時間（例如別的連線正在寫）時照樣用讀到的輪廓，只影響之後先刪哪一筆
    (void)db.value()->execute(
        QStringLiteral(
            "UPDATE waveform_cache SET last_used_at = ? WHERE path_key = ? AND subsong = ?"),
        {QDateTime::currentMSecsSinceEpoch(), key, subsong});
    return peaks;
}

Result<qint64> WaveformCache::store(const TrackRef& track, const FileStamp& stamp,
                                    const QByteArray& peaks) const {
    auto db = openDatabase(m_databasePath);
    if (!db) {
        return db.error();
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    auto stored = db.value()->execute(
        QStringLiteral("INSERT OR REPLACE INTO waveform_cache(path_key, subsong, file_size, "
                       "file_mtime_ns, algorithm, peaks, created_at, last_used_at) "
                       "VALUES (?, ?, ?, ?, ?, ?, ?, ?)"),
        {pathKey(track.path), static_cast<qint64>(track.subsong), stamp.size, stamp.mtimeNs,
         kWaveformAlgorithm, peaks, now, now});
    if (!stored) {
        return stored;
    }
    // 沒有超過時 LIMIT 是 0 或負的；負的在 SQLite 是「不限」，所以取到 0
    const auto trimmed = db.value()->execute(
        QStringLiteral("DELETE FROM waveform_cache WHERE rowid IN (SELECT rowid FROM "
                       "waveform_cache ORDER BY last_used_at, rowid LIMIT "
                       "max(0, (SELECT count(*) FROM waveform_cache) - ?))"),
        {m_maxEntries});
    if (!trimmed) {
        return trimmed;
    }
    return stored;
}

} // namespace auralis::core
