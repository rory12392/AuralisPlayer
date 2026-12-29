#pragma once

#include <QByteArray>
#include <QObject>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

namespace auralis::core {
class WaveformService;
}

namespace auralis::ui {

/// 目前曲目的波形輪廓（US-37 AC-37-5）：QML 以單例 Waveform 取用，交給 WaveformSeek 畫。
/// 換曲的當下就換成新曲的或變成空的，不會留著上一首的。執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class WaveformController : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Waveform)
    QML_SINGLETON
    /// 有沒有輪廓；沒有時播放列畫一般的進度條。
    Q_PROPERTY(bool available READ available NOTIFY changed)
    /// 點數（沒有輪廓時是 0）。
    Q_PROPERTY(int count READ count NOTIFY changed)
    /// 每點一個位元組，0–255 是 0 到滿刻度的峰值；QML 拿到的是 ArrayBuffer。
    Q_PROPERTY(QByteArray peaks READ peaks NOTIFY changed)

public:
    explicit WaveformController(core::WaveformService& service, QObject* parent = nullptr);
    ~WaveformController() override;

    bool available() const { return !peaks().isEmpty(); }
    int count() const { return static_cast<int>(peaks().size()); }
    QByteArray peaks() const;

    /// bindCoreServices 會放好核心服務的那一份；測試可以在之後換成自己的。
    static void setInstance(WaveformController* instance);
    static WaveformController* create(QQmlEngine*, QJSEngine*);

signals:
    void changed();

private:
    core::WaveformService& m_service;
};

} // namespace auralis::ui
