#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

class QThreadPool;

namespace auralis {

/// 交給背景工作的執行環境：查詢是否被取消、回報進度。只在工作自己的執行緒使用。
class JobContext {
public:
    /// 工作應該定期檢查，回傳 true 時盡快結束（可以直接 return）。
    bool isCancelled() const noexcept;
    /// 回報進度，fraction 介於 0 與 1；會以 JobRunner::progress 訊號送到 UI 執行緒。
    void reportProgress(double fraction);
    /// 檢查點：DeferWhilePlaying 的工作在暫緩期間停在這裡，直到恢復、被取消或 promote；
    /// 其他時候馬上返回。停住時把執行緒池的名額讓給別的工作。返回後要再看 isCancelled()。
    /// 呼叫時不能握著鎖或開著資料庫交易：可能停很久，會擋住播放清單等其他寫入。
    void waitWhileDeferred();
    /// 現在呼叫 waitWhileDeferred() 會不會停住；只讀、馬上返回。
    /// 開著檔案等資源的工作先看這個，放掉資源再去停。
    bool shouldDefer() const;

private:
    friend class JobRunner;
    struct State;
    JobContext(std::shared_ptr<State> state, quint64 id, class JobRunner* runner);
    std::shared_ptr<State> m_state;
    quint64 m_id;
    class JobRunner* m_runner;
};

/// 背景工作（掃描、R128、縮圖、LRCLIB…）的進入點與錯誤邊界。
/// 工作丟出的例外在這裡接住，該工作標記為失敗，不影響其他工作與程式。
/// 暫緩（US-32）：setDeferring(true) 期間 DeferWhilePlaying 的工作不開始，已經在跑的停在下一個
/// 檢查點（JobContext::waitWhileDeferred）。交進來的工作一定會執行一次：被取消的也是，函式開頭
/// 看到取消就返回。
/// submit()、cancel()、cancelAll()、setDeferring()、promote() 只在 UI 執行緒呼叫；
/// 訊號在 JobRunner 所在的執行緒發出。
class JobRunner : public QObject {
    Q_OBJECT

public:
    enum class Outcome { Succeeded, Failed, Cancelled };
    Q_ENUM(Outcome)

    /// DeferWhilePlaying：自動啟動、可以等的工作（自動掃描、補值、波形分析）。
    /// 使用者啟動的與目前曲目要用的一律 Normal。
    enum class JobClass { Normal, DeferWhilePlaying };
    Q_ENUM(JobClass)

    using Function = std::function<void(JobContext&)>;

    explicit JobRunner(int maxThreads = 0, QObject* parent = nullptr);
    /// 結束暫緩、取消全部工作並等它們結束。
    ~JobRunner() override;

    /// 排入一個工作，回傳工作編號（從 1 開始）。
    quint64 submit(const QString& name, Function function, JobClass jobClass = JobClass::Normal);
    /// 要求取消；工作要自己檢查 JobContext::isCancelled()。被暫緩的馬上放行。
    void cancel(quint64 id);
    void cancelAll();
    /// 等全部工作結束；msecs < 0 表示一直等。回傳是否在時限內結束。
    /// 被暫緩、還沒開始的工作不等，有這種工作時回傳 false。
    bool waitForDone(int msecs = -1);

    /// 開始或結束暫緩 DeferWhilePlaying 的工作；結束時被暫緩的馬上繼續。
    void setDeferring(bool on);
    /// 這個工作正被暫緩：還沒開始就被留住，或停在檢查點。任何執行緒。
    bool isDeferred(quint64 id) const;
    /// 正被暫緩的工作數。任何執行緒。
    int deferredCount() const;
    /// 改成 Normal，被暫緩的馬上繼續；已經結束的編號不做事。
    void promote(quint64 id);

signals:
    /// submit() 排入工作時、在 submit() 返回前於呼叫端（UI）執行緒發出，早於這個工作的
    /// progress 與 finished。name 是 submit 的名稱（給使用者看的中文，主視窗狀態列會顯示）。
    /// 所有工作都可以 cancel(id)，所以沒有「可不可以取消」的參數。
    void submitted(quint64 id, const QString& name);
    void progress(quint64 id, double fraction);
    /// error 只在 Failed 時有內容（例外訊息，給日誌）。
    void finished(quint64 id, const QString& name, auralis::JobRunner::Outcome outcome,
                  const QString& error);
    /// 工作被暫緩或繼續。停在檢查點的從工作執行緒發出、繼續的從 UI 執行緒發出，快速切換時
    /// 收到的順序可能相反，所以接收者用 isDeferred(id)、deferredCount() 讀現在的值。
    void deferredChanged(quint64 id, bool deferred);
    void deferredCountChanged(int count);

private:
    friend class JobContext;
    struct Impl;
    /// 在執行緒池的執行緒執行一個工作。
    void run(quint64 id);
    /// 這個工作現在要暫緩時標記起來並回傳 true。
    bool holdIfDeferring(quint64 id);
    /// 讓 select 選中、正被暫緩的工作繼續。select 在鎖裡呼叫，可以順便改工作的狀態。
    void resume(const std::function<bool(quint64, JobContext::State&)>& select);
    std::unique_ptr<Impl> m_impl;
};

} // namespace auralis
