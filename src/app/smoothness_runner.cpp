#include "smoothness_runner.h"

#include "audio/capture_backend.h"
#include "modules/core_services.h"
#include "self_check.h"
#include "smoothness_stats.h"

#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QKeyEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTimer>

#include <cmath>
#include <utility>

QT_BEGIN_NAMESPACE
// QtGui 匯出給測試用的按鍵入口（QTest::keyClick 用的那一個）：和系統送來的按鍵走同一條路，
// 快捷鍵、焦點都算數。主程式不連結 QtTest，所以自己宣告。
Q_GUI_EXPORT void qt_handleKeyEvent(QWindow* window, QEvent::Type type, int key,
                                    Qt::KeyboardModifiers modifiers, const QString& text,
                                    bool autoRepeat, ushort count);
QT_END_NAMESPACE

namespace auralis::app {

namespace {

constexpr int kStableMs = 1500;
constexpr int kReadyTimeoutMs = 60000;
constexpr int kResponseTimeoutMs = 10000;
constexpr int kActivateTimeoutMs = 5000;
/// 兩次按鍵之間讓畫面靜下來。
constexpr int kIdleMs = 250;
/// 視窗會蓋住桌面，不要開太久。
constexpr int kMaxOpenMs = 110000;

} // namespace

QJsonObject ResponseSeries::json(double limitMs) const {
    const std::vector<double> samples(ms.begin() + (ms.empty() ? 0 : 1), ms.end());
    QJsonObject item = responseJson(ms.empty() ? 0 : ms.front(), samples, limitMs);
    item.insert(QStringLiteral("name"), name);
    QJsonArray handler;
    for (std::size_t i = 1; i < handlerMs.size(); ++i) {
        handler.append(std::round(handlerMs[i] * 100) / 100);
    }
    item.insert(QStringLiteral("handlerMs"), handler);
    if (timeouts > 0) {
        item.insert(QStringLiteral("error"), QStringLiteral("%1 次等不到畫面回應").arg(timeouts));
    }
    return item;
}

SmoothnessRunner::SmoothnessRunner(QQuickWindow* window, core::CoreServices& services)
    : m_window(window), m_services(services), m_probe(window) {
    QObject::connect(window, &QQuickWindow::closing, window,
                     [closed = m_closed] { *closed = true; });
    m_opened.start();
}

QString SmoothnessRunner::error() const {
    return *m_closed && m_error.isEmpty() ? QStringLiteral("視窗在量完之前被關掉") : m_error;
}

void SmoothnessRunner::stop(const QString& error) {
    fail(error);
    *m_closed = true;
}

void SmoothnessRunner::fail(const QString& error) {
    if (m_error.isEmpty()) {
        m_error = error;
    }
}

void SmoothnessRunner::wait(int ms) const {
    if (*m_closed) {
        return;
    }
    QEventLoop loop;
    QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}

bool SmoothnessRunner::waitUntil(const std::function<bool()>& condition, int timeoutMs) const {
    QElapsedTimer waited;
    waited.start();
    while (!condition()) {
        if (*m_closed || waited.elapsed() > timeoutMs) {
            return false;
        }
        wait(5);
    }
    return true;
}

QQuickItem* SmoothnessRunner::item(const char* name) const {
    return findItem(m_window->contentItem(), QString::fromLatin1(name));
}

bool SmoothnessRunner::shown(const char* name) const {
    const QQuickItem* list = item(name);
    return list != nullptr && list->isVisible() && list->property("count").toInt() > 0;
}

bool SmoothnessRunner::ready(const char* name) {
    int last = -1;
    QElapsedTimer stable;
    stable.start();
    const bool done = waitUntil(
        [&] {
            const int count = shown(name) ? item(name)->property("count").toInt() : 0;
            if (count != last) {
                last = count;
                stable.restart();
            }
            return count > 0 && stable.elapsed() >= kStableMs;
        },
        kReadyTimeoutMs);
    if (!done) {
        fail(QStringLiteral("等不到清單：%1").arg(QString::fromLatin1(name)));
    }
    return done;
}

bool SmoothnessRunner::activate() {
    m_window->raise();
    m_window->requestActivate();
    if (waitUntil([this] { return m_window->isActive(); }, kActivateTimeoutMs)) {
        return true;
    }
    fail(QStringLiteral("視窗沒有拿到焦點，量不了按鍵"));
    return false;
}

void SmoothnessRunner::send(const KeyPress& key) const {
    qt_handleKeyEvent(m_window, QEvent::KeyPress, key.key, key.modifiers, key.text, false, 1);
    qt_handleKeyEvent(m_window, QEvent::KeyRelease, key.key, key.modifiers, key.text, false, 1);
}

void SmoothnessRunner::press(const KeyPress& key, std::vector<std::function<bool()>> conditions,
                             const std::vector<ResponseSeries*>& series) {
    wait(kIdleMs);
    if (*m_closed) {
        return;
    }
    if (m_opened.elapsed() > kMaxOpenMs) {
        stop(QStringLiteral("視窗開太久，沒有量完"));
        return;
    }
    m_probe.watch(std::move(conditions));
    const qint64 sent = m_probe.nowNs();
    send(key);
    const double handled = static_cast<double>(m_probe.nowNs() - sent) / 1e6;
    waitUntil([this] { return m_probe.reached(); }, kResponseTimeoutMs);
    if (!m_window->isActive()) {
        stop(QStringLiteral("量到一半視窗失去焦點，數字不算"));
        return;
    }
    const std::vector<qint64> times = m_probe.reachedNs();
    for (std::size_t i = 0; i < series.size(); ++i) {
        if (times[i] >= 0) {
            series[i]->ms.push_back(static_cast<double>(times[i] - sent) / 1e6);
            series[i]->handlerMs.push_back(handled);
        } else {
            ++series[i]->timeouts;
        }
    }
}

bool SmoothnessRunner::beginPlaying(const QString& folder) {
    QList<TrackRef> tracks;
    const QFileInfoList files = QDir(folder).entryInfoList(
        {QStringLiteral("*.flac"), QStringLiteral("*.wav")}, QDir::Files, QDir::Name);
    for (const QFileInfo& file : files) {
        tracks.append({QDir::toNativeSeparators(file.absoluteFilePath()), 0});
    }
    core::CaptureBackend::Options options;
    options.maxCaptureSeconds = 0;
    auto& playback = m_services.playback;
    playback.setOutputBackend(std::make_unique<core::CaptureBackend>(options));
    playback.playFrom(tracks, 0);
    if (!waitUntil([&playback] { return playback.positionMs() > 0; }, kResponseTimeoutMs)) {
        fail(QStringLiteral("播不出聲音：%1").arg(folder));
        return false;
    }
    m_played.start();
    return true;
}

QJsonObject SmoothnessRunner::endPlaying() {
    auto& playback = m_services.playback;
    // 播到一半停掉時，後面的動作就不是在播放中做的，欠載次數不能算數
    if (playback.state() != PlaybackService::State::Playing) {
        fail(QStringLiteral("量完時已經沒有在播放，欠載次數不算數"));
    }
    const PlaybackSnapshot snapshot = playback.snapshot();
    const auto& engine = playback.engine();
    const QJsonObject json{
        {QStringLiteral("backend"), QStringLiteral("Capture")},
        {QStringLiteral("seconds"), static_cast<double>(m_played.elapsed()) / 1000.0},
        {QStringLiteral("underruns"), engine.underrunsBeforePlay() + engine.underruns()},
        {QStringLiteral("bufferLowestMs"), snapshot.bufferLowestMs},
        {QStringLiteral("bufferFullMs"), snapshot.bufferFullMs}};
    playback.stop();
    return json;
}

} // namespace auralis::app
