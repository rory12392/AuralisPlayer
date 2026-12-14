#pragma once

#include <auralis/result.h>
#include <auralis/track_ref.h>

#include <QObject>
#include <QString>

#include <functional>
#include <optional>

namespace auralis {
class JobRunner;
}

namespace auralis::core {

class PlaybackServiceImpl;

/// play_events 的一列（AC-30-1）。
struct PlayEvent {
    QString path;
    QString pathKey;
    quint32 subsong = 0;
    /// 這次播放開始的時間（UTC Unix 毫秒）。
    qint64 playedAt = 0;
    /// 算一次的當下已聽的時間（毫秒）。
    qint64 listenedMs = 0;
    /// 曲目長度（毫秒）；不知道時 -1，寫成 NULL。
    qint64 durationMs = -1;
};

/// 一次播放「聽了多久、算不算一次」的累計（AC-30-1）。只有位置的差，沒有時鐘與執行緒；
/// 什麼時候是新的一次、什麼時候換起點由 PlayHistory 依播放服務的訊號決定。
class PlayCounter {
public:
    /// 長度的一半或 4 分鐘，先到的為準；長度 0 或不知道（負數）時只用 4 分鐘。
    static qint64 thresholdMs(qint64 durationMs);

    /// 新的一次播放，從位置 0 開始。
    void start(const TrackRef& track, qint64 durationMs);
    /// 位置不連續（跳轉、暫停後從目前位置重開）：下一個位置只當起點，不算時間。
    void rebase();
    /// 播放中的新位置：和上一個位置的差算進已聽時間（倒退不算）。
    /// 這一次剛好達到門檻時回傳 true（同一次播放只回傳一次）。
    bool advance(qint64 positionMs);

    bool active() const { return m_track.has_value(); }
    const TrackRef& track() const { return *m_track; }
    qint64 durationMs() const { return m_durationMs; }
    qint64 listenedMs() const { return m_listenedMs; }

private:
    std::optional<TrackRef> m_track;
    qint64 m_durationMs = -1;
    qint64 m_listenedMs = 0;
    std::optional<qint64> m_lastMs;
    bool m_counted = false;
};

/// 核心的播放紀錄服務（AC-30-1）：在 UI 執行緒跟著播放服務的訊號累計實際聽到的時間，
/// 到門檻時把一筆交給 JobRunner 在背景寫入；音訊與解碼執行緒都不碰（Architecture §8）。
/// 寫入失敗只寫日誌，不影響播放、不通知。只在 UI 執行緒使用。
class PlayHistory final : public QObject {
    Q_OBJECT

public:
    /// 寫一筆的函式，在 JobRunner 的工作執行緒呼叫。
    using Writer = std::function<Result<qint64>(const PlayEvent&)>;

    /// 寫進 databasePath 的 play_events（每次開一條連線，任何執行緒）；路徑空的時回傳錯誤。
    /// databasePath 以參考保存、寫入時才讀（CoreServices 建構之後主程式才設路徑），
    /// 要活得比回傳的函式久，而且第一次寫入之後不再改。
    static Writer databaseWriter(const QString& databasePath);

    PlayHistory(PlaybackServiceImpl& playback, JobRunner& jobs, Writer write,
                QObject* parent = nullptr);

    /// 目前這次播放已聽的時間（測試用）。
    qint64 listenedMs() const { return m_counter.listenedMs(); }

private:
    void onPlayStarted(bool continuing);
    void onPosition(qint64 positionMs);
    void submit(const PlayEvent& event);

    PlaybackServiceImpl& m_playback;
    JobRunner& m_jobs;
    Writer m_write;
    PlayCounter m_counter;
    qint64 m_startedAt = 0;
};

} // namespace auralis::core
