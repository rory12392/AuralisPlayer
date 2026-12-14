#pragma once

#include <QList>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QtQml/qqmlregistration.h>

#include <optional>

class QQmlEngine;
class QJSEngine;

namespace auralis {
class ModuleSettings;
} // namespace auralis

namespace auralis::mod::lyr {

/// 迷你播放器的位置（AC-24-3）：記住的左上角 saved 讓視窗中心落在 screens 其中一個裡面時照用；
/// 沒有記過或不在任何螢幕內時放 workArea（主螢幕的工作區）右下角、離右邊與下邊 margin。
QPoint placeMiniPlayer(const std::optional<QPoint>& saved, const QList<QRect>& screens,
                       const QRect& workArea, const QSize& size, int margin);

/// 迷你播放器（S-19）的設定：LYR/mini/topmost（置頂，預設開）、LYR/mini/geometry（左上角位置）。
/// QML 以單例 MiniPlayerSettings 取用；模組在 start() 建立並 setInstance。
/// 執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class MiniPlayerSettings : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool topmost READ topmost NOTIFY topmostChanged)

public:
    /// settings 可以是 nullptr（測試）：置頂開、沒有記住的位置，寫入不做事。
    explicit MiniPlayerSettings(ModuleSettings* settings, QObject* parent = nullptr);
    ~MiniPlayerSettings() override;

    bool topmost() const { return m_topmost; }
    /// 「置頂」／「取消置頂」：寫進 LYR/mini/topmost，同值不通知。
    Q_INVOKABLE void setTopmost(bool on);
    /// 視窗移動後的左上角，寫進 LYR/mini/geometry。
    Q_INVOKABLE void savePosition(int x, int y);
    /// 記住的左上角；沒有記過或值壞掉時沒有。
    std::optional<QPoint> savedPosition() const;
    /// 視窗要放的左上角：照目前接著的螢幕與主螢幕的工作區算（placeMiniPlayer）。
    Q_INVOKABLE QPoint initialPosition(int width, int height, int margin) const;

    static void setInstance(MiniPlayerSettings* instance);
    static MiniPlayerSettings* create(QQmlEngine*, QJSEngine*);

signals:
    void topmostChanged();

private:
    ModuleSettings* m_settings;
    bool m_topmost = true;
};

} // namespace auralis::mod::lyr
