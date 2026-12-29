// 播放紀錄（AC-30-1、AC-30-6）：門檻判斷（PlayCounter）、跟著播放服務的訊號累計（PlayHistory）、
// 一次播放只寫一筆（PlayRecord）、寫進 play_events（databaseWriter）。
// 「同一次播放」的界線見 PlaybackServiceImpl::playStarted。
#include "playback/play_history.h"

#include "library/sqlite_connection.h"
#include "playback/playback_service_impl.h"

#include <auralis/job_runner.h>
#include <auralis/library_query.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QLoggingCategory>

#include <algorithm>

Q_DECLARE_LOGGING_CATEGORY(lcPlayback)

namespace auralis::core {

namespace {

/// 長度不知道、或長度的一半超過時用的門檻：4 分鐘。
constexpr qint64 kMaxThresholdMs = 4 * 60 * 1000;

} // namespace

qint64 PlayCounter::thresholdMs(qint64 durationMs) {
    return durationMs > 0 ? std::min(durationMs / 2, kMaxThresholdMs) : kMaxThresholdMs;
}

void PlayCounter::start(const TrackRef& track, qint64 durationMs) {
    m_track = track;
    m_durationMs = durationMs;
    m_listenedMs = 0;
    m_lastMs = 0;
    m_counted = false;
}

void PlayCounter::rebase() {
    m_lastMs.reset();
}

bool PlayCounter::advance(qint64 positionMs) {
    if (!m_track) {
        return false;
    }
    if (m_lastMs && positionMs > *m_lastMs) {
        m_listenedMs += positionMs - *m_lastMs;
    }
    m_lastMs = positionMs;
    if (m_counted || m_listenedMs < thresholdMs(m_durationMs)) {
        return false;
    }
    m_counted = true;
    return true;
}

PlayHistory::Writer PlayHistory::databaseWriter(const QString& databasePath) {
    // 主程式在 CoreServices 建好之後才設資料庫路徑，所以存參考、寫入時才讀；
    // 路徑在任何播放之前就設好，之後不再改，工作執行緒讀它不會和 UI 執行緒衝突
    return [&databasePath](const PlayEvent& event, std::optional<qint64> rowId) -> Result<qint64> {
        const QString path = databasePath;
        if (path.isEmpty()) {
            return Error{QStringLiteral("沒有資料庫"), 0, QStringLiteral("PlayHistory")};
        }
        auto db = SqliteConnection::open(path);
        if (!db) {
            return db.error();
        }
        if (rowId) {
            const auto updated = db.value()->execute(
                QStringLiteral("UPDATE play_events SET listened_ms = ? WHERE id = ?"),
                {event.listenedMs, *rowId});
            return updated ? Result<qint64>(*rowId) : Result<qint64>(updated.error());
        }
        const auto inserted = db.value()->query(
            QStringLiteral("INSERT INTO play_events(path, path_key, subsong, played_at, "
                           "listened_ms, duration_ms) VALUES (?, ?, ?, ?, ?, ?) RETURNING id"),
            {event.path, event.pathKey, static_cast<qint64>(event.subsong), event.playedAt,
             event.listenedMs, event.durationMs > 0 ? QVariant(event.durationMs) : QVariant()});
        if (!inserted) {
            return inserted.error();
        }
        return inserted.value().constFirst().constFirst().toLongLong();
    };
}

Result<qint64> PlayRecord::save(const PlayEventWriter& write, const PlayEvent& event) {
    // 寫入期間也拿著鎖：同一次播放的另一個工作要等這次有了 id 才知道該更新哪一筆
    const std::lock_guard lock(m_mutex);
    if (m_rowId && event.listenedMs <= m_savedMs) {
        return *m_rowId;
    }
    auto written = write(event, m_rowId);
    if (written) {
        m_rowId = written.value();
        m_savedMs = event.listenedMs;
    }
    return written;
}

PlayHistory::PlayHistory(PlaybackServiceImpl& playback, JobRunner& jobs, Writer write,
                         QObject* parent)
    : QObject(parent), m_playback(playback), m_jobs(jobs), m_write(std::move(write)) {
    connect(&m_playback, &PlaybackServiceImpl::playStarted, this, &PlayHistory::onPlayStarted);
    connect(&m_playback, &PlaybackServiceImpl::seeked, this, [this] { m_counter.rebase(); });
    connect(&m_playback, &PlaybackService::positionChanged, this, &PlayHistory::onPosition);
    connect(&m_playback, &PlaybackService::stateChanged, this,
            [this](PlaybackService::State state) {
                // 暫停、停止期間的位置（暫停中跳轉、停止回到 0）不算；繼續時從那時的位置重新起算
                m_counter.rebase();
                if (state == PlaybackService::State::Stopped) {
                    updateListened();
                }
            });
    // 登出、關機時程式可能等不到解構，結束事件迴圈時先送一次（盡力而為）
    if (auto* app = QCoreApplication::instance()) {
        connect(app, &QCoreApplication::aboutToQuit, this, &PlayHistory::updateListened);
    }
}

PlayHistory::~PlayHistory() {
    updateListened();
}

void PlayHistory::onPlayStarted(bool continuing) {
    const auto entry = m_playback.currentEntry();
    if (!entry) {
        return;
    }
    const bool sameTrack = m_counter.active() && m_counter.track().path == entry->track.path &&
                           m_counter.track().subsong == entry->track.subsong;
    if (continuing && sameTrack) {
        m_counter.rebase();
        return;
    }
    updateListened(); // 上一次播放結束了
    m_record.reset();
    m_counter.start(entry->track, m_playback.durationMs());
    m_startedAt = QDateTime::currentMSecsSinceEpoch();
}

void PlayHistory::onPosition(qint64 positionMs) {
    if (m_playback.state() != PlaybackService::State::Playing) {
        return;
    }
    if (m_counter.advance(positionMs)) {
        m_record = std::make_shared<PlayRecord>();
        submit();
    }
}

void PlayHistory::updateListened() {
    if (m_record && m_counter.listenedMs() > m_submittedMs) {
        submit();
    }
}

void PlayHistory::submit() {
    const TrackRef& track = m_counter.track();
    const PlayEvent event{track.path,  pathKey(track.path),    track.subsong,
                          m_startedAt, m_counter.listenedMs(), m_counter.durationMs()};
    m_submittedMs = event.listenedMs;
    // 資料庫寫入在背景執行緒（同掃描寫入）；工作只帶值與這次播放共用的那一筆，不碰這個物件
    m_jobs.submit(QStringLiteral("記錄播放"),
                  [write = m_write, record = m_record, event](JobContext&) {
                      const auto written = record->save(write, event);
                      if (!written) {
                          qCWarning(lcPlayback).noquote()
                              << "播放紀錄寫入失敗：" << event.path << written.error().message;
                      }
                  });
}

} // namespace auralis::core
