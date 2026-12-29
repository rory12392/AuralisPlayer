#pragma once

#include <auralis/playback_service.h>

#include <QObject>
#include <QTimer>

#include <chrono>

namespace auralis::core {

/// 把播放狀態換成一個「正在播放」的布林值：進入 Playing 立刻變 true；離開 Playing 後過了
/// releaseDelay 才變 false，期間又開始播放就不變。換首、跳轉、重開裝置時狀態一直是 Playing，
/// 不受影響。執行緒：UI 執行緒。playback 要活得比這個物件久。
class PlaybackActivity final : public QObject {
    Q_OBJECT

public:
    PlaybackActivity(PlaybackService& playback, std::chrono::milliseconds releaseDelay,
                     QObject* parent = nullptr);

    bool active() const { return m_active; }

signals:
    void activeChanged(bool active);

private:
    void onStateChanged(PlaybackService::State state);
    void setActive(bool active);

    QTimer m_release;
    bool m_active = false;
};

} // namespace auralis::core
