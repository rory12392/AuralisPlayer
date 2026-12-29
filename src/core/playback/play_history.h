#pragma once

#include <auralis/result.h>
#include <auralis/track_ref.h>

#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <mutex>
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
    /// 這次播放到目前為止實際聽的時間（毫秒）：算一次時先記當下的，播放結束時更新（AC-30-6）。
    qint64 listenedMs = 0;
    /// 曲目長度（毫秒）；不知道時 -1，寫成 NULL。
    qint64 durationMs = -1;
};

/// 寫一筆的函式，在 JobRunner 的工作執行緒呼叫：rowId 沒有值時新增完整的一筆，有值時只更新
/// 那一筆的已聽時間。回傳那一筆的 id。
using PlayEventWriter =
    std::function<Result<qint64>(const PlayEvent& event, std::optional<qint64> rowId)>;

/// 同一次播放的新增與更新工作共用的狀態（AC-30-6）。執行緒池不保證先後，所以誰先跑到誰新增、
/// 之後的只在已聽時間變長時更新：不管順序，最後都是一筆、值是最長的那個。任何執行緒都可以呼叫。
class PlayRecord {
public:
    /// 用 write 寫進 event；已經寫過一樣長或更長的時間時不寫，回傳原本那筆的 id。
    /// 新增失敗時沒有留下 id，下一次 save 會重新新增完整的一筆。
    Result<qint64> save(const PlayEventWriter& write, const PlayEvent& event);

private:
    std::mutex m_mutex;
    std::optional<qint64> m_rowId;
    qint64 m_savedMs = 0;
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

/// 核心的播放紀錄服務（AC-30-1、AC-30-6）：在 UI 執行緒跟著播放服務的訊號累計實際聽到的時間，
/// 到門檻時把一筆交給 JobRunner 在背景寫入，換到新的一次播放、停止、關閉程式時把那一筆的
/// 已聽時間更新成實際聽的；音訊與解碼執行緒都不碰（Architecture §8）。
/// 寫入失敗只寫日誌，不影響播放、不通知。只在 UI 執行緒使用。
class PlayHistory final : public QObject {
    Q_OBJECT

public:
    using Writer = PlayEventWriter;

    /// 寫進 databasePath 的 play_events（每次開一條連線，任何執行緒）；路徑空的時回傳錯誤。
    /// databasePath 以參考保存、寫入時才讀（CoreServices 建構之後主程式才設路徑），
    /// 要活得比回傳的函式久，而且第一次寫入之後不再改。
    static Writer databaseWriter(const QString& databasePath);

    PlayHistory(PlaybackServiceImpl& playback, JobRunner& jobs, Writer write,
                QObject* parent = nullptr);
    /// 關閉程式時還在播（或暫停中）的那一次也更新；jobs 要活得比這個物件久，它解構時會寫完。
    ~PlayHistory() override;

    /// 目前這次播放已聽的時間（測試用）。
    qint64 listenedMs() const { return m_counter.listenedMs(); }

private:
    void onPlayStarted(bool continuing);
    void onPosition(qint64 positionMs);
    /// 這次播放已經算一次、而且上次送出之後又多聽了時，送出更新（重複呼叫無害）。
    void updateListened();
    /// 把這次播放目前的內容交給 JobRunner 寫入。
    void submit();

    PlaybackServiceImpl& m_playback;
    JobRunner& m_jobs;
    Writer m_write;
    PlayCounter m_counter;
    qint64 m_startedAt = 0;
    /// 這次播放的那一筆；還沒算一次時是空的。
    std::shared_ptr<PlayRecord> m_record;
    /// 上次送出的已聽時間。
    qint64 m_submittedMs = 0;
};

} // namespace auralis::core
