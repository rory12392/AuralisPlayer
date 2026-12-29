#include "smoothness_stats.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace auralis::app {

namespace {

/// 間隔超過更新週期的這個倍數才算掉幀；以內的是排程的抖動。
constexpr double kDroppedPeriods = 1.5;

/// JSON 只留小數兩位。
double rounded(double value) {
    return std::round(value * 100.0) / 100.0;
}

} // namespace

FrameStats frameStats(const std::vector<qint64>& intervalsNs, double refreshHz) {
    FrameStats stats;
    if (intervalsNs.empty() || refreshHz <= 0) {
        return stats;
    }
    const double periodMs = 1000.0 / refreshHz;
    std::vector<double> intervals;
    double total = 0;
    for (const qint64 ns : intervalsNs) {
        const double ms = static_cast<double>(ns) / 1e6;
        intervals.push_back(ms);
        total += ms;
        if (ms > periodMs * kDroppedPeriods) {
            // 剛過 1.5 倍時四捨五入是 2 格，至少漏 1 格
            stats.missed += std::max(1, static_cast<int>(std::lround(ms / periodMs)) - 1);
        }
    }
    stats.frames = static_cast<int>(intervals.size());
    stats.droppedPercent = 100.0 * stats.missed / (stats.frames + stats.missed);
    stats.seconds = total / 1000.0;
    stats.meanMs = total / stats.frames;
    stats.p99Ms = percentile(intervals, 99);
    stats.maxMs = percentile(intervals, 100);
    return stats;
}

double percentile(std::vector<double> values, double percent) {
    if (values.empty()) {
        return 0;
    }
    std::sort(values.begin(), values.end());
    const double rank = std::ceil(percent / 100.0 * static_cast<double>(values.size()));
    return values[static_cast<std::size_t>(std::max(rank, 1.0)) - 1];
}

double median(std::vector<double> values) {
    if (values.empty()) {
        return 0;
    }
    std::sort(values.begin(), values.end());
    const std::size_t middle = values.size() / 2;
    return values.size() % 2 == 1 ? values[middle] : (values[middle - 1] + values[middle]) / 2;
}

QJsonObject toJson(const FrameStats& stats) {
    return {{QStringLiteral("frames"), stats.frames},
            {QStringLiteral("missed"), stats.missed},
            {QStringLiteral("droppedPercent"), rounded(stats.droppedPercent)},
            {QStringLiteral("seconds"), rounded(stats.seconds)},
            {QStringLiteral("meanMs"), rounded(stats.meanMs)},
            {QStringLiteral("p99Ms"), rounded(stats.p99Ms)},
            {QStringLiteral("maxMs"), rounded(stats.maxMs)}};
}

QJsonObject responseJson(double warmupMs, const std::vector<double>& samplesMs, double limitMs) {
    QJsonArray samples;
    for (const double ms : samplesMs) {
        samples.append(rounded(ms));
    }
    QJsonObject json{{QStringLiteral("warmupMs"), rounded(warmupMs)},
                     {QStringLiteral("medianMs"), rounded(median(samplesMs))},
                     {QStringLiteral("maxMs"), rounded(percentile(samplesMs, 100))},
                     {QStringLiteral("samplesMs"), samples}};
    if (limitMs > 0) {
        json.insert(QStringLiteral("passed"), !samplesMs.empty() && median(samplesMs) <= limitMs);
    }
    return json;
}

QJsonObject scrollJson(const std::vector<FrameStats>& runs) {
    QJsonArray counted;
    std::vector<double> dropped;
    for (std::size_t i = 1; i < runs.size(); ++i) {
        counted.append(toJson(runs[i]));
        dropped.push_back(runs[i].droppedPercent);
    }
    return {{QStringLiteral("warmup"), runs.empty() ? QJsonObject() : toJson(runs.front())},
            {QStringLiteral("runs"), counted},
            {QStringLiteral("medianDroppedPercent"), rounded(median(dropped))},
            {QStringLiteral("maxDroppedPercent"), rounded(percentile(dropped, 100))},
            {QStringLiteral("passed"), !dropped.empty() && median(dropped) < kMaxDroppedPercent}};
}

QStringList smoothnessErrors(const QJsonObject& result) {
    const QString prefix =
        QStringLiteral("流暢度量測（%1）").arg(result.value(QStringLiteral("part")).toString());
    QStringList errors;
    if (result.contains(QStringLiteral("error"))) {
        errors << prefix + QStringLiteral("量不到：") +
                      result.value(QStringLiteral("error")).toString();
    }
    for (const auto& value : result.value(QStringLiteral("items")).toArray()) {
        const QJsonObject item = value.toObject();
        const QString name = prefix + item.value(QStringLiteral("name")).toString();
        if (item.contains(QStringLiteral("error"))) {
            errors << name + QStringLiteral("：") + item.value(QStringLiteral("error")).toString();
        }
        if (item.value(QStringLiteral("passed")).toBool(true)) {
            continue;
        }
        if (item.contains(QStringLiteral("medianMs"))) {
            errors << QStringLiteral("%1：中位數 %2 ms，超過 %3 ms")
                          .arg(name)
                          .arg(item.value(QStringLiteral("medianMs")).toDouble(), 0, 'f', 1)
                          .arg(kMaxResponseMs);
        } else {
            errors << QStringLiteral("%1：掉幀 %2%，沒有低於 %3%")
                          .arg(name)
                          .arg(item.value(QStringLiteral("medianDroppedPercent")).toDouble(), 0,
                               'f', 2)
                          .arg(kMaxDroppedPercent);
        }
    }
    const int underruns = result.value(QStringLiteral("playback"))
                              .toObject()
                              .value(QStringLiteral("underruns"))
                              .toInt();
    if (underruns > 0) {
        errors << prefix + QStringLiteral("播放欠載 %1 次").arg(underruns);
    }
    return errors;
}

} // namespace auralis::app
