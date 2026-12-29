#include "frame_probe.h"

#include <QQuickWindow>

#include <mutex>
#include <utility>

namespace auralis::app {

/// UI 執行緒與繪圖執行緒共用；連線的 lambda 各拿一份 shared_ptr，拆掉探針時正在跑的那一次仍然有效。
struct FrameProbe::State {
    QElapsedTimer clock;
    /// 只在 UI 執行緒用。
    std::vector<std::function<bool()>> conditions;

    std::mutex mutex;
    // ---- 以下由 mutex 保護 ----
    bool recording = false;
    qint64 lastSwapNs = -1;
    std::vector<qint64> intervals;
    /// 條件已成立、已同步進場景、已換出去的個數（只會依序增加）。
    std::size_t met = 0;
    std::size_t synced = 0;
    std::vector<qint64> swappedNs;

    void check() {
        std::size_t next = 0;
        {
            const std::lock_guard lock(mutex);
            next = met;
        }
        while (next < conditions.size() && conditions[next]()) {
            ++next;
        }
        const std::lock_guard lock(mutex);
        met = next;
    }

    void swapped() {
        const qint64 now = clock.nsecsElapsed();
        const std::lock_guard lock(mutex);
        if (recording) {
            if (lastSwapNs >= 0) {
                intervals.push_back(now - lastSwapNs);
            }
            lastSwapNs = now;
        }
        while (swappedNs.size() < synced) {
            swappedNs.push_back(now);
        }
    }
};

FrameProbe::FrameProbe(QQuickWindow* window) : m_state(std::make_shared<State>()) {
    m_state->clock.start();
    // afterAnimating 在 UI 執行緒、同步之前；同步與換幀的訊號在繪圖執行緒發，要直接連線
    m_connections.push_back(QObject::connect(
        window, &QQuickWindow::afterAnimating, window, [state = m_state] { state->check(); },
        Qt::DirectConnection));
    m_connections.push_back(QObject::connect(
        window, &QQuickWindow::beforeSynchronizing, window,
        [state = m_state] {
            const std::lock_guard lock(state->mutex);
            state->synced = state->met;
        },
        Qt::DirectConnection));
    m_connections.push_back(QObject::connect(
        window, &QQuickWindow::frameSwapped, window, [state = m_state] { state->swapped(); },
        Qt::DirectConnection));
}

FrameProbe::~FrameProbe() {
    for (const auto& connection : m_connections) {
        QObject::disconnect(connection);
    }
}

qint64 FrameProbe::nowNs() const {
    return m_state->clock.nsecsElapsed();
}

void FrameProbe::startRecording() {
    const std::lock_guard lock(m_state->mutex);
    m_state->intervals.clear();
    m_state->intervals.reserve(4096);
    m_state->lastSwapNs = -1;
    m_state->recording = true;
}

std::vector<qint64> FrameProbe::stopRecording() {
    const std::lock_guard lock(m_state->mutex);
    m_state->recording = false;
    return std::exchange(m_state->intervals, {});
}

void FrameProbe::watch(std::vector<std::function<bool()>> conditions) {
    m_state->conditions = std::move(conditions);
    const std::lock_guard lock(m_state->mutex);
    m_state->met = 0;
    m_state->synced = 0;
    m_state->swappedNs.clear();
}

bool FrameProbe::reached() const {
    const std::lock_guard lock(m_state->mutex);
    return m_state->swappedNs.size() == m_state->conditions.size();
}

std::vector<qint64> FrameProbe::reachedNs() const {
    const std::lock_guard lock(m_state->mutex);
    std::vector<qint64> times = m_state->swappedNs;
    times.resize(m_state->conditions.size(), -1);
    return times;
}

} // namespace auralis::app
