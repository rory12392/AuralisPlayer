import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lib

// 音樂庫與專輯詳細頁整頁換掉時的去向（T-205，AC-10-7）：和主視窗一樣由 Loader 依
// Navigator.currentSource 載入，換頁時舊頁被拆、新頁重新建立。用鍵盤走
// 「藝人分頁 → 專輯詳細 → 按專輯」「前往藝人 → 改選 → 切分頁來回」。
Item {
    id: root
    width: 1100
    height: 460

    function find(item, name) {
        if (!item)
            return null
        if (item.objectName === name)
            return item
        const kids = item.children
        for (let i = 0; i < kids.length; ++i) {
            const found = find(kids[i], name)
            if (found)
                return found
        }
        return null
    }

    LibrarySidebarSection {
        id: sidebar
        width: Theme.sidebarWidth
        height: implicitHeight
    }

    Loader {
        id: pageLoader
        anchors { left: sidebar.right; right: parent.right; top: parent.top; bottom: parent.bottom }
        source: Navigator.currentSource
    }

    TestCase {
        name: "LibraryReload"
        when: windowShown

        function initTestCase() {
            pageProbe.addLibraryPages()
            pageProbe.addRealAlbumPage()
        }

        function page(name) {
            tryVerify(() => root.find(pageLoader, name) !== null, 5000, name)
            return root.find(pageLoader, name)
        }

        // 詳細頁：Tab 到側欄選取的那一列（「專輯」），按空白鍵
        function pressAlbumsByKeyboard() {
            const albums = root.find(sidebar, "librarySidebar-albums")
            verify(albums.current)
            for (let i = 0; i < 12 && !albums.activeFocus; ++i)
                keyClick(Qt.Key_Tab)
            verify(albums.activeFocus)
            keyClick(Qt.Key_Space)
        }

        function test_artists_detail_albums() {
            verify(Navigator.open("library", { tab: "artists" }))
            const list = page("artistList")
            tryVerify(() => LibraryArtists.loaded && list.count > 2, 5000)
            list.forceActiveFocus()
            keyClick(Qt.Key_Down)
            // 右邊先是頁首的「播放」「加到佇列最後」（T-236），再來是專輯
            for (let i = 0; i < 3; ++i)
                keyClick(Qt.Key_Tab)
            verify(page("albumGrid").activeFocus)
            keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Return)
            tryCompare(Navigator, "currentPage", "library/album")
            page("libraryAlbumPage")
            pressAlbumsByKeyboard()
            tryCompare(Navigator, "currentPage", "library")
            compare(LibraryTabs.tab, "albums")
            page("albumGrid")
        }

        // 上一頁的 tab 參數是更早的分頁：重新建立的音樂庫頁會先開那個分頁，
        // 之後仍然要換回專輯分頁，捲動位置也不能在途中用掉
        function test_albums_detail_albums() {
            verify(Navigator.open("library", { tab: "folders" }))
            page("libraryFoldersPage")
            keyClick(Qt.Key_Backtab, Qt.ControlModifier | Qt.ShiftModifier)
            keyClick(Qt.Key_Backtab, Qt.ControlModifier | Qt.ShiftModifier)
            compare(LibraryTabs.tab, "albums")
            const grid = page("albumGrid")
            tryVerify(() => grid.contentHeight > grid.height + 40, 5000)
            grid.contentY = 40
            page("libraryAlbumsPage").openAlbum(0)
            page("libraryAlbumPage")
            pressAlbumsByKeyboard()
            compare(Navigator.currentPage, "library")
            compare(LibraryTabs.tab, "albums")
            tryCompare(page("albumGrid"), "contentY", 40)
        }

        function test_goto_artist_reselect() {
            verify(Navigator.open("library", { tab: "artists", artist: "藝人 3", request: 301 }))
            const list = page("artistList")
            tryCompare(LibraryArtists, "selectedArtist", "藝人 3")
            list.forceActiveFocus()
            keyClick(Qt.Key_Down)
            compare(LibraryArtists.selectedArtist, "藝人 4")
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            page("libraryFoldersPage")
            keyClick(Qt.Key_Backtab, Qt.ControlModifier | Qt.ShiftModifier)
            page("artistList")
            compare(LibraryArtists.selectedArtist, "藝人 4")
            page("libraryArtistsPage").openAlbum(0)
            page("libraryAlbumPage")
            verify(Navigator.back())
            page("artistList")
            compare(LibraryArtists.selectedArtist, "藝人 4")
        }
    }
}
