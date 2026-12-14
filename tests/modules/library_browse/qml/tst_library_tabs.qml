import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lib

// 音樂庫分頁列（S-21，T-200，AC-10-7）：分頁切換與 LIB/tab（LibraryTabs.tab）、四個舊頁面 id 開到對應分頁、
// library/artists 的 {artist} 參數、搜尋時切到「所有曲目」與 Esc 回原分頁、搜尋中切分頁清除搜尋、
// Ctrl+Tab／Ctrl+Shift+Tab 循環、專輯詳細頁的分頁列（「專輯」＝返回）與專輯分頁的捲動位置。
// 檔名排在 tst_detail_page 之後：專輯詳細頁已換成真的頁面。
Item {
    id: root
    width: 1100
    height: 760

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

    Button { id: start; text: "起點" }

    LibrarySearchBox {
        id: searchBox
        x: 120
        width: 400
    }

    LibraryPage {
        id: library
        y: 60
        width: 1000
        // 矮一點，專輯封面牆才捲得動（捲動位置的測試）
        height: 380
    }

    AlbumPage {
        id: albumPage
        y: 460
        width: 1000
        height: 300
        visible: false
    }

    TestCase {
        name: "LibraryTabs"
        when: windowShown

        function initTestCase() {
            pageProbe.addLibraryPages()
            pageProbe.addRealAlbumPage()
        }

        function init() {
            fakePlayback.reset(0, -1)
            find(searchBox, "librarySearchField").text = ""
            LibrarySearch.text = ""
            LibraryAlbums.view = "grid"
            LibraryTabs.tab = "albums"
            verify(Navigator.open("library"))
            tryVerify(() => LibraryAlbums.loaded, 5000)
            start.forceActiveFocus()
        }

        function tabBar() {
            return find(library, "libraryTabs")
        }

        function test_tab_bar() {
            const bar = tabBar()
            verify(bar)
            compare(bar.model.length, 4)
            compare(bar.model[0].text, "專輯")
            compare(bar.model[3].text, "所有曲目")
            compare(bar.currentIndex, 0)
            verify(find(library, "libraryAlbumsPage"))
            compare(find(library, "libraryTabBar").height, Theme.filterBarHeight)
            // 頁面的工具列與狀態列文字照目前分頁
            compare(library.statusText, "8 張專輯")
            verify(library.toolbar !== null)

            // 鍵盤：Tab 經過搜尋框後進分頁列（在篩選列之前），右鍵切到「藝人」
            for (let i = 0; i < 4 && !bar.activeFocusItemInside(); ++i)
                keyClick(Qt.Key_Tab)
            verify(bar.activeFocusItemInside())
            keyClick(Qt.Key_Right)
            compare(LibraryTabs.tab, "artists")
            compare(bar.currentIndex, 1)
            tryVerify(() => find(library, "libraryArtistsPage") !== null)
            verify(find(library, "libraryAlbumsPage") === null)
            keyClick(Qt.Key_Right)
            compare(LibraryTabs.tab, "folders")
            tryVerify(() => find(library, "libraryFoldersPage") !== null)
        }

        function test_aliases() {
            verify(Navigator.open("library/folders"))
            compare(LibraryTabs.tab, "folders")
            verify(Navigator.open("library/tracks"))
            compare(LibraryTabs.tab, "tracks")
            tryVerify(() => find(library, "libraryTracksPage") !== null)
            verify(Navigator.open("library/albums"))
            compare(LibraryTabs.tab, "albums")
            verify(Navigator.open("library", { tab: "folders" }))
            compare(LibraryTabs.tab, "folders")
            compare(tabBar().currentIndex, 2)
            // 沒帶 tab：照上次的分頁
            verify(Navigator.open("library/album", { albumId: 1 }))
            verify(Navigator.open("library"))
            compare(LibraryTabs.tab, "folders")
        }

        function test_artist_param() {
            tryVerify(() => LibraryArtists.loaded, 5000)
            verify(Navigator.open("library/artists", { artist: "藝人 3" }))
            compare(LibraryTabs.tab, "artists")
            tryCompare(LibraryArtists, "selectedArtist", "藝人 3")
            // 右鍵「前往藝人」用 library 的 tab 參數，一樣選中
            verify(Navigator.open("library", { tab: "artists", artist: "藝人 5" }))
            tryCompare(LibraryArtists, "selectedArtist", "藝人 5")
        }

        function test_search() {
            LibraryTabs.tab = "folders"
            const field = find(searchBox, "librarySearchField")
            field.text = "曲目"
            compare(LibraryTabs.tab, "tracks")
            compare(Navigator.currentPage, "library") // 在音樂庫頁裡切分頁，不開新頁
            compare(LibrarySearch.text, "曲目")
            field.text = "曲目 1"
            compare(LibraryTabs.tab, "tracks")
            // Esc（清除）回到搜尋前的分頁
            field.text = ""
            compare(LibrarySearch.text, "")
            compare(LibraryTabs.tab, "folders")

            // 從「所有曲目」開始搜尋：清除後留在所有曲目
            LibraryTabs.tab = "tracks"
            field.text = "曲目"
            field.text = ""
            compare(LibraryTabs.tab, "tracks")
        }

        function test_switch_tab_clears_search() {
            LibraryTabs.tab = "artists"
            const field = find(searchBox, "librarySearchField")
            field.text = "曲目"
            compare(LibraryTabs.tab, "tracks")
            // 搜尋中切到別的分頁：清除搜尋
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            compare(LibraryTabs.tab, "albums")
            compare(LibrarySearch.text, "")
            compare(field.text, "")
            // 之後再搜尋、清除：回到「專輯」，不是更早的「藝人」
            field.text = "曲目"
            field.text = ""
            compare(LibraryTabs.tab, "albums")
        }

        function test_ctrl_tab() {
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            compare(LibraryTabs.tab, "artists")
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            compare(LibraryTabs.tab, "tracks")
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            compare(LibraryTabs.tab, "albums") // 循環
            keyClick(Qt.Key_Backtab, Qt.ControlModifier | Qt.ShiftModifier)
            compare(LibraryTabs.tab, "tracks")
            keyClick(Qt.Key_Backtab, Qt.ControlModifier | Qt.ShiftModifier)
            compare(LibraryTabs.tab, "folders")
            // 焦點在搜尋框裡也能切
            find(searchBox, "librarySearchField").forceActiveFocus()
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            compare(LibraryTabs.tab, "tracks")
            // Ctrl+Tab 不移動焦點
            verify(find(searchBox, "librarySearchField").activeFocus)
        }

        function test_album_detail_tab_bar() {
            albumPage.visible = true
            verify(Navigator.open("library/album", { albumId: 2 }))
            const bar = find(albumPage, "libraryTabs")
            verify(bar)
            verify(bar.visible)
            compare(bar.currentIndex, 0)
            // 按「專輯」等於返回
            bar.choose(0)
            compare(Navigator.currentPage, "library")
            compare(LibraryTabs.tab, "albums")
            // 按別的分頁：開音樂庫的那個分頁
            verify(Navigator.open("library/album", { albumId: 2 }))
            bar.choose(3)
            compare(Navigator.currentPage, "library")
            compare(LibraryTabs.tab, "tracks")
            albumPage.visible = false
        }

        function test_albums_scroll_restored() {
            const grid = find(library, "albumGrid")
            verify(grid)
            tryVerify(() => grid.contentHeight > grid.height + 40, 5000)
            grid.contentY = 40
            const albums = find(library, "libraryAlbumsPage")
            albums.openAlbum(0)
            compare(Navigator.currentPage, "library/album")
            // 返回：專輯分頁重新建立（主視窗裡是整頁重新載入），捲到原本的位置
            LibraryTabs.tab = "folders"
            Navigator.back()
            compare(LibraryTabs.tab, "folders") // 返回到沒帶 tab 的 library：照上次的分頁
            LibraryTabs.tab = "albums"
            const again = find(library, "albumGrid")
            verify(again !== grid)
            tryCompare(again, "contentY", 40)
        }
    }
}
