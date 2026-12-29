#pragma once

// 假時鐘：QTimer 的時間由測試往前推，等 10 秒的行為不用真的等。
// QTimer 向所在執行緒的事件分派器登記，所以在一條自己的執行緒裡換成這個分派器；裡面建立的物件
// 用的都是真的程式。斷言留在測試的執行緒做：函式裡只記下結果。

#include <QAbstractEventDispatcher>
#include <QCoreApplication>
#include <QThread>
#include <QTimerEvent>

#include <chrono>
#include <functional>
#include <map>
#include <memory>

namespace auralis::test {

class FakeTimers final : public QAbstractEventDispatcher {
public:
    /// 時間往前 step，到期的計時器依時間先後觸發。
    void advance(std::chrono::milliseconds step) {
        const qint64 until = m_now + step.count();
        for (;;) {
            auto next = m_timers.end();
            for (auto it = m_timers.begin(); it != m_timers.end(); ++it) {
                if (it->second.due <= until &&
                    (next == m_timers.end() || it->second.due < next->second.due)) {
                    next = it;
                }
            }
            if (next == m_timers.end()) {
                break;
            }
            m_now = next->second.due;
            next->second.due += qMax<qint64>(1, next->second.interval);
            // 事件處理裡會移除或重新登記計時器，之後不再用 next
            const Timer timer = next->second;
            QTimerEvent event(next->first);
            QCoreApplication::sendEvent(timer.object, &event);
        }
        m_now = until;
    }

    bool processEvents(QEventLoop::ProcessEventsFlags) override { return false; }
    void registerSocketNotifier(QSocketNotifier*) override {}
    void unregisterSocketNotifier(QSocketNotifier*) override {}
    void registerTimer(int id, qint64 interval, Qt::TimerType type, QObject* object) override {
        m_timers[id] = {interval, m_now + interval, type, object};
    }
    bool unregisterTimer(int id) override { return m_timers.erase(id) > 0; }
    bool unregisterTimers(QObject* object) override {
        return std::erase_if(m_timers, [object](const auto& item) {
                   return item.second.object == object;
               }) > 0;
    }
    QList<TimerInfo> registeredTimers(QObject* object) const override {
        QList<TimerInfo> list;
        for (const auto& [id, timer] : m_timers) {
            if (timer.object == object) {
                list.append(TimerInfo(id, static_cast<int>(timer.interval), timer.type));
            }
        }
        return list;
    }
    int remainingTime(int id) override {
        const auto it = m_timers.find(id);
        return it == m_timers.end() ? -1 : static_cast<int>(it->second.due - m_now);
    }
    void wakeUp() override {}
    void interrupt() override {}

private:
    struct Timer {
        qint64 interval = 0;
        qint64 due = 0;
        Qt::TimerType type = Qt::CoarseTimer;
        QObject* object = nullptr;
    };
    std::map<int, Timer> m_timers;
    qint64 m_now = 0;
};

/// 在用假時鐘的執行緒裡跑 body，做完才返回。
inline void runWithFakeTimers(const std::function<void(FakeTimers&)>& body) {
    auto* timers = new FakeTimers; // 執行緒擁有它
    const std::unique_ptr<QThread> thread(QThread::create([&] { body(*timers); }));
    thread->setEventDispatcher(timers);
    thread->start();
    thread->wait();
}

} // namespace auralis::test
