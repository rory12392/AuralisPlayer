pragma ComponentBehavior: Bound
import QtQuick

// 「現在的狀態」（介面規範 §3）：標題加「名稱＋值」列，只讀。rows 是 [{ name, value, tone }]，
// tone：muted（預設）、ink、amber、signal。值靠右、放不下時換行，不截斷。
Column {
    id: list

    property string title: qsTr("現在的狀態")
    property var rows: []

    spacing: Theme.space2

    Text {
        width: list.width
        text: list.title
        font: Theme.label
        color: Theme.ink
        elide: Text.ElideRight
    }
    Column {
        width: list.width

        Repeater {
            // 用列數當模型：值每秒更新好幾次時只換文字，不重建各列
            model: list.rows.length
            delegate: Item {
                id: row

                required property int index
                readonly property var entry: list.rows[index] ?? { name: "", value: "" }
                readonly property string tone: entry.tone ?? "muted"

                objectName: "statusRow" + index
                width: list.width
                height: Math.max(Theme.rowHeightCompact,
                                 Math.max(name.implicitHeight, value.implicitHeight) + 2 * Theme.space2)
                Accessible.role: Accessible.StaticText
                Accessible.name: entry.name + " " + entry.value

                Text {
                    id: name
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, row.width / 2)
                    text: row.entry.name
                    font: Theme.small
                    color: Theme.ink
                    elide: Text.ElideRight
                }
                Text {
                    id: value
                    objectName: "statusValue"
                    anchors.left: name.right
                    anchors.leftMargin: Theme.space4
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: row.entry.value
                    font: Theme.monoSmall
                    color: row.tone === "amber" ? Theme.amber
                           : row.tone === "signal" ? Theme.signal
                           : row.tone === "ink" ? Theme.ink
                           : Theme.inkMuted
                    horizontalAlignment: Text.AlignRight
                    wrapMode: Text.Wrap
                }
                Rectangle {
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                    height: Theme.hairline
                    color: Theme.lineFaint
                }
            }
        }
    }
}
