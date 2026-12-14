#include "mini_player_settings.h"

#include <auralis/module_settings.h>

#include <QGuiApplication>
#include <QJSEngine>
#include <QScreen>

namespace auralis::mod::lyr {

namespace {
MiniPlayerSettings* g_instance = nullptr;

const QString kTopmostKey = QStringLiteral("mini/topmost");
const QString kGeometryKey = QStringLiteral("mini/geometry");
} // namespace

QPoint placeMiniPlayer(const std::optional<QPoint>& saved, const QList<QRect>& screens,
                       const QRect& workArea, const QSize& size, int margin) {
    if (saved) {
        // 看中心點：左上角還在螢幕邊上、視窗大半在外面時也算不在螢幕內（同主視窗找螢幕的規則）
        const QPoint center = *saved + QPoint(size.width() / 2, size.height() / 2);
        for (const QRect& screen : screens) {
            if (screen.contains(center)) {
                return *saved;
            }
        }
    }
    return {workArea.x() + workArea.width() - margin - size.width(),
            workArea.y() + workArea.height() - margin - size.height()};
}

MiniPlayerSettings::MiniPlayerSettings(ModuleSettings* settings, QObject* parent)
    : QObject(parent), m_settings(settings) {
    if (m_settings) {
        m_topmost = m_settings->value(kTopmostKey, true).toBool();
    }
}

MiniPlayerSettings::~MiniPlayerSettings() {
    if (g_instance == this) {
        g_instance = nullptr;
    }
}

void MiniPlayerSettings::setTopmost(bool on) {
    if (on == m_topmost) {
        return;
    }
    m_topmost = on;
    if (m_settings) {
        m_settings->setValue(kTopmostKey, on);
    }
    emit topmostChanged();
}

void MiniPlayerSettings::savePosition(int x, int y) {
    if (m_settings) {
        m_settings->setValue(kGeometryKey, QPoint(x, y));
    }
}

std::optional<QPoint> MiniPlayerSettings::savedPosition() const {
    if (!m_settings) {
        return std::nullopt;
    }
    const QVariant value = m_settings->value(kGeometryKey, {});
    if (value.typeId() != QMetaType::QPoint) {
        return std::nullopt;
    }
    return value.toPoint();
}

QPoint MiniPlayerSettings::initialPosition(int width, int height, int margin) const {
    QList<QRect> screens;
    for (const QScreen* screen : QGuiApplication::screens()) {
        screens.append(screen->geometry());
    }
    const QScreen* primary = QGuiApplication::primaryScreen();
    const QRect workArea = primary ? primary->availableGeometry() : QRect();
    return placeMiniPlayer(savedPosition(), screens, workArea, QSize(width, height), margin);
}

void MiniPlayerSettings::setInstance(MiniPlayerSettings* instance) {
    g_instance = instance;
}

MiniPlayerSettings* MiniPlayerSettings::create(QQmlEngine*, QJSEngine*) {
    Q_ASSERT_X(g_instance, "MiniPlayerSettings", "模組要在建立迷你播放器前呼叫 setInstance");
    QJSEngine::setObjectOwnership(g_instance, QJSEngine::CppOwnership);
    return g_instance;
}

} // namespace auralis::mod::lyr
