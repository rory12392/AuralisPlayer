#include <auralis/job_runner.h>

#include <QList>
#include <QLoggingCategory>
#include <QMap>
#include <QMetaObject>
#include <QMutex>
#include <QThreadPool>
#include <QWaitCondition>

#include <exception>

Q_LOGGING_CATEGORY(lcJobs, "auralis.jobs")

namespace auralis {

struct JobContext::State {
    QString name;
    std::atomic<bool> cancelled{false};
    // 以下由 Impl::mutex 保護
    JobRunner::Function function; ///< 開始執行時搬走
    JobRunner::JobClass jobClass = JobRunner::JobClass::Normal;
    bool started = false;
    /// 被暫緩：started 為 false 時不在執行緒池裡，恢復的一方負責交出去；true 時停在檢查點。
    bool deferred = false;
};

JobContext::JobContext(std::shared_ptr<State> state, quint64 id, JobRunner* runner)
    : m_state(std::move(state)), m_id(id), m_runner(runner) {}

bool JobContext::isCancelled() const noexcept {
    return m_state->cancelled.load(std::memory_order_relaxed);
}

void JobContext::reportProgress(double fraction) {
    // 從工作執行緒發出；接收者在別的執行緒時 Qt 自動改成 queued connection
    emit m_runner->progress(m_id, fraction);
}

struct JobRunner::Impl {
    QThreadPool pool;
    QMutex mutex;
    QWaitCondition resumed;
    /// 還沒結束的工作（含被暫緩的）；依編號排序，恢復時照排入順序交給執行緒池
    QMap<quint64, std::shared_ptr<JobContext::State>> running;
    quint64 nextId = 1;
    bool deferring = false;

    /// 呼叫前要握著 mutex。
    bool shouldDefer(const JobContext::State& state) const {
        return deferring && state.jobClass == JobClass::DeferWhilePlaying &&
               !state.cancelled.load(std::memory_order_relaxed);
    }
};

JobRunner::JobRunner(int maxThreads, QObject* parent)
    : QObject(parent), m_impl(std::make_unique<Impl>()) {
    if (maxThreads > 0) {
        m_impl->pool.setMaxThreadCount(maxThreads);
    }
}

JobRunner::~JobRunner() {
    setDeferring(false);
    cancelAll();
    m_impl->pool.waitForDone();
}

quint64 JobRunner::submit(const QString& name, Function function, JobClass jobClass) {
    auto state = std::make_shared<JobContext::State>();
    state->name = name;
    state->function = std::move(function);
    state->jobClass = jobClass;
    quint64 id = 0;
    {
        QMutexLocker lock(&m_impl->mutex);
        id = m_impl->nextId++;
        m_impl->running.insert(id, state);
    }
    // 在排入執行緒池之前發出：工作再快結束，接收者也先收到 submitted 才收到 finished
    emit submitted(id, name);

    if (!holdIfDeferring(id)) {
        m_impl->pool.start([this, id] { run(id); });
    }
    return id;
}

void JobRunner::run(quint64 id) {
    // 排隊期間開始暫緩的，輪到時放回去等恢復
    if (holdIfDeferring(id)) {
        return;
    }
    std::shared_ptr<JobContext::State> state;
    Function function;
    {
        QMutexLocker lock(&m_impl->mutex);
        state = m_impl->running.value(id);
        state->started = true;
        function = std::move(state->function);
    }
    JobContext context(state, id, this);
    Outcome outcome = Outcome::Succeeded;
    QString error;
    // 錯誤邊界：工作的例外不往外傳，只標記這個工作失敗
    try {
        function(context);
        if (context.isCancelled()) {
            outcome = Outcome::Cancelled;
        }
    } catch (const std::exception& e) {
        outcome = Outcome::Failed;
        error = QString::fromUtf8(e.what());
    } catch (...) {
        outcome = Outcome::Failed;
        error = QStringLiteral("未知的例外");
    }
    if (outcome == Outcome::Failed) {
        qCWarning(lcJobs).noquote() << "背景工作失敗：" << state->name << error;
    }
    {
        QMutexLocker lock(&m_impl->mutex);
        m_impl->running.remove(id);
    }
    emit finished(id, state->name, outcome, error);
}

bool JobRunner::holdIfDeferring(quint64 id) {
    {
        QMutexLocker lock(&m_impl->mutex);
        const auto state = m_impl->running.value(id);
        if (!m_impl->shouldDefer(*state)) {
            return false;
        }
        state->deferred = true;
    }
    emit deferredChanged(id, true);
    emit deferredCountChanged(deferredCount());
    return true;
}

void JobContext::waitWhileDeferred() {
    auto& impl = *m_runner->m_impl;
    // 醒來後又開始暫緩（快速來回切換）時再停一次，所以是迴圈
    while (m_runner->holdIfDeferring(m_id)) {
        // 停住期間把名額讓給別的工作
        impl.pool.releaseThread();
        {
            QMutexLocker lock(&impl.mutex);
            while (m_state->deferred) {
                impl.resumed.wait(&impl.mutex);
            }
        }
        impl.pool.reserveThread();
    }
}

bool JobContext::shouldDefer() const {
    auto& impl = *m_runner->m_impl;
    const QMutexLocker lock(&impl.mutex);
    return impl.shouldDefer(*m_state);
}

void JobRunner::resume(const std::function<bool(quint64, JobContext::State&)>& select) {
    QList<quint64> released;
    QList<quint64> notStarted;
    {
        QMutexLocker lock(&m_impl->mutex);
        for (auto it = m_impl->running.cbegin(); it != m_impl->running.cend(); ++it) {
            JobContext::State& state = *it.value();
            if (!select(it.key(), state) || !state.deferred) {
                continue;
            }
            // 在鎖裡清掉標記：同一個工作只會有一方把它交給執行緒池
            state.deferred = false;
            released.append(it.key());
            if (!state.started) {
                notStarted.append(it.key());
            }
        }
        m_impl->resumed.wakeAll();
    }
    if (released.isEmpty()) {
        return;
    }
    // 先交出去再發訊號：接收者做什麼都不會讓工作漏掉
    for (const quint64 id : std::as_const(notStarted)) {
        m_impl->pool.start([this, id] { run(id); });
    }
    for (const quint64 id : std::as_const(released)) {
        emit deferredChanged(id, false);
    }
    emit deferredCountChanged(deferredCount());
}

void JobRunner::setDeferring(bool on) {
    {
        QMutexLocker lock(&m_impl->mutex);
        m_impl->deferring = on;
    }
    if (!on) {
        resume([](quint64, JobContext::State&) { return true; });
    }
}

bool JobRunner::isDeferred(quint64 id) const {
    QMutexLocker lock(&m_impl->mutex);
    const auto state = m_impl->running.value(id);
    return state && state->deferred;
}

int JobRunner::deferredCount() const {
    QMutexLocker lock(&m_impl->mutex);
    int count = 0;
    for (const auto& state : std::as_const(m_impl->running)) {
        count += state->deferred ? 1 : 0;
    }
    return count;
}

void JobRunner::promote(quint64 id) {
    resume([id](quint64 other, JobContext::State& state) {
        if (other != id) {
            return false;
        }
        state.jobClass = JobClass::Normal;
        return true;
    });
}

void JobRunner::cancel(quint64 id) {
    // 被暫緩的也放行：函式要跑到一次（開頭看到取消就返回），交出工作的一方可能在等它
    resume([id](quint64 other, JobContext::State& state) {
        if (other != id) {
            return false;
        }
        state.cancelled.store(true, std::memory_order_relaxed);
        return true;
    });
}

void JobRunner::cancelAll() {
    resume([](quint64, JobContext::State& state) {
        state.cancelled.store(true, std::memory_order_relaxed);
        return true;
    });
}

bool JobRunner::waitForDone(int msecs) {
    return m_impl->pool.waitForDone(msecs) && deferredCount() == 0;
}

} // namespace auralis
