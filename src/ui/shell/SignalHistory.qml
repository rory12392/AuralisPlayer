pragma ComponentBehavior: Bound
import QtQuick

// 最近 30 分鐘的緩衝最低點（畫面規格 S-22）：每 30 秒一條，共 60 條，最右邊是現在。
// 高度是占滿水位的比例。沒有量到的格（-1）不畫；欠載的格（0）畫成底部的空心方塊並另寫一行說明，
// 兩者看起來不同，也不只靠顏色。
Column {
    id: history

    // 毫秒，舊的在前、最後一個是目前這 30 秒；-1 是沒有量到
    property list<double> values: []
    property double fullMs: -1

    readonly property int slotCount: 60
    readonly property int underrunSlots: values.filter(value => value === 0).length

    spacing: Theme.space2

    Text {
        text: qsTr("最近 30 分鐘的緩衝最低點，每 30 秒一條")
        width: parent.width
        font: Theme.small
        color: Theme.inkMuted
        wrapMode: Text.Wrap
    }

    Item {
        id: chart
        width: history.width
        height: Theme.space24
        Accessible.role: Accessible.Graphic
        Accessible.name: qsTr("最近 30 分鐘的緩衝最低點，%1 格有欠載").arg(history.underrunSlots)

        Repeater {
            model: history.slotCount
            delegate: Rectangle {
                id: bar
                required property int index
                readonly property double value: history.values[history.values.length - history.slotCount + index] ?? -1
                readonly property bool underrun: value === 0

                objectName: "signalHistoryBar" + index
                visible: value === 0 || (value > 0 && history.fullMs > 0)
                x: Math.round(index * chart.width / history.slotCount)
                width: Math.max(Theme.hairline,
                                Math.round((index + 1) * chart.width / history.slotCount) - x - Theme.hairline)
                height: underrun ? Theme.space2
                                 : Math.max(Theme.hairline, Math.round(Math.min(1, value / history.fullMs) * chart.height))
                anchors.bottom: parent ? parent.bottom : undefined
                color: underrun ? Theme.transparent : Theme.ink
                border.width: underrun ? Theme.hairline : 0
                border.color: Theme.ink
            }
        }
        Rectangle {
            anchors.top: parent.bottom
            width: parent.width
            height: Theme.hairline
            color: Theme.line
        }
    }

    Item {
        width: history.width
        height: Theme.lineSmall

        Text {
            anchors.left: parent.left
            text: qsTr("−30 分")
            font: Theme.monoSmall
            color: Theme.inkMuted
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: qsTr("−15 分")
            font: Theme.monoSmall
            color: Theme.inkMuted
        }
        Text {
            anchors.right: parent.right
            text: qsTr("現在")
            font: Theme.monoSmall
            color: Theme.inkMuted
        }
    }

    Text {
        objectName: "signalHistoryUnderruns"
        visible: history.underrunSlots > 0
        width: parent.width
        text: qsTr("空心的 %1 格有欠載").arg(history.underrunSlots)
        font: Theme.small
        color: Theme.ink
        wrapMode: Text.Wrap
    }
}
