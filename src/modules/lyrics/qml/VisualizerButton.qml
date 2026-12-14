import QtQuick
import Auralis.Ui

// 全螢幕上列的「視覺化」按鈕（畫面規格 S-15「視覺化」，US-23，T-164）：按下開關浮層，浮層裡是標籤
// 「視覺化」與「關閉」「頻譜條」「波形」三選一；選了立即生效（寫 LYR/visualizer，和設定頁同一份），
// 浮層不自動關（點外面或 Esc 關，按這個按鈕本身也是開關）。滑鼠按了不搶焦點（空白鍵照舊是播放／暫停），
// Tab 走得到；頁面在它有焦點或浮層開著時讓上下兩列保持顯示。
IconButton {
    id: button

    readonly property var modes: ["off", "spectrum", "waveform"]
    property alias popover: panel

    objectName: "fsVisualizerButton"
    iconName: "visualizer"
    text: qsTr("視覺化")
    checked: panel.visible
    focusPolicy: Qt.TabFocus
    onClicked: panel.visible ? panel.close() : panel.open()

    Popover {
        id: panel

        x: button.width - width
        y: button.height + Theme.space2

        contentItem: Column {
            objectName: "fsVisualizerPopover"
            padding: Theme.space4
            spacing: Theme.space2

            Text {
                text: qsTr("視覺化")
                font: Theme.label
                color: Theme.inkMuted
            }
            SegmentedControl {
                objectName: "fsVisualizerMode"
                label: qsTr("視覺化")
                model: [{ text: qsTr("關閉") }, { text: qsTr("頻譜條") }, { text: qsTr("波形") }]
                // V 鍵與設定頁也會改：用 Binding，點選時控制項自己寫 currentIndex 也不會斷開
                Binding on currentIndex {
                    value: button.modes.indexOf(Visualizer.mode)
                }
                onActivated: index => Visualizer.setMode(button.modes[index])
            }
        }
    }
}
