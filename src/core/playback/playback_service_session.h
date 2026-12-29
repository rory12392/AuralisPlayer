#pragma once

#include <QList>

namespace auralis::core {

/// 「這次播放」的累計（PlaybackSnapshot 用）：從停止開始播起，到停止為止。暫停、換首、跳轉、
/// 重開裝置都在同一次裡，所以由 PlaybackServiceImpl 持有，不跟著引擎的 play() 歸零。
/// 純計算，不碰引擎與時鐘。執行緒：只在 UI 執行緒。
class PlaybackSession {
public:
    /// 一格的播放時間（毫秒）與最多幾格（30 分鐘）。
    static constexpr qint64 kSlotMs = 30000;
    static constexpr qsizetype kMaxSlots = 60;

    /// 開始新的一次；underrunsBefore 是引擎在這之前累計的欠載次數。
    void begin(qint64 underrunsBefore);
    void end() { *this = {}; }
    bool isActive() const { return m_active; }

    /// 又播了 elapsedMs：lowestMs 是這段時間的最低水位（沒有量到時 -1），
    /// underrunsTotal 是引擎累計到現在的欠載次數（和 begin() 的基準同一個來源）。
    void advance(qint64 elapsedMs, double lowestMs, qint64 underrunsTotal);

    qint64 playedMs() const { return m_playedMs; }
    qint64 underruns() const { return m_underruns; }
    /// 整次的最低水位；有欠載時 0，還沒量到時 -1。
    double lowestMs() const { return m_lowestMs; }
    /// 每 kSlotMs 播放時間一格的最低水位，最後一格是目前這格；沒量到的格是 -1。
    const QList<double>& history() const { return m_history; }

private:
    bool m_active = false;
    qint64 m_underrunsBefore = 0;
    qint64 m_playedMs = 0;
    qint64 m_underruns = 0;
    double m_lowestMs = -1;
    QList<double> m_history;
};

} // namespace auralis::core
