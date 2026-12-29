import QtQuick
import Auralis.Ui

// 全螢幕的下列（畫面規格 S-15，高 96）：播放位置、進度條、長度，右邊是輸出狀態。
// shown 為 false 時以 motionPanel 淡出（AC-17-4）；instantMotion 為 true 時直接到位（AC-32-3）。
// 進度條有焦點時左右鍵由進度條用掉（跳轉 5 秒），頁面看 progressFocused 讓上下兩列保持顯示。
Item {
    id: bar

    property bool shown: true
    property bool instantMotion: false
    readonly property alias progressFocused: progress.activeFocus

    objectName: "fsBottomBar"
    height: Theme.space24
    opacity: bar.shown ? 1 : 0
    Behavior on opacity {
        enabled: !bar.instantMotion
        onEnabledChanged: if (!enabled) bar.opacity = Qt.binding(() => bar.shown ? 1 : 0)
        NumberAnimation {
            duration: Theme.motionPanel
            easing.bezierCurve: Theme.easeStandard
        }
    }

    Text {
        id: positionText
        objectName: "fsPosition"
        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        // 拖曳時即時顯示拖到的時間
        text: Player.formatTime(progress.pressed ? progress.value : Player.positionMs)
        font: Theme.monoSmall
        color: Theme.inkMuted
    }
    Slider {
        id: progress
        objectName: "fsProgress"
        anchors.left: positionText.right
        anchors.leftMargin: Theme.space3
        anchors.right: duration.left
        anchors.rightMargin: Theme.space3
        anchors.verticalCenter: parent.verticalCenter
        variant: "progress"
        label: qsTr("播放進度")
        enabled: Player.durationMs > 0
        from: 0
        to: Math.max(Player.durationMs, 1)
        // 不設 stepSize：設了滑鼠的落點會被取到級距上；有焦點時左右鍵一次 5 秒（不切歌）
        keyStep: 5000
        value: Player.positionMs

        // 同播放列：按下時斷開和播放位置的繫結，放開（或按完鍵）時跳轉並接回
        function commit() {
            Player.seek(Math.round(value))
            value = Qt.binding(() => Player.positionMs)
        }
        onPressedChanged: {
            if (pressed)
                value = value
            else
                commit()
        }
        onMoved: if (!pressed) commit()
    }
    Text {
        id: duration
        objectName: "fsDuration"
        anchors.right: output.left
        anchors.rightMargin: Theme.space8
        anchors.verticalCenter: parent.verticalCenter
        text: Player.formatTime(Player.durationMs)
        font: Theme.monoSmall
        color: Theme.inkMuted
    }

    FullscreenOutputStatus {
        id: output
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        // 小視窗：進度條至少留 space24
        maximumWidth: bar.width - positionText.width - duration.width - 2 * Theme.space3 - Theme.space8 - Theme.space24
    }
}
