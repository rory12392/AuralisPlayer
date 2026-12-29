pragma ComponentBehavior: Bound
import QtQuick

// 上排（介面規範 §4）：品牌、分頁、指令面板的入口、模組登記的常駐項目、輸出按鈕，橫跨整個視窗、每一頁都在。
// 分頁按下時只發出 tabActivated(id)（空字串是音樂），換到哪一頁由主視窗殼決定。
Rectangle {
    id: bar

    // 和正在播放面板自動收合的寬度（1200）相同
    readonly property bool wide: width >= 1200
    readonly property LoggingCategory log: LoggingCategory {
        name: "auralis.ui"
    }
    signal tabActivated(string id)

    implicitHeight: Theme.headerHeight
    color: Theme.bg

    // 品牌：6px 琥珀方點＋字樣，寬度和下面的側欄相同
    Item {
        id: brand
        anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
        width: Theme.sidebarWidth

        Rectangle {
            id: mark
            anchors.left: parent.left
            anchors.leftMargin: Theme.space3
            anchors.verticalCenter: parent.verticalCenter
            width: 6 * Theme.hairline
            height: width
            radius: Theme.radius0
            color: Theme.amber
        }
        Text {
            anchors.left: mark.right
            anchors.leftMargin: Theme.space3
            anchors.verticalCenter: parent.verticalCenter
            text: "AURALIS"
            font: Theme.brand
            color: Theme.ink
        }
    }

    TopTabs {
        id: tabs
        objectName: "topTabs"
        anchors { left: brand.right; top: parent.top; bottom: parent.bottom }
        anchors.leftMargin: Theme.space6
        onActivated: id => bar.tabActivated(id)
    }

    // 指令面板的入口（S-23），後面是模組登記的常駐項目（addToolbarItem），在分頁右邊、每一頁都有。
    // 寬度照項目的 implicitWidth；放不下時排在後面的縮窄，不和輸出按鈕重疊。
    // 每一塊各自載入：載入失敗只讓那一塊不出現並寫日誌
    Row {
        id: toolbarItems
        objectName: "toolbarItems"
        readonly property real room: Math.max(0, outputSlot.x - x - Theme.space6)
        anchors { left: tabs.right; top: parent.top; bottom: parent.bottom }
        anchors.leftMargin: Theme.space8
        spacing: Theme.space4

        PaletteButton {
            objectName: "paletteButton"
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(implicitWidth, toolbarItems.room)
        }
        Repeater {
            model: UiRegistry.toolbarItems
            delegate: Loader {
                required property var modelData
                readonly property Item box: item as Item
                anchors.verticalCenter: parent ? parent.verticalCenter : undefined
                visible: status === Loader.Ready
                width: box ? Math.max(0, Math.min(box.implicitWidth, toolbarItems.room - x)) : 0
                height: box ? box.implicitHeight : 0
                source: modelData.source
                onStatusChanged: {
                    if (status === Loader.Error)
                        console.warn(bar.log, "工具列項目載入失敗", modelData.id, modelData.source)
                }
            }
        }
    }

    // 輸出按鈕：寬視窗時和下面的右面板同寬；窄視窗只留取樣率與狀態點（介面規範 §4），
    // 寬度放得下最長的「705.6 kHz / 32 bit」
    Item {
        id: outputSlot
        objectName: "outputSlot"
        anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
        width: bar.wide ? Theme.panelWidth : Theme.sidebarWidth

        OutputButton {
            objectName: "outputButton"
            anchors.fill: parent
            anchors.rightMargin: Theme.space6
            anchors.topMargin: Theme.space1
            anchors.bottomMargin: Theme.space1
            compact: !bar.wide
        }
    }

    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: Theme.hairline
        color: Theme.line
    }
}
