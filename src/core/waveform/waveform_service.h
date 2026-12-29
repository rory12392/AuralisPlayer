#pragma once

#include "waveform/waveform_cache.h"

#include <auralis/job_gate.h>
#include <auralis/job_runner.h>
#include <auralis/track_ref.h>

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

#include <memory>
#include <optional>

namespace auralis {
class PlaybackService;
class SourceRegistry;
} // namespace auralis

namespace auralis::core {

/// 目前曲目的波形輪廓（AC-37-5）：跟著播放服務的訊號，先找快取，沒有才在背景讀整首來算。
/// 只管目前這首與佇列的下一首，一次只有一個工作；不再需要的馬上取消。讀快取用 Normal，
/// 分析用 DeferWhilePlaying（播放中暫緩背景工作時關檔等待，恢復後從頭重算，AC-32-3）。
/// 停止播放時不開始新的分析。算不出來的曲目，檔案沒變就不再試。只讀音樂檔。
/// 換曲與停止後再播放時，在背景核對已經有的輪廓：檔案沒變就沿用，變了就先清掉再重算。
/// 執行緒：只在 UI 執行緒使用。
class WaveformService final : public QObject {
    Q_OBJECT

public:
    /// 背景工作的名稱；狀態列不顯示這個名稱的工作（每首都會有一件，不必打擾使用者）。
    static inline const QString kJobName = QStringLiteral("波形輪廓");

    /// databasePath 以參考保存、排工作時才讀（CoreServices 建構之後主程式才設路徑）。
    WaveformService(PlaybackService& playback, const SourceRegistry& sources, JobRunner& jobs,
                    const QString& databasePath, QObject* parent = nullptr);
    /// 取消並等目前的工作結束：工作用到的音源註冊表比 JobRunner 早解構。
    ~WaveformService() override;

    /// 目前曲目的輪廓（kWaveformPoints 個位元組，見 waveform_analyzer.h）；
    /// 沒有曲目、還沒算好、算不出來時是空的。
    QByteArray peaks() const { return m_peaks; }

signals:
    void changed();

private:
    struct Item {
        QString key;
        TrackRef track;
    };
    /// 工作寫、結束後 UI 執行緒讀。
    struct Outcome {
        QByteArray peaks;
        bool unchanged = false;         ///< 核對過，檔案和算的時候一樣
        bool missing = false;           ///< 快取裡沒有，要分析
        bool failed = false;            ///< 算不出來
        std::optional<FileStamp> stamp; ///< 開始時的檔案；讀不到時沒有值
    };
    struct Job {
        quint64 id = 0;
        QString key;
        std::shared_ptr<Outcome> outcome;
    };
    struct Known {
        QByteArray peaks;
        std::optional<FileStamp> stamp; ///< 算的時候的檔案
    };

    /// 已經有的輪廓下次播放時都要重新核對檔案。
    void recheckAll();
    /// 重新決定需要哪兩首，換掉目前的輪廓，再排工作。
    void refresh();
    void schedule();
    void submit(const Item& item);
    void onFinished(quint64 id, JobRunner::Outcome outcome);

    PlaybackService& m_playback;
    const SourceRegistry& m_sources;
    JobRunner& m_jobs;
    const QString& m_databasePath;
    std::shared_ptr<JobGate> m_gate = std::make_shared<JobGate>();

    QByteArray m_peaks;
    /// 目前這首、下一首（可能只有一首或沒有）。
    QList<Item> m_wanted;
    /// 以下五個以曲目身分為鍵；前四個只留 m_wanted 裡的。
    QHash<QString, Known> m_results;
    /// m_results 裡還沒核對檔案有沒有變的；開始核對時拿掉。
    QSet<QString> m_unchecked;
    QSet<QString> m_missing;
    /// 已經確定算不出來、先不再排的；換曲與停止時清空，下次先比對檔案有沒有變。
    QSet<QString> m_settled;
    /// 算不出來時的檔案大小與時間（檔案讀不到時沒有值）。
    QHash<QString, std::optional<FileStamp>> m_failed;
    std::optional<Job> m_job;
};

} // namespace auralis::core
