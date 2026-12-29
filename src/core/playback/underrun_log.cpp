#include "playback/underrun_log.h"

#include <cmath>
#include <utility>

namespace auralis::core {

namespace {

const QString kUnknown = QStringLiteral("—");

/// 1:23；一小時以上 1:02:03。
QString positionText(qint64 ms) {
    if (ms < 0) {
        return kUnknown;
    }
    const qint64 seconds = ms / 1000;
    const auto twoDigits = [](qint64 value) {
        return QStringLiteral("%1").arg(value, 2, 10, QLatin1Char('0'));
    };
    const QString tail = twoDigits(seconds % 60);
    return seconds < 3600 ? QStringLiteral("%1:%2").arg(seconds / 60).arg(tail)
                          : QStringLiteral("%1:%2:%3")
                                .arg(seconds / 3600)
                                .arg(twoDigits(seconds / 60 % 60), tail);
}

/// 四捨五入到毫秒，不到 10 毫秒的寫一位小數（裝置緩衝可能只有 2.7 毫秒）。
QString msText(double ms) {
    if (ms < 0) {
        return kUnknown;
    }
    return ms < 9.95 ? QStringLiteral("%1 ms").arg(ms, 0, 'f', 1)
                     : QStringLiteral("%1 ms").arg(std::lround(ms));
}

} // namespace

void UnderrunLog::add(qint64 total, Context context) {
    m_seen = total;
    m_context = std::move(context);
}

std::optional<QString> UnderrunLog::take(Clock::time_point now) {
    if (m_lastWrite && now - *m_lastWrite < kMergeWindow) {
        return std::nullopt;
    }
    return flush(now);
}

std::optional<QString> UnderrunLog::flush(Clock::time_point now) {
    if (m_seen == m_written) {
        return std::nullopt;
    }
    // 路徑可能含有「%1」這種字，所以一次代入（多參數的 arg 不會再代換代進去的內容）
    const QString line =
        QStringLiteral("欠載：+%1（這次播放共 %2 次）　曲目：%3#%4　位置：%5　輸出：%6　"
                       "緩衝：%7／裝置 %8")
            .arg(QString::number(m_seen - m_written), QString::number(m_seen), m_context.track.path,
                 QString::number(m_context.track.subsong), positionText(m_context.positionMs),
                 m_context.output.isEmpty() ? kUnknown : m_context.output,
                 msText(m_context.bufferMs), msText(m_context.deviceBufferMs));
    m_written = m_seen;
    m_lastWrite = now;
    return line;
}

} // namespace auralis::core
