#include "waveform/waveform_service.h"

#include "waveform/waveform_analyzer.h"

#include <auralis/audio_source.h>
#include <auralis/library_query.h>
#include <auralis/playback_service.h>

#include <QLoggingCategory>

#include <algorithm>

Q_LOGGING_CATEGORY(lcWaveform, "auralis.waveform")

namespace auralis::core {

namespace {

/// 解構時等工作多久寫一次日誌（工作每約半秒的音訊檢查一次取消，平常幾毫秒就停）。
constexpr int kCloseWarnMs = 7000;

} // namespace

WaveformService::WaveformService(PlaybackService& playback, const SourceRegistry& sources,
                                 JobRunner& jobs, const QString& databasePath, QObject* parent)
    : QObject(parent), m_playback(playback), m_sources(sources), m_jobs(jobs),
      m_databasePath(databasePath) {
    connect(&m_playback, &PlaybackService::trackChanged, this, [this] {
        m_settled.clear(); // 算不出來的那首可能已經換成好的檔案
        recheckAll();      // 預先算好的下一首也可能換過了
        refresh();
    });
    connect(&m_playback, &PlaybackService::queueChanged, this, &WaveformService::refresh);
    connect(&m_playback, &PlaybackService::stateChanged, this, &WaveformService::refresh);
    connect(&m_playback, &PlaybackService::repeatModeChanged, this, &WaveformService::refresh);
    connect(&m_jobs, &JobRunner::finished, this,
            [this](quint64 id, const QString&, JobRunner::Outcome outcome) {
                onFinished(id, outcome);
            });
}

WaveformService::~WaveformService() {
    if (m_job) {
        m_jobs.cancel(m_job->id);
    }
    // 一定要等到：放著不管的話工作會用到已經解構的音源註冊表
    while (!m_gate->close(kCloseWarnMs)) {
        qCWarning(lcWaveform) << "還在等波形輪廓的工作結束";
    }
}

void WaveformService::recheckAll() {
    m_unchecked = QSet<QString>(m_results.keyBegin(), m_results.keyEnd());
}

void WaveformService::refresh() {
    m_wanted.clear();
    const auto add = [this](const TrackRef& track) {
        const QString key = pathKey(track.path) + QLatin1Char('#') + QString::number(track.subsong);
        m_wanted.append({key, track});
    };
    if (const auto current = m_playback.currentEntry()) {
        add(current->track);
        const QList<QueueEntry> queue = m_playback.queue();
        qsizetype next = m_playback.currentIndex() + 1;
        if (next >= queue.size() && m_playback.repeatMode() == PlaybackService::RepeatMode::All) {
            next = 0;
        }
        if (next < queue.size()) {
            add(queue.at(next).track);
        }
    }
    const auto wanted = [this](const QString& key) {
        return std::any_of(m_wanted.cbegin(), m_wanted.cend(),
                           [&key](const Item& item) { return item.key == key; });
    };
    m_results.removeIf([&](const auto& entry) { return !wanted(entry.key()); });
    m_unchecked.removeIf([&](const QString& key) { return !wanted(key); });
    m_missing.removeIf([&](const QString& key) { return !wanted(key); });
    m_settled.removeIf([&](const QString& key) { return !wanted(key); });
    if (m_playback.state() == PlaybackService::State::Stopped) {
        m_settled.clear();
        recheckAll();
    }

    // 換曲的當下就換成新曲的輪廓或清空，畫面不會把上一首的輪廓畫在下一首
    const QByteArray peaks =
        m_wanted.isEmpty() ? QByteArray() : m_results.value(m_wanted.constFirst().key).peaks;
    if (peaks != m_peaks) {
        m_peaks = peaks;
        emit changed();
    }
    schedule();
}

void WaveformService::schedule() {
    const Item* pending = nullptr;
    // 停止時不讀使用者的檔案（可能正要搬移或退出磁碟）
    if (m_playback.state() != PlaybackService::State::Stopped) {
        for (const Item& item : std::as_const(m_wanted)) {
            // 正在核對的那首已經有輪廓，也要等它做完
            const bool running = m_job && m_job->key == item.key;
            if (running || m_unchecked.contains(item.key) ||
                (!m_results.contains(item.key) && !m_settled.contains(item.key))) {
                pending = &item;
                break;
            }
        }
    }
    if (m_job) {
        // 目前這首優先：正在做的不是最該做的那首就取消，等它結束（onFinished）再排新的，
        // 所以連按下一首也不會同時讀好幾個檔案
        if (pending == nullptr || pending->key != m_job->key) {
            m_jobs.cancel(m_job->id);
        }
        return;
    }
    if (pending != nullptr) {
        submit(*pending);
    }
}

void WaveformService::submit(const Item& item) {
    auto outcome = std::make_shared<Outcome>();
    const TrackRef track = item.track;
    const WaveformCache cache(m_databasePath);
    quint64 id = 0;
    if (!m_missing.contains(item.key)) {
        // 上次算不出來時的檔案；外層沒有值表示沒有失敗過
        std::optional<std::optional<FileStamp>> failedAt;
        if (const auto it = m_failed.constFind(item.key); it != m_failed.cend()) {
            failedAt = *it;
        }
        m_unchecked.remove(item.key);
        const auto known = m_results.value(item.key).stamp;
        id = m_jobs.submit(
            kJobName, [gate = m_gate, outcome, track, cache, failedAt, known](JobContext& context) {
                const JobGate::Pass pass(*gate);
                if (!pass || context.isCancelled()) {
                    return;
                }
                const auto stamp = fileStamp(track);
                outcome->stamp = stamp;
                if (stamp && known == stamp) {
                    outcome->unchanged = true;
                    return;
                }
                if (failedAt && *failedAt == stamp) {
                    outcome->failed = true; // 檔案沒變，不再試
                    return;
                }
                if (!stamp) {
                    qCInfo(lcWaveform).noquote() << "沒有波形輪廓：" << track.path << "讀不到檔案";
                    outcome->failed = true;
                    return;
                }
                const auto found = cache.find(track, *stamp);
                if (!found) {
                    qCWarning(lcWaveform).noquote()
                        << "讀不到波形輪廓的快取：" << found.error().message;
                }
                outcome->peaks = found ? found.value() : QByteArray();
                outcome->missing = outcome->peaks.isEmpty();
            });
    } else {
        id = m_jobs.submit(
            kJobName,
            [gate = m_gate, outcome, track, cache, &sources = m_sources](JobContext& context) {
                const JobGate::Pass pass(*gate);
                if (!pass) {
                    return;
                }
                const auto fail = [&](const QString& reason) {
                    qCInfo(lcWaveform).noquote() << "沒有波形輪廓：" << track.path << reason;
                    outcome->failed = true;
                };
                // 要暫緩時離開這一圈（關檔）再停住，恢復後從頭重算：暫緩可能很久，
                // 不能一直開著使用者的檔案。停住時也沒有握著鎖或開著資料庫
                while (true) {
                    context.waitWhileDeferred();
                    if (context.isCancelled()) {
                        return;
                    }
                    const auto stamp = fileStamp(track);
                    outcome->stamp = stamp;
                    const auto source = sources.openTrack(track);
                    if (!stamp || !source) {
                        fail(source ? QStringLiteral("讀不到檔案") : source.error().message);
                        return;
                    }
                    const auto peaks = analyzeWaveform(*source.value(), [&context] {
                        return context.isCancelled() || context.shouldDefer();
                    });
                    if (!peaks) {
                        fail(peaks.error().message);
                        return;
                    }
                    if (peaks.value().isEmpty()) {
                        continue; // 取消或要暫緩
                    }
                    if (fileStamp(track) != stamp) {
                        fail(QStringLiteral("分析途中檔案改變了"));
                        return;
                    }
                    outcome->peaks = peaks.value();
                    // 存不進去時這次照樣顯示，下次再算
                    if (const auto stored = cache.store(track, *stamp, peaks.value()); !stored) {
                        qCWarning(lcWaveform).noquote()
                            << "波形輪廓存不進快取：" << stored.error().message;
                    }
                    return;
                }
            },
            JobRunner::JobClass::DeferWhilePlaying);
    }
    m_job = Job{id, item.key, outcome};
}

void WaveformService::onFinished(quint64 id, JobRunner::Outcome outcome) {
    if (!m_job || m_job->id != id) {
        return;
    }
    const Job job = *m_job;
    m_job.reset();
    if (!job.outcome->peaks.isEmpty()) {
        m_results.insert(job.key, {job.outcome->peaks, job.outcome->stamp});
        m_failed.remove(job.key);
        m_missing.remove(job.key); // 下次先核對檔案，不直接分析
    } else if (job.outcome->failed || outcome == JobRunner::Outcome::Failed) {
        m_results.remove(job.key);
        m_failed.insert(job.key, job.outcome->stamp);
        m_settled.insert(job.key);
        m_missing.remove(job.key); // 下次先比對檔案，不直接分析
    } else if (job.outcome->missing) {
        m_results.remove(job.key); // 檔案變了：先清掉舊的，新的可能要等很久才算
        m_missing.insert(job.key);
    } else if (!job.outcome->unchanged && m_results.contains(job.key)) {
        m_unchecked.insert(job.key); // 核對到一半被取消
    }
    // 結果的那首可能已經不需要了：refresh 會丟掉它
    refresh();
}

} // namespace auralis::core
