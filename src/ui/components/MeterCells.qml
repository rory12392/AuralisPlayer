pragma ComponentBehavior: Bound
import QtQuick

// 格狀儀表（介面規範 §3，例：緩衝水位）：標籤、數值文字與一排格子，填滿的格子是 ink 高格、
// 沒填的是 line 矮格。value 是 0–1，-1 是不知道（一格都不填，文字由使用處寫「—」）。只讀。
Column {
    id: meter

    property string label
    // 數值文字一定要給：不能只靠格子
    property string text
    property real value: -1

    readonly property int cellCount: 32
    readonly property int filled: value <= 0 ? 0 : Math.max(1, Math.min(cellCount, Math.round(value * cellCount)))

    spacing: Theme.space2
    Accessible.role: Accessible.StaticText
    Accessible.name: label + " " + text

    Item {
        width: meter.width
        height: Theme.lineLabel

        Text {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: meter.label
            font: Theme.label
            color: Theme.inkMuted
        }
        Text {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            text: meter.text
            font: Theme.monoSmall
            color: Theme.ink
        }
    }

    Item {
        id: cells
        readonly property real gap: 2 * Theme.hairline
        width: meter.width
        height: Theme.space4

        Repeater {
            model: meter.cellCount
            delegate: Rectangle {
                required property int index
                readonly property bool on: index < meter.filled
                // 位置取整數像素，格距才不會忽寬忽窄地糊掉
                x: Math.round(index * (cells.width + cells.gap) / meter.cellCount)
                width: Math.round((index + 1) * (cells.width + cells.gap) / meter.cellCount) - x - cells.gap
                height: on ? cells.height : 3 * Theme.hairline
                anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                color: on ? Theme.ink : Theme.line
            }
        }
    }
}
