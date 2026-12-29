#include "shell/waveform_bars.h"

#include <QPainter>
#include <QQuickWindow>

#include <algorithm>
#include <cmath>

namespace auralis::ui {

WaveformBars::WaveformBars(QQuickItem* parent) : QQuickPaintedItem(parent) {}

void WaveformBars::setPeaks(const QByteArray& peaks) {
    if (m_peaks == peaks) {
        return;
    }
    m_peaks = peaks;
    emit peaksChanged();
    update();
}

void WaveformBars::setColor(const QColor& color) {
    if (m_color == color) {
        return;
    }
    m_color = color;
    emit colorChanged();
    update();
}

QList<int> WaveformBars::barHeights(const QByteArray& peaks, int bars, int height) {
    QList<int> heights;
    if (peaks.isEmpty() || bars <= 0 || height <= 0) {
        return heights;
    }
    heights.reserve(bars);
    const qsizetype points = peaks.size();
    for (int bar = 0; bar < bars; ++bar) {
        const qsizetype begin = points * bar / bars;
        const qsizetype end = std::max(begin + 1, points * (bar + 1) / bars);
        int peak = 0;
        for (qsizetype i = begin; i < end; ++i) {
            peak = std::max(peak, static_cast<int>(static_cast<unsigned char>(peaks[i])));
        }
        heights.append(std::max(1, (peak * height + 127) / 255));
    }
    return heights;
}

void WaveformBars::paint(QPainter* painter) {
    ++m_paintCount;
    const qreal scale = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    const auto devicePixels = [scale](int pixels) {
        return std::max(1, static_cast<int>(std::lround(pixels * scale)));
    };
    const int barWidth = devicePixels(kBarWidth);
    const int step = barWidth + devicePixels(kBarGap);
    const int columns = static_cast<int>(std::floor(width() * scale));
    const int rows = static_cast<int>(std::floor(height() * scale));
    // 最後一條後面不需要間隔
    const QList<int> heights = barHeights(m_peaks, (columns + step - barWidth) / step, rows);
    for (qsizetype i = 0; i < heights.size(); ++i) {
        const int top = (rows - heights[i]) / 2;
        painter->fillRect(QRectF(static_cast<qreal>(i * step) / scale, top / scale,
                                 barWidth / scale, heights[i] / scale),
                          m_color);
    }
}

} // namespace auralis::ui
