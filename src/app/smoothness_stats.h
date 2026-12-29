#pragma once

#include <QJsonObject>
#include <QStringList>
#include <QtTypes>

#include <vector>

namespace auralis::app {

/// 介面流暢度的目標（AC-37-8）。
constexpr double kMaxDroppedPercent = 1.0;
constexpr double kMaxResponseMs = 100.0;

/// 一次連續捲動的幀間隔統計。
struct FrameStats {
    int frames = 0;
    /// 漏掉的格數：間隔超過螢幕更新週期 1.5 倍算掉幀，漏幾格算幾格（四捨五入到整格）。
    int missed = 0;
    /// 漏掉的格數 ÷ 應該畫的格數（畫出來的＋漏掉的）。
    double droppedPercent = 0;
    double seconds = 0;
    double meanMs = 0;
    double p99Ms = 0;
    double maxMs = 0;
};

/// intervalsNs 是相鄰兩次換幀的間隔（奈秒）；refreshHz 是螢幕更新率。
/// 沒有資料或更新率不對時全部是 0。
FrameStats frameStats(const std::vector<qint64>& intervalsNs, double refreshHz);

/// 第 percent 百分位（最近排名法：由小到大第 ⌈percent% × n⌉ 個）；沒有資料時是 0。
double percentile(std::vector<double> values, double percent);

/// 中位數（偶數個時取中間兩個的平均）；沒有資料時是 0。
double median(std::vector<double> values);

QJsonObject toJson(const FrameStats& stats);

/// 一項回應時間：暖機那次（warmupMs）另外記，中位數與最大值只算正式的。
/// limitMs 大於 0 時加上 passed（中位數不超過 limitMs）。
QJsonObject responseJson(double warmupMs, const std::vector<double>& samplesMs, double limitMs);

/// 一種畫面的捲動：第一次是暖機、不算；掉幀比例取各次的中位數與最大值，中位數低於 1% 才算通過。
QJsonObject scrollJson(const std::vector<FrameStats>& runs);

/// 整份量測結果裡沒達標、量不到與播放欠載的說明（放進自我檢查的 errors）；都沒有時是空的。
QStringList smoothnessErrors(const QJsonObject& result);

} // namespace auralis::app
