#include "shell/waveform_controller.h"

#include "waveform/waveform_service.h"

#include <QJSEngine>

namespace auralis::ui {

namespace {

WaveformController* g_instance = nullptr;

} // namespace

WaveformController::WaveformController(core::WaveformService& service, QObject* parent)
    : QObject(parent), m_service(service) {
    connect(&service, &core::WaveformService::changed, this, &WaveformController::changed);
}

WaveformController::~WaveformController() {
    if (g_instance == this) {
        g_instance = nullptr;
    }
}

QByteArray WaveformController::peaks() const {
    return m_service.peaks();
}

void WaveformController::setInstance(WaveformController* instance) {
    g_instance = instance;
}

WaveformController* WaveformController::create(QQmlEngine*, QJSEngine*) {
    Q_ASSERT_X(g_instance, "WaveformController", "主程式要在建立 QML 引擎前呼叫 bindCoreServices");
    // 核心的 WaveformService 擁有它，QML 的垃圾回收不能刪
    QJSEngine::setObjectOwnership(g_instance, QJSEngine::CppOwnership);
    return g_instance;
}

} // namespace auralis::ui
