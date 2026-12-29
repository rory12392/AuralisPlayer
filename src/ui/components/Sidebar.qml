pragma ComponentBehavior: Bound
import QtQuick

// 側欄（介面規範 §4，只在音樂分頁）：側欄頁一頁一列、模組的側欄區塊（例：播放清單區），
// 最下面是掃描狀態（掃描中才出現）。某一頁有同 id 的區塊時由區塊代替那一列（例：音樂庫的四列）。
Rectangle {
    id: sidebar

    width: Theme.sidebarWidth
    color: Theme.bg

    Rectangle {
        anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
        width: Theme.hairline
        color: Theme.line
    }

    Flickable {
        id: pages
        anchors { left: parent.left; right: parent.right; top: parent.top; bottom: scanArea.top }
        anchors.topMargin: Theme.space2
        anchors.rightMargin: Theme.hairline
        contentHeight: column.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        WheelScroll { flickable: pages; lineHeight: Theme.rowHeightCompact }

        Column {
            id: column
            width: parent.width

            Repeater {
                model: UiRegistry.sidebarPages.filter(
                           page => !UiRegistry.sidebarSections.some(section => section.id === page.id))
                delegate: SidebarItem {
                    id: pageItem
                    required property var modelData
                    objectName: "sidebarPage-" + pageItem.modelData.id
                    width: column.width
                    text: pageItem.modelData.title
                    // 底下的頁（音樂庫的舊分頁 id、專輯詳細頁 library/album）也算選取（S-02 v1.4）
                    current: Navigator.currentPage === pageItem.modelData.id
                             || Navigator.currentPage.startsWith(pageItem.modelData.id + "/")
                    onClicked: Navigator.open(pageItem.modelData.id)
                }
            }
            Repeater {
                model: UiRegistry.sidebarSections
                delegate: PageArea {
                    id: section
                    required property var modelData
                    width: column.width
                    height: section.item ? section.item.implicitHeight : Theme.rowHeight
                    source: section.modelData.source
                }
            }
        }
    }

    // 掃描狀態：其他分頁時顯示在狀態列（ShellStatusBar）
    Item {
        id: scanArea
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        anchors.rightMargin: Theme.hairline
        visible: Library.scanning && !Library.scanDeferred
        height: visible ? scanStatus.implicitHeight + 2 * Theme.space3 : 0

        Rectangle {
            anchors { left: parent.left; right: parent.right; top: parent.top }
            height: Theme.hairline
            color: Theme.line
        }
        ScanStatus {
            id: scanStatus
            objectName: "sidebarScanStatus"
            anchors.left: parent.left
            anchors.leftMargin: Theme.space3
            anchors.verticalCenter: parent.verticalCenter
            availableWidth: scanArea.width - 2 * Theme.space3
        }
    }
}
