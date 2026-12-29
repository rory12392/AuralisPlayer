import QtQuick
import Auralis.Ui

// tst_output_panel 用的輸出面板區塊：一個小標加六列勾選框，讓面板在 960×640 放不下。
Column {
    spacing: Theme.space2

    Text {
        text: qsTr("測試區塊")
        font: Theme.label
        color: Theme.inkMuted
    }
    Repeater {
        model: 6
        delegate: Checkbox {
            required property int index
            objectName: "panelFixtureBox" + index
            height: Theme.controlHeight
            text: qsTr("測試選項 %1").arg(index + 1)
        }
    }
}
