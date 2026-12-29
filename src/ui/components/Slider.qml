import QtQuick
import QtQuick.Templates as T

// 進度與音量（介面規範 §3）：1px lineStrong 軌道；variant progress 的已播段是 3px amber（正在播放的訊號），
// volume 的已調段是 3px ink。把手是小方塊。
// centered（等化器的增益與前級增益）：已調段從 0 的位置往把手畫 3px ink，0 的位置畫一條 1px lineStrong 短刻度；
// 0 在範圍端點時（例：前級增益 −30 至 0）刻度畫在那一端。例：Slider { variant: "centered"; from: -15; to: 15; keyStep: 0.5 }
// 左右鍵微調（stepSize 或 keyStep）；label 是 Accessible.name。
T.Slider {
    id: control

    property string label
    property string variant: "volume"
    // 只給左右鍵用的級距（0 表示用 stepSize）。設了 stepSize，滑鼠點擊與拖曳的值也會被取到級距上、
    // 把手不會停在滑鼠的位置；要落在滑鼠位置的（進度條）不設 stepSize，改設這個
    property real keyStep: 0
    // 畫不畫軌道與已播段；WaveformSeek 有輪廓時換成自己的底圖
    property bool trackVisible: true

    Keys.onPressed: event => {
        if (keyStep <= 0 || (event.key !== Qt.Key_Left && event.key !== Qt.Key_Right))
            return
        const forward = (event.key === Qt.Key_Right) !== mirrored
        const next = Math.max(from, Math.min(to, value + (forward ? keyStep : -keyStep)))
        event.accepted = true
        if (next !== value) {
            value = next
            moved()
        }
    }

    readonly property int thickness: 3 * Theme.hairline
    // centered：0 在軌道上的位置（0–1，已含左右鏡像）；0 不在範圍內時夾到最近的一端
    readonly property real originPosition: {
        const span = to - from
        const p = span === 0 ? 0 : Math.max(0, Math.min(1, (0 - from) / span))
        return mirrored ? 1 - p : p
    }

    implicitWidth: Theme.sidebarWidth
    implicitHeight: Theme.hitMin
    padding: 0
    activeFocusOnTab: true
    focusPolicy: Qt.StrongFocus
    Accessible.name: label

    background: Item {
        x: control.leftPadding
        y: control.topPadding
        width: control.availableWidth
        height: control.availableHeight
        visible: control.trackVisible

        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width
            height: Theme.hairline
            color: control.enabled ? Theme.lineStrong : Theme.line
        }
        Rectangle {
            objectName: "filled"
            readonly property bool centered: control.variant === "centered"
            anchors.verticalCenter: parent.verticalCenter
            x: centered ? Math.min(control.originPosition, control.visualPosition) * parent.width : 0
            width: (centered ? Math.abs(control.visualPosition - control.originPosition) : control.visualPosition)
                   * parent.width
            height: control.thickness
            color: !control.enabled ? Theme.inkFaint
                   : control.variant === "progress" ? Theme.amber : Theme.ink
        }
        // 畫在已調段之後（上面），已調段蓋到 0 的位置時刻度仍看得到
        Rectangle {
            objectName: "zeroTick"
            visible: control.variant === "centered"
            anchors.verticalCenter: parent.verticalCenter
            x: Math.min(control.originPosition * parent.width, parent.width - width)
            width: Theme.hairline
            height: Theme.space2
            color: control.enabled ? Theme.lineStrong : Theme.line
        }
    }

    handle: Rectangle {
        x: control.leftPadding + control.visualPosition * (control.availableWidth - width)
        y: control.topPadding + (control.availableHeight - height) / 2
        width: Theme.space2 + Theme.space1 / 2
        height: width
        radius: Theme.radius0
        visible: control.enabled
        color: control.pressed || control.hovered || control.visualFocus ? Theme.ink : Theme.surface
        border.width: Theme.hairline
        border.color: Theme.ink

        FocusFrame {
            visible: control.visualFocus
        }
    }
}
