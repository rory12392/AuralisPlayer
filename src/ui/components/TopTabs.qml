pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Templates as T

// 上排分頁（介面規範 §3）：第一個固定是「音樂」（id 是空字串），其餘照 UiRegistry.topTabs 的登記；
// 目前的分頁是 ink 字＋2px amber 底線。Tab 只停在目前的分頁，左右鍵切換。
// 只負責顯示與發出 activated(id)，換頁由使用處做：目前是哪一頁以 Navigator 為準，這裡不自己記選取。
Item {
    id: control

    property var model: [{ id: "", title: qsTr("音樂") }].concat(UiRegistry.topTabs)
    // 目前分頁的 id；空字串是音樂
    property string current: Navigator.currentTopTab
    readonly property alias count: tabs.count
    signal activated(string id)

    implicitWidth: row.implicitWidth
    implicitHeight: Theme.headerHeight
    Accessible.role: Accessible.PageTabList

    function select(i) {
        if (i < 0 || i >= tabs.count)
            return
        // 先移焦點再換頁：Qt 不允許把目前有焦點的那個移出 Tab 順序
        tabs.itemAt(i).forceActiveFocus(Qt.TabFocusReason)
        control.activated(control.model[i].id)
    }

    Row {
        id: row
        height: parent.height
        spacing: Theme.space6

        Repeater {
            id: tabs
            model: control.model
            delegate: T.AbstractButton {
                id: tab

                required property var modelData
                required property int index
                readonly property bool current: control.current === modelData.id

                objectName: "topTab-" + (modelData.id.length > 0 ? modelData.id : "music")
                implicitWidth: implicitContentWidth
                height: row.height
                text: modelData.title
                activeFocusOnTab: current
                focusPolicy: Qt.StrongFocus
                Accessible.role: Accessible.PageTab
                Accessible.name: text
                Accessible.selected: current

                onClicked: control.activated(modelData.id)
                Keys.onLeftPressed: control.select(index - 1)
                Keys.onRightPressed: control.select(index + 1)

                contentItem: Text {
                    text: tab.text
                    font: Theme.bodyMedium
                    color: tab.current || tab.hovered ? Theme.ink : Theme.inkMuted
                    verticalAlignment: Text.AlignVCenter
                }

                background: Item {
                    Rectangle {
                        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                        height: 2 * Theme.hairline
                        color: tab.current ? Theme.amber : Theme.transparent
                    }
                    // 分頁和上排一樣高，焦點框縮進上下緣才不會跑出視窗
                    FocusFrame {
                        anchors.topMargin: Theme.space3
                        anchors.bottomMargin: Theme.space3
                        visible: tab.visualFocus
                    }
                }
            }
        }
    }
}
