#pragma once

#include <QByteArray>
#include <QColor>
#include <QList>
#include <QQuickPaintedItem>
#include <QtQml/qqmlregistration.h>

#include <atomic>

namespace auralis::ui {

/// 波形輪廓的長條（WaveformSeek 的底圖，US-37 AC-37-5）：把 peaks 合併成放得下的整數像素長條，
/// 上下對稱、單一顏色。只有大小、輪廓、顏色改變時才重畫；播放位置由 WaveformSeek 移動遮罩，
/// 不必重畫。
class WaveformBars : public QQuickPaintedItem {
    Q_OBJECT
    QML_ELEMENT
    /// 每點一個位元組，0–255；空的時候什麼都不畫。
    Q_PROPERTY(QByteArray peaks READ peaks WRITE setPeaks NOTIFY peaksChanged)
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY colorChanged)

public:
    /// 一條長條與間隔各幾個像素（縮放 100% 時；其他縮放比例取最接近的整數裝置像素）。
    static constexpr int kBarWidth = 2;
    static constexpr int kBarGap = 1;

    explicit WaveformBars(QQuickItem* parent = nullptr);

    QByteArray peaks() const { return m_peaks; }
    void setPeaks(const QByteArray& peaks);
    QColor color() const { return m_color; }
    void setColor(const QColor& color);

    void paint(QPainter* painter) override;

    /// 畫過幾次（測試確認位置更新不重畫用）。
    Q_INVOKABLE int paintCount() const { return m_paintCount; }

    /// 把 peaks 分成 bars 條、最高 height 像素的長條高度：每條取涵蓋的點的最大值，靜音也留 1 像素。
    /// 點比長條少時同一點用在好幾條。
    static QList<int> barHeights(const QByteArray& peaks, int bars, int height);

signals:
    void peaksChanged();
    void colorChanged();

private:
    QByteArray m_peaks;
    QColor m_color;
    std::atomic<int> m_paintCount = 0;
};

} // namespace auralis::ui
