#pragma once

#include <auralis/result.h>
#include <auralis/track_ref.h>

#include <QByteArray>
#include <QString>

#include <optional>

namespace auralis::core {

/// 音樂檔的大小與修改時間：和快取裡的不同就要重算。
struct FileStamp {
    qint64 size = 0;
    qint64 mtimeNs = 0; ///< Unix 奈秒

    friend bool operator==(const FileStamp&, const FileStamp&) = default;
};

/// 這首現在的檔案大小與修改時間（只讀目錄資訊，不開音樂檔）。CUE 曲目要看 .cue 與它指向的音訊檔，
/// 兩者的大小相加、修改時間相加，任何一個改了都會不同。檔案不在、.cue 讀不到時沒有值。
/// 執行緒：工作執行緒。
std::optional<FileStamp> fileStamp(const TrackRef& track);

/// waveform_cache 資料表的讀寫，全部集中在這裡。每次呼叫自己開一條連線，沒有跨呼叫的交易。
/// 執行緒：任何非 UI 執行緒。
class WaveformCache {
public:
    /// 最多留幾首；一首約 1 KB，全滿約 20 MB。
    static constexpr int kMaxEntries = 20000;

    explicit WaveformCache(QString databasePath, int maxEntries = kMaxEntries);

    /// 找這首的輪廓並記下「剛用過」；沒有、檔案改過或是舊算法算的時候是空的 QByteArray。
    Result<QByteArray> find(const TrackRef& track, const FileStamp& stamp) const;
    /// 存一首（已經有就取代），超過上限時刪掉最久沒用的。
    Result<qint64> store(const TrackRef& track, const FileStamp& stamp,
                         const QByteArray& peaks) const;

private:
    QString m_databasePath;
    int m_maxEntries;
};

} // namespace auralis::core
