#pragma once

#include <auralis/track_ref.h>

#include <QString>

#include <chrono>
#include <optional>

namespace auralis::core {

/// 欠載日誌的一行與節流（AC-32-6）：第一次立刻寫，寫過之後 5 秒內的合併成一筆，5 秒到了或引擎
/// 停下時寫出。時間由呼叫端給，不讀時鐘、不碰引擎，也不自己寫日誌。執行緒：只在 UI 執行緒。
class UnderrunLog {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::seconds kMergeWindow{5};

    /// 欠載當時的狀況；合併成一筆時寫最近一次的。沒有值的數字是 -1（寫成「—」）。
    struct Context {
        TrackRef track;
        qint64 positionMs = -1;
        /// 輸出路徑的名稱（例：WASAPI 獨占）。
        QString output;
        double bufferMs = -1;
        double deviceBufferMs = -1;
    };

    /// 比上次多了欠載：total 是這次播放累計的次數。沒有變多時不用呼叫 add()。
    bool isNew(qint64 total) const { return total > m_seen; }
    void add(qint64 total, Context context);

    /// 該寫的一行；還在合併或沒有要寫的時候是空的。每次輪詢呼叫。
    std::optional<QString> take(Clock::time_point now);
    /// 引擎要停下來了：還沒寫的現在就要寫。
    std::optional<QString> flush(Clock::time_point now);

private:
    qint64 m_seen = 0;
    qint64 m_written = 0;
    std::optional<Clock::time_point> m_lastWrite;
    Context m_context;
};

} // namespace auralis::core
