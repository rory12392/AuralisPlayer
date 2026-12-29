#pragma once

#include <QByteArray>
#include <QString>
#include <QtLogging>

#include <chrono>
#include <functional>
#include <memory>
#include <thread>

namespace auralis::core {

/// 寫出一批組好的日誌（一行或多行，UTF-8，每行以 \n 結尾）。只在寫檔執行緒呼叫，可以慢、可以停住。
using LogSink = std::function<void(const QByteArray& lines)>;

/// 組好日誌的一行，時間是呼叫的當下，執行緒是呼叫的執行緒。
QByteArray formatLogLine(QtMsgType type, const char* category, const QString& message);

/// 日誌的寫檔執行緒：呼叫端只把組好的行排進佇列，由一條執行緒照排入的順序寫出，
/// 所以硬碟忙的時候記日誌的執行緒不會停住。每個方法都可以在任何執行緒呼叫，即時音訊路徑除外。
class LogWriter {
public:
    /// 排隊的位元組上限（一般訊息）。
    static constexpr qsizetype kMaxQueuedBytes = 4 * 1024 * 1024;

    explicit LogWriter(LogSink sink, qsizetype maxQueuedBytes = kMaxQueuedBytes);
    /// 沒有停止過時先 stop()。
    ~LogWriter();
    LogWriter(const LogWriter&) = delete;
    LogWriter& operator=(const LogWriter&) = delete;

    /// 啟動寫檔執行緒；之前排入的留在佇列裡等。只呼叫一次。
    void start();

    /// 排進佇列就返回。佇列滿時丟掉這一行，之後補一行寫略過幾行；important（警告以上）不丟。
    /// 已經停止時回傳 false，沒有收下。
    bool push(const QByteArray& line, bool important);

    /// 等到呼叫時已經排入的都寫出去；時限內沒寫完回傳 false。
    bool waitWritten(std::chrono::milliseconds limit);

    /// 不再收新的行，寫完佇列、釋放 sink、結束執行緒。時限到了就放棄並回傳 false：
    /// 還沒寫的丟掉，停在 sink 裡的執行緒留著，等 sink 返回後自己結束。start() 之後呼叫一次。
    bool stop(std::chrono::milliseconds limit);

    /// 目前是不是在寫檔執行緒（sink 裡面）。
    static bool onWriterThread();

private:
    struct State;
    static void run(const std::shared_ptr<State>& state);

    // 執行緒也握著一份：放棄等待之後，它醒來時狀態還在
    std::shared_ptr<State> m_state;
    std::thread m_thread;
};

} // namespace auralis::core
