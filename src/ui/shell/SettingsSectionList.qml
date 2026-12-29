pragma ComponentBehavior: Bound
import QtQuick

// 設定頁左邊的分區清單（畫面規格 S-16）：外觀照側欄。Tab 只停在目前的分區，上下鍵移動並立即切換。
// 只負責顯示與發出 activated(id)，目前是哪一區由設定頁決定。
Rectangle {
    id: list

    // [{ id, title }]
    property var sections: []
    property string current
    signal activated(string id)

    function focusCurrent() {
        const item = rows.itemAt(list.sections.findIndex(s => s.id === list.current)) as Item
        if (item && !item.activeFocus)
            item.forceActiveFocus(Qt.OtherFocusReason)
    }

    function select(i) {
        const item = rows.itemAt(i) as Item
        if (!item)
            return
        item.forceActiveFocus(Qt.TabFocusReason)
        list.activated(list.sections[i].id)
    }

    // 視窗矮、分區多時把有焦點的列捲進可見範圍
    function reveal(item) {
        if (item.y < flick.contentY)
            flick.contentY = item.y
        else if (item.y + item.height > flick.contentY + flick.height)
            flick.contentY = item.y + item.height - flick.height
    }

    width: Theme.sidebarWidth
    color: Theme.bg
    Accessible.role: Accessible.PageTabList
    Accessible.name: qsTr("設定分區")

    Rectangle {
        anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
        width: Theme.hairline
        color: Theme.line
    }
    Text {
        id: heading
        anchors { left: parent.left; right: parent.right; top: parent.top }
        anchors.leftMargin: Theme.space3
        anchors.topMargin: Theme.space4
        text: qsTr("設定")
        font: Theme.label
        color: Theme.inkMuted
    }
    Flickable {
        id: flick
        anchors { left: parent.left; right: parent.right; top: heading.bottom; bottom: parent.bottom }
        anchors.topMargin: Theme.space2
        anchors.rightMargin: Theme.hairline
        contentHeight: column.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        WheelScroll { flickable: flick; lineHeight: Theme.rowHeightCompact }

        Column {
            id: column
            width: parent.width

            Repeater {
                id: rows
                // 用列數當模型：登記處有變動時各列不重建，鍵盤焦點留著
                model: list.sections.length
                delegate: SidebarItem {
                    id: row

                    required property int index
                    readonly property var entry: list.sections[index] ?? { id: "", title: "" }

                    objectName: "settingsNav-" + entry.id
                    width: column.width
                    text: entry.title
                    current: entry.id === list.current
                    // 有焦點的列不能移出 Tab 順序（Qt 會拒絕），焦點離開後才移出
                    activeFocusOnTab: current || activeFocus
                    onClicked: {
                        row.forceActiveFocus(Qt.MouseFocusReason)
                        list.activated(entry.id)
                    }
                    onActiveFocusChanged: if (activeFocus) list.reveal(row)
                    Keys.onUpPressed: list.select(index - 1)
                    Keys.onDownPressed: list.select(index + 1)
                }
            }
        }
    }
}
