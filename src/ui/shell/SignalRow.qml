import QtQuick

// 訊號頁的一列數值（畫面規格 S-22）：左邊名稱、右邊等寬數值，下面一條髮絲線。無互動。
Item {
    id: row

    property string label
    property string value

    implicitHeight: Theme.rowHeightCompact
    Accessible.role: Accessible.StaticText
    Accessible.name: label + " " + value

    Text {
        id: labelText
        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        text: row.label
        font: Theme.bodyMedium
        color: Theme.inkMuted
    }
    Text {
        anchors.left: labelText.right
        anchors.leftMargin: Theme.space3
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        text: row.value
        font: Theme.monoSmall
        color: Theme.ink
        horizontalAlignment: Text.AlignRight
        elide: Text.ElideRight
    }
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Theme.hairline
        color: Theme.lineFaint
    }
}
