pragma ComponentBehavior: Bound
import QtQuick

// 1px 線框（介面規範 §3）。title 是左上的標籤；index 在右上，只放有資訊的東西
// （快捷鍵、數量），沒有就留空。內容放在 Panel 裡面，由內容的 implicitHeight 決定高度。無互動。
Item {
    id: panel

    property string title
    property string index
    default property alias content: body.data

    implicitWidth: Theme.panelWidth
    implicitHeight: header.height + body.childrenRect.height + 2 * Theme.space6

    Rectangle {
        anchors.fill: parent
        color: Theme.transparent
        border.width: Theme.hairline
        border.color: Theme.line
        radius: Theme.radius0
    }

    Item {
        id: header
        visible: panel.title.length > 0 || panel.index.length > 0
        x: Theme.space6
        y: Theme.space6
        width: panel.width - 2 * Theme.space6
        height: visible ? Theme.lineLabel + Theme.space4 : 0

        Text {
            anchors.left: parent.left
            anchors.right: indexText.left
            anchors.rightMargin: Theme.space3
            text: panel.title
            font: Theme.label
            color: Theme.inkMuted
            elide: Text.ElideRight
        }
        Text {
            id: indexText
            anchors.right: parent.right
            text: panel.index
            font: Theme.monoSmall
            color: Theme.inkMuted
        }
    }

    Item {
        id: body
        x: Theme.space6
        y: header.y + header.height
        width: panel.width - 2 * Theme.space6
        height: childrenRect.height
    }
}
