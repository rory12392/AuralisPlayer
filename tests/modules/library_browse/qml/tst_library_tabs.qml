import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lib

// 音樂庫的四個分頁（S-21，T-200，AC-10-7；T-232 起由側欄的四列切換）：分頁切換與 LIB/tab（LibraryTabs.tab）、
// 四個舊頁面 id 開到對應分頁、library/artists 的 {artist} 參數、從指令面板開搜尋結果時切到「所有曲目」、
// 搜尋中切分頁清除搜尋、Ctrl+Tab／Ctrl+Shift+Tab 循環、專輯詳細頁時按側欄（「專輯」＝返回）與專輯分頁的捲動位置。
// 在真的主視窗殼裡的行為是 tst_library_sidebar。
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

    TextField {
        id: input
        x: 120
        width: 400
    }

    LibrarySidebarSection {
        id: sidebar
        y: 60
        width: 200
        height: implicitHeight
    }

    LibraryPage {
        id: library
        x: 200
        y: 60
        width: 900
        // 矮一點，專輯封面牆才捲得動（捲動位置的測試）
        height: 380
    }

    AlbumPage {
        id: albumPage
        x: 200
        y: 460
        width: 900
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
            LibrarySearch.text = ""
            LibraryAlbums.view = "grid"
            // 先開頁再設：開頁可能還原成上一個測試離開時的分頁（LibraryTabs.follow）
            verify(Navigator.open("library"))
            LibraryTabs.tab = "albums"
            tryVerify(() => LibraryAlbums.loaded, 5000)
            start.forceActiveFocus()
        }

        function row(tab) {
            return find(sidebar, "librarySidebar-" + tab)
        }

        function test_rows() {
            compare(row("albums").text, "專輯")
            compare(row("tracks").text, "所有曲目")
            verify(row("albums").current)
            verify(find(library, "libraryAlbumsPage"))
            // 頁面的工具列與狀態列文字照目前分頁；專輯頁的專輯數只在篩選列（T-236）
            compare(library.statusText, "")
            verify(library.toolbar !== null)

            // 鍵盤：Tab 經過輸入框後進側欄（在篩選列之前），下一站是「藝人」，空白鍵切過去
            for (let i = 0; i < 4 && !row("albums").activeFocus; ++i)
                keyClick(Qt.Key_Tab)
            verify(row("albums").activeFocus)
            keyClick(Qt.Key_Tab)
            keyClick(Qt.Key_Space)
            compare(LibraryTabs.tab, "artists")
            verify(row("artists").current)
            verify(!row("albums").current)
            tryVerify(() => find(library, "libraryArtistsPage") !== null)
            verify(find(library, "libraryAlbumsPage") === null)
            keyClick(Qt.Key_Tab)
            keyClick(Qt.Key_Space)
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
            verify(row("folders").current)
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

        // 指令面板的「在所有曲目顯示全部結果」（T-240，取代上排的搜尋框）；這裡沒有主視窗殼，直接用模型
        function searchAll(text) {
            PaletteModel.open(text)
            tryVerify(() => PaletteModel.currentKind === PaletteModel.Result, 5000)
            PaletteModel.moveToShowAll()
            compare(PaletteModel.currentKind, PaletteModel.ShowAll)
            PaletteModel.activate()
            compare(LibrarySearch.text, text)
        }

        function test_search() {
            verify(Navigator.open("library", { tab: "folders" }))
            searchAll("曲目")
            compare(LibraryTabs.tab, "tracks")
            compare(Navigator.currentPage, "library")
            searchAll("曲目 1")
            compare(LibraryTabs.tab, "tracks")
            // 清除後留在所有曲目
            LibrarySearch.text = ""
            compare(LibraryTabs.tab, "tracks")
        }

        function test_switch_tab_clears_search() {
            LibraryTabs.tab = "artists"
            searchAll("曲目")
            compare(LibraryTabs.tab, "tracks")
            // 搜尋中切到別的分頁：清除搜尋
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            compare(LibraryTabs.tab, "albums")
            compare(LibrarySearch.text, "")
            // 之後再搜尋，返回：回到「專輯」，不是更早的「藝人」
            searchAll("曲目")
            compare(LibraryTabs.tab, "tracks")
            verify(Navigator.back())
            compare(LibraryTabs.tab, "albums")
            compare(LibrarySearch.text, "")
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
            // 焦點在輸入框裡也能切
            input.input.forceActiveFocus()
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            compare(LibraryTabs.tab, "tracks")
            // Ctrl+Tab 不移動焦點
            verify(input.input.activeFocus)
        }

        function test_album_detail_rows() {
            albumPage.visible = true
            verify(Navigator.open("library/album", { albumId: 2 }))
            verify(row("albums").current)
            mouseClick(row("albums"))
            compare(Navigator.currentPage, "library")
            compare(LibraryTabs.tab, "albums")
            // 按別的分頁：開音樂庫的那個分頁
            verify(Navigator.open("library/album", { albumId: 2 }))
            mouseClick(row("tracks"))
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
            tryVerify(() => find(library, "libraryFoldersPage") !== null)
            Navigator.back()
            compare(LibraryTabs.tab, "albums") // 返回到沒帶 tab 的 library：離開時的分頁（T-232）
            const again = find(library, "albumGrid")
            verify(again !== grid)
            tryCompare(again, "contentY", 40)
        }

        // T-205：詳細頁的「專輯」只有從專輯分頁開的才返回，其他入口開專輯分頁（不捲到很久以前的位置）
        function chooseAlbumsInDetail() {
            compare(Navigator.currentPage, "library/album")
            mouseClick(row("albums"))
        }

        // 專輯分頁捲到 40 再開第一張專輯
        function openFromAlbumsTab() {
            const grid = find(library, "albumGrid")
            tryVerify(() => grid.contentHeight > grid.height + 40, 5000)
            grid.contentY = 40
            find(library, "libraryAlbumsPage").openAlbum(0)
            compare(Navigator.currentPage, "library/album")
        }

        function test_detail_albums_from_albums_tab() {
            // 目前這一頁的參數還是「資料夾」，之後才切到專輯分頁：返回後仍然要是專輯分頁
            verify(Navigator.open("library", { tab: "folders" }))
            LibraryTabs.tab = "albums"
            openFromAlbumsTab()
            chooseAlbumsInDetail()
            compare(Navigator.currentPage, "library")
            compare(Navigator.params.tab, "folders") // 是返回，不是開新的一頁
            compare(LibraryTabs.tab, "albums")
            tryCompare(find(library, "albumGrid"), "contentY", 40)
        }

        function test_detail_albums_from_artists_tab() {
            openFromAlbumsTab() // 記下捲動位置，之後沒有返回
            verify(Navigator.open("library", { tab: "artists" }))
            tryVerify(() => find(library, "libraryArtistsPage") !== null && LibraryArtists.count > 0)
            find(library, "libraryArtistsPage").openAlbum(0)
            chooseAlbumsInDetail()
            compare(Navigator.currentPage, "library")
            compare(LibraryTabs.tab, "albums")
            const grid = find(library, "albumGrid")
            tryVerify(() => grid.contentHeight > grid.height + 40, 5000)
            wait(50) // 捲回是版面排完之後才做
            verify(grid.contentY <= grid.originY) // 在頂端（封面牆上方有留白，是負值）
        }

        function test_detail_albums_from_other_page() {
            // 正在播放面板、播放清單右鍵「前往專輯」：只帶 albumId，上一頁不是專輯分頁
            verify(Navigator.open("library/tracks"))
            verify(Navigator.open("library/album", { albumId: 3 }))
            chooseAlbumsInDetail()
            compare(Navigator.currentPage, "library")
            compare(LibraryTabs.tab, "albums")
        }

        function goToArtist(name, request) {
            verify(Navigator.open("library", { tab: "artists", artist: name, request: request }))
            tryVerify(() => find(library, "libraryArtistsPage") !== null)
        }

        // T-205：「前往藝人 X」後改選 Y，切分頁或進專輯詳細頁再回來都留在 Y
        function test_artist_request_applied_once() {
            tryVerify(() => LibraryArtists.loaded, 5000)
            goToArtist("藝人 3", 101)
            tryCompare(LibraryArtists, "selectedArtist", "藝人 3")
            LibraryArtists.selectArtist("藝人 5")
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            compare(LibraryTabs.tab, "folders")
            keyClick(Qt.Key_Backtab, Qt.ControlModifier | Qt.ShiftModifier)
            compare(LibraryTabs.tab, "artists")
            tryVerify(() => find(library, "libraryArtistsPage") !== null)
            compare(LibraryArtists.selectedArtist, "藝人 5")

            find(library, "libraryArtistsPage").openAlbum(0)
            compare(Navigator.currentPage, "library/album")
            verify(Navigator.back())
            compare(LibraryTabs.tab, "artists")
            compare(LibraryArtists.selectedArtist, "藝人 5")
        }

        // 改選之後再按一次「前往藝人 X」（參數只差 request）：要再選回 X，也要換回藝人分頁
        function test_artist_request_again() {
            tryVerify(() => LibraryArtists.loaded, 5000)
            goToArtist("藝人 3", 201)
            LibraryArtists.selectArtist("藝人 5")
            goToArtist("藝人 3", 202)
            compare(LibraryArtists.selectedArtist, "藝人 3")
            LibraryArtists.selectArtist("藝人 5")
            LibraryTabs.tab = "folders"
            goToArtist("藝人 3", 203)
            compare(LibraryTabs.tab, "artists")
            compare(LibraryArtists.selectedArtist, "藝人 3")
            // 藝人和 request 一起換：選新的藝人
            goToArtist("藝人 6", 204)
            compare(LibraryArtists.selectedArtist, "藝人 6")
        }
    }
}
