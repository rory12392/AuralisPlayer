#include "playback/playback_activity.h"

namespace auralis::core {

PlaybackActivity::PlaybackActivity(PlaybackService& playback,
                                   std::chrono::milliseconds releaseDelay, QObject* parent)
    : QObject(parent), m_active(playback.state() == PlaybackService::State::Playing) {
    m_release.setSingleShot(true);
    m_release.setInterval(releaseDelay);
    connect(&m_release, &QTimer::timeout, this, [this] { setActive(false); });
    connect(&playback, &PlaybackService::stateChanged, this, &PlaybackActivity::onStateChanged);
}

void PlaybackActivity::onStateChanged(PlaybackService::State state) {
    if (state == PlaybackService::State::Playing) {
        m_release.stop();
        setActive(true);
    } else if (m_active && !m_release.isActive()) {
        // 從離開播放起算：暫停之後再按停止不重新計時
        m_release.start();
    }
}

void PlaybackActivity::setActive(bool active) {
    if (m_active == active) {
        return;
    }
    m_active = active;
    emit activeChanged(active);
}

} // namespace auralis::core
