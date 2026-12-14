import QtQuick
import Auralis.Ui
import Auralis.Lib

// 音樂庫頁（畫面規格 S-21，T-200，AC-10-7）：側欄只有這一頁（library，開頁參數 tab），
// 舊的頁面 id library/albums、library/artists、library/folders、library/tracks 是同一個檔的別名，
// 開到對應分頁（LibraryTabs.tabForPage）；沒帶 tab 時照上次的分頁（LIB/tab）。
// 上方是分頁列（LibraryTabBar），下面載入目前分頁的頁面（專輯、藝人、資料夾、所有曲目），
// 頁面工具列與狀態列文字照目前分頁的頁面。Ctrl+Tab／Ctrl+Shift+Tab 換下一個／上一個分頁（循環）；
// 搜尋中切到「所有曲目」以外的分頁時清除搜尋（搜尋框輸入時切到所有曲目是 LibrarySearchBox）。
Item {
    id: library
    objectName: "libraryPage"

    // 目前分頁的頁面；它的 toolbar、statusText、statusTextLeft 轉給主視窗（PageArea）
    readonly property var current: tabLoader.item
    property Component toolbar: library.current ? library.current.toolbar ?? null : null
    property string statusText: library.current ? library.current.statusText ?? "" : ""
    property string statusTextLeft: library.current ? library.current.statusTextLeft ?? "" : ""

    function choose(tab) {
        if (tab !== "tracks" && LibrarySearch.text.length > 0)
            LibrarySearch.text = ""
        LibraryTabs.tab = tab
    }

    // 開頁或換參數時（舊 id、tab 參數）切到對應分頁；離開這一頁時 tabForPage 回傳空字串，不動
    function followNavigator() {
        const tab = LibraryTabs.tabForPage(Navigator.currentPage, Navigator.params)
        if (tab.length > 0)
            library.choose(tab)
    }

    Component.onCompleted: library.followNavigator()

    Connections {
        target: Navigator
        function onCurrentChanged() {
            library.followNavigator()
        }
    }

    // 在音樂庫頁任何地方都能換分頁（焦點在搜尋框裡也算）；Ctrl+1／2／3 留給檢視方式
    Shortcut {
        sequences: ["Ctrl+Tab"]
        enabled: library.visible
        onActivated: library.choose(LibraryTabs.nextTab(1))
    }
    Shortcut {
        // Ctrl+Shift+Tab 送來的鍵是 Backtab
        sequences: ["Ctrl+Shift+Backtab", "Ctrl+Shift+Tab"]
        enabled: library.visible
        onActivated: library.choose(LibraryTabs.nextTab(-1))
    }

    LibraryTabBar {
        id: tabBar
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: Theme.filterBarHeight
        onChosen: tab => library.choose(tab)
    }

    Loader {
        id: tabLoader
        anchors { left: parent.left; right: parent.right; top: tabBar.bottom; bottom: parent.bottom }
        sourceComponent: LibraryTabs.tab === "artists" ? artistsTab
                         : LibraryTabs.tab === "folders" ? foldersTab
                         : LibraryTabs.tab === "tracks" ? tracksTab : albumsTab
    }

    Component {
        id: albumsTab
        AlbumsPage {}
    }
    Component {
        id: artistsTab
        ArtistsPage {}
    }
    Component {
        id: foldersTab
        FoldersPage {}
    }
    Component {
        id: tracksTab
        TracksPage {}
    }
}
