import QtQuick

// 音量（S-02 播放列右側，AC-02-7）：標籤「音量」、滑桿、數值。100% 以外時輸出狀態變成非位元完美
// （輸出按鈕寫「音量 n%」）；DSD 直通播放中停用，滑鼠移上去說明原因。窄視窗（wide 為 false）不顯示標籤。
Item {
    id: control

    property bool wide: true

    implicitWidth: volumeRow.width
    implicitHeight: Theme.controlHeight

    Row {
        id: volumeRow
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.space2

        Text {
            visible: control.wide
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("音量")
            font: Theme.label
            color: Theme.inkMuted
        }
        Slider {
            id: volume
            objectName: "volumeSlider"
            anchors.verticalCenter: parent.verticalCenter
            width: control.wide ? Theme.space24 : Theme.space12 + Theme.space4
            label: qsTr("音量")
            Accessible.description: Player.volumeUnavailableReason
            enabled: Player.volumeAvailable
            from: 0
            to: 100
            // 不設 stepSize：設了滑鼠的落點會被取到級距上；左右鍵一次 5%
            keyStep: 5
            value: Player.volume

            // 拖曳與方向鍵都立即生效；使用者動過之後 value 不再跟著服務，放開（或按完鍵）時接回
            onMoved: {
                Player.volume = Math.round(value)
                if (!pressed)
                    value = Qt.binding(() => Player.volume)
            }
            onPressedChanged: {
                if (pressed)
                    value = value
                else
                    value = Qt.binding(() => Player.volume)
            }
        }
        Text {
            objectName: "volumeText"
            anchors.verticalCenter: parent.verticalCenter
            // 固定寬度（放得下「100%」），數值變動時滑桿不位移
            width: Theme.space8 + Theme.space1
            horizontalAlignment: Text.AlignRight
            text: qsTr("%1%").arg(Player.volume)
            font: Theme.monoSmall
            color: Player.volumeAvailable ? Theme.inkMuted : Theme.inkFaint
        }
    }

    // 停用的滑桿收不到滑鼠事件，hover 由外層偵測
    HoverHandler {
        id: volumeHover
    }
    ToolTip {
        objectName: "volumeToolTip"
        visible: !Player.volumeAvailable && volumeHover.hovered
        text: Player.volumeUnavailableReason
    }
}
