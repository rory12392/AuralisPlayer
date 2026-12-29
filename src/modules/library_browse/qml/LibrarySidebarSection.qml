pragma ComponentBehavior: Bound
import QtQuick
import Auralis.Ui
import Auralis.Lib

// 側欄的「音樂庫」區（畫面規格 S-21，AC-37-1）：標籤與四列「專輯」「藝人」「資料夾」「所有曲目」，
// 右邊是整個音樂庫的數量。和側欄頁 library 同一個 id 登記，所以核心不再畫那一頁自己的一列。
// 選取跟著目前的頁面，專輯詳細頁是「專輯」，其他頁（例：播放清單）四列都不選。
// 換頁一律用 Navigator.open 留下歷史，返回鍵與上排的「音樂」才回得到離開前的那一頁。
Item {
    id: section

    implicitHeight: column.implicitHeight

    // 四列之中目前是哪一頁；空字串＝都不是
    readonly property string currentTab: Navigator.currentPage === "library/album" ? "albums"
                                         : LibraryTabs.isLibraryPage(Navigator.currentPage) ? LibraryTabs.tab : ""

    // 還沒讀到（負數）時不顯示數字
    function countText(count) {
        return count < 0 ? "" : Number(count).toLocaleString(Qt.locale(), "f", 0)
    }

    // 目前就在音樂庫的這一頁（專輯詳細頁不算）
    function isShowing(tab) {
        return LibraryTabs.follow(Navigator.currentPage, Navigator.params) === tab
    }

    function open(tab) {
        if (isShowing(tab))
            return
        if (tab === "albums") {
            // 從專輯頁開的詳細頁：返回，回到原本的捲動位置
            if (Navigator.currentPage === "library/album" && Navigator.params.from === "albums"
                    && Navigator.canGoBack) {
                Navigator.back()
                if (isShowing(tab))
                    return
                // 中間去過別的地方（例：設定），上一頁不是專輯頁：改用開頁，捲動位置還留著
            } else {
                // 不是返回：很久以前記下的捲動位置不套用
                LibraryTabs.takeAlbumsScroll()
            }
        }
        Navigator.open("library", { tab: tab })
    }

    // 音樂庫頁不在畫面上時（例：在播放清單頁）也要跟著，返回時才知道當時是哪一頁
    function follow() {
        LibraryTabs.follow(Navigator.currentPage, Navigator.params)
    }

    Component.onCompleted: {
        section.follow()
        LibraryCounts.load()
    }

    Connections {
        target: Navigator
        function onCurrentChanged() {
            section.follow()
        }
    }

    // 掃描中數量跟著增加；掃描完成時 LibraryCounts 自己更新
    Timer {
        interval: 3000
        repeat: true
        running: Library.scanning && section.visible
        onTriggered: LibraryCounts.refresh()
    }

    Column {
        id: column
        width: parent.width

        Item {
            width: column.width
            height: Theme.rowHeightCompact

            Text {
                objectName: "librarySidebarLabel"
                anchors.left: parent.left
                anchors.leftMargin: Theme.space3
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("音樂庫")
                font: Theme.label
                color: Theme.inkMuted
            }
        }

        Repeater {
            model: [
                { tab: "albums", title: qsTr("專輯") },
                { tab: "artists", title: qsTr("藝人") },
                { tab: "folders", title: qsTr("資料夾") },
                { tab: "tracks", title: qsTr("所有曲目") }
            ]
            delegate: SidebarItem {
                id: row

                required property var modelData
                readonly property int total: {
                    switch (row.modelData.tab) {
                    case "albums": return LibraryCounts.albums
                    case "artists": return LibraryCounts.artists
                    case "folders": return Library.folders.length
                    }
                    // 啟動時核心已經數過曲目，不為了這個數字再讀一次
                    return LibraryCounts.tracks >= 0 ? LibraryCounts.tracks : Library.trackCount
                }

                objectName: "librarySidebar-" + row.modelData.tab
                width: column.width
                text: row.modelData.title
                count: section.countText(row.total)
                current: section.currentTab === row.modelData.tab
                onClicked: section.open(row.modelData.tab)
            }
        }
    }
}
