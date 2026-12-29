#include "logging/log_writer.h"

#include <QDateTime>
#include <QThread>

#include <condition_variable>
#include <mutex>
#include <utility>

namespace auralis::core {

namespace {

thread_local bool t_onWriterThread = false;

const char* levelName(QtMsgType type) {
    switch (type) {
    case QtDebugMsg:
        return "DEBUG";
    case QtInfoMsg:
        return "INFO";
    case QtWarningMsg:
        return "WARN";
    case QtCriticalMsg:
        return "ERROR";
    case QtFatalMsg:
        return "FATAL";
    }
    return "?";
}

} // namespace

QByteArray formatLogLine(QtMsgType type, const char* category, const QString& message) {
    return QStringLiteral("%1 [%2] %3 %4: %5\n")
        .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
             QString::fromLatin1(levelName(type)),
             QString::number(reinterpret_cast<quintptr>(QThread::currentThreadId())),
             QString::fromLatin1(category ? category : "default"), message)
        .toUtf8();
}

struct LogWriter::State {
    std::mutex mutex;
    std::condition_variable work;    // 有東西要寫，或要停止
    std::condition_variable written; // 寫完一批，或執行緒結束
    QByteArray queue;
    qsizetype maxQueuedBytes = 0;
    qint64 queuedBytes = 0;  // 排入過的總量
    qint64 writtenBytes = 0; // 寫出去的總量
    int dropped = 0;
    bool stopping = false;
    bool abandoned = false;
    bool finished = false;
    LogSink sink; // 只有寫檔執行緒碰

    // 以下呼叫時要握著 mutex
    void append(const QByteArray& line) {
        queue += line;
        queuedBytes += line.size();
    }
    void appendDropNote() {
        if (dropped > 0) {
            append(formatLogLine(QtWarningMsg, "auralis.log",
                                 QStringLiteral("日誌來不及寫，略過 %1 行").arg(dropped)));
            dropped = 0;
        }
    }
};

LogWriter::LogWriter(LogSink sink, qsizetype maxQueuedBytes) : m_state(std::make_shared<State>()) {
    m_state->sink = std::move(sink);
    m_state->maxQueuedBytes = maxQueuedBytes;
}

LogWriter::~LogWriter() {
    if (m_thread.joinable()) {
        stop(std::chrono::seconds(10));
    }
}

void LogWriter::start() {
    m_thread = std::thread([state = m_state] { run(state); });
}

bool LogWriter::push(const QByteArray& line, bool important) {
    {
        const std::lock_guard lock(m_state->mutex);
        if (m_state->stopping) {
            return false;
        }
        if (!important && m_state->queue.size() + line.size() > m_state->maxQueuedBytes) {
            ++m_state->dropped;
            return true;
        }
        m_state->appendDropNote(); // 寫在略過的位置
        m_state->append(line);
    }
    m_state->work.notify_one();
    return true;
}

bool LogWriter::waitWritten(std::chrono::milliseconds limit) {
    std::unique_lock lock(m_state->mutex);
    const qint64 target = m_state->queuedBytes;
    return m_state->written.wait_for(lock, limit, [&] { return m_state->writtenBytes >= target; });
}

bool LogWriter::stop(std::chrono::milliseconds limit) {
    bool finished = false;
    {
        std::unique_lock lock(m_state->mutex);
        m_state->stopping = true;
        m_state->work.notify_one();
        finished = m_state->written.wait_for(lock, limit, [&] { return m_state->finished; });
        m_state->abandoned = !finished;
    }
    if (finished) {
        m_thread.join();
    } else {
        m_thread.detach();
    }
    return finished;
}

bool LogWriter::onWriterThread() {
    return t_onWriterThread;
}

void LogWriter::run(const std::shared_ptr<State>& state) {
    t_onWriterThread = true;
    std::unique_lock lock(state->mutex);
    while (!state->abandoned) {
        state->work.wait(lock, [&] { return !state->queue.isEmpty() || state->stopping; });
        state->appendDropNote();
        if (state->queue.isEmpty()) {
            break; // 停止，而且都寫完了
        }
        const QByteArray batch = std::exchange(state->queue, QByteArray());
        const qint64 target = state->queuedBytes;
        lock.unlock(); // 寫檔時不能擋住排入的執行緒
        state->sink(batch);
        lock.lock();
        state->writtenBytes = target;
        state->written.notify_all();
    }
    lock.unlock();
    state->sink = nullptr; // 關檔也可能慢，算在停止的時限裡
    lock.lock();
    state->finished = true;
    state->written.notify_all();
}

} // namespace auralis::core
