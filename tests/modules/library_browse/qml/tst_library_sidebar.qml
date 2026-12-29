import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lib

// 側欄「音樂庫」的四列（T-232，AC-37-1、AC-37-9），在真的主視窗殼裡：選取跟著頁面（舊 id、專輯詳細頁、
// 播放清單頁）；按一列與 Ctrl+Tab 換頁都留歷史、返回一頁一頁退；數量是總數，不受篩選與搜尋影響，
// 音樂庫改變後更新；切到「設定」再按「音樂」回到離開前那一頁；從指令面板開搜尋結果、清掉搜尋字（T-240）；專輯詳細頁按「專輯」。
Item {
    id: root
    width: 1200
    height: 640

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
    }

    TestCase {
        name: "LibrarySidebar"
        when: windowShown

        readonly property var tabs: ["albums", "artists", "folders", "tracks"]
        readonly property var pages: ({ albums: "libraryAlbumsPage", artists: "libraryArtistsPage",
                                        folders: "libraryFoldersPage", tracks: "libraryTracksPage" })

        function initTestCase() {
            pageProbe.addLibraryPages()
            pageProbe.addRealAlbumPage()
            pageProbe.addShellPages(Qt.resolvedUrl("OtherPageFixture.qml"))
        }

        function init() {
            fakePlayback.reset(0, -1)
            LibrarySearch.text = ""
            LibrarySearch.clearFilters()
            LibraryAlbums.view = "grid"
            openTab("albums")
            tryVerify(() => LibraryAlbums.loaded, 5000)
            shell.forceActiveFocus()
        }

        function row(tab) {
            const found = findChild(shell, "librarySidebar-" + tab)
            verify(found !== null, "側欄有 " + tab)
            return found
        }

        function press(tab) {
            mouseClick(row(tab))
        }

        function openTab(tab) {
            verify(Navigator.open("library", { tab: tab }))
            verifyShown(tab)
        }

        // 選取的那幾列
        function selected() {
            return tabs.filter(tab => row(tab).current).join(" ")
        }

        // 內容區是這一頁，側欄選的也是它
        function verifyShown(tab) {
            tryVerify(() => findChild(shell, pages[tab]) !== null, 5000, tab)
            compare(LibraryTabs.tab, tab)
            compare(selected(), tab)
        }

        // 指令面板的「在所有曲目顯示全部結果」（T-240，取代上排的搜尋框）：打開、打字、Tab、Enter
        function searchAll(text) {
            keyClick(Qt.Key_F, Qt.ControlModifier)
            const field = shell.Window.activeFocusItem
            compare(field.objectName, "paletteField")
            field.text = text
            tryVerify(() => PaletteModel.countText.length > 0 && PaletteModel.currentKind === PaletteModel.Result, 5000)
            keyClick(Qt.Key_Tab)
            compare(PaletteModel.currentKind, PaletteModel.ShowAll)
            keyClick(Qt.Key_Return)
            verify(!PaletteModel.opened)
            compare(LibrarySearch.text, text)
        }

        function searchChip() {
            return findChild(shell, "filterSearch")
        }

        function test_rows() {
            compare(tabs.map(tab => row(tab).text).join(" "), "專輯 藝人 資料夾 所有曲目")
            compare(findChild(shell, "librarySidebarLabel").text, "音樂庫")
            // 由區塊代替「音樂庫」那一列；內容區沒有分頁列，篩選列緊接在頁面工具列下面
            verify(findChild(shell, "sidebarPage-library") === null)
            verify(findChild(shell, "libraryTabBar") === null)
            waitForPolish(shell.Window.window)
            compare(findChild(shell, "libraryAlbumsPage").mapToItem(findChild(shell, "pageArea"), 0, 0).y, 0)
        }

        function test_selection_follows_page_data() {
            return [
                { tag: "library", page: "library", params: { tab: "folders" }, selected: "folders" },
                { tag: "library/albums", page: "library/albums", params: {}, selected: "albums" },
                { tag: "library/artists", page: "library/artists", params: { artist: "藝人 3" }, selected: "artists" },
                { tag: "library/folders", page: "library/folders", params: {}, selected: "folders" },
                { tag: "library/tracks", page: "library/tracks", params: {}, selected: "tracks" },
                { tag: "library/album", page: "library/album", params: { albumId: 2 }, selected: "albums" },
                { tag: "playlist", page: "playlist", params: { id: 1 }, selected: "" }
            ]
        }
        function test_selection_follows_page(data) {
            // 從所有曲目過去：不是剛好停在上一頁的選取
            openTab("tracks")
            verify(Navigator.open(data.page, data.params))
            compare(selected(), data.selected)
        }

        function test_press_and_back() {
            press("artists")
            compare(Navigator.currentPage, "library")
            compare(Navigator.params.tab, "artists")
            verifyShown("artists")
            press("artists") // 已經在這一頁：不重複記歷史
            row("tracks").forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Space)
            verifyShown("tracks")
            verify(Navigator.back())
            verifyShown("artists")
            verify(Navigator.back())
            verifyShown("albums")
        }

        // 啟動時開的 library 沒帶 tab：換頁之後一路返回，也要回到當時的那一頁
        function test_back_to_page_without_tab() {
            openTab("folders")
            verify(Navigator.open("library"))
            verifyShown("folders")
            press("artists")
            verify(Navigator.open("playlist", { id: 1 }))
            press("tracks")
            verify(Navigator.back())
            compare(Navigator.currentPage, "playlist")
            verify(Navigator.back())
            verifyShown("artists")
            verify(Navigator.back())
            compare(Navigator.params.tab, undefined)
            verifyShown("folders")
        }

        function test_ctrl_tab_and_back() {
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            verifyShown("artists")
            keyClick(Qt.Key_Backtab, Qt.ControlModifier | Qt.ShiftModifier)
            verifyShown("albums")
            keyClick(Qt.Key_Backtab, Qt.ControlModifier | Qt.ShiftModifier)
            verifyShown("tracks")
            verify(Navigator.back())
            verifyShown("albums")
            verify(Navigator.back())
            verifyShown("artists")
        }

        function counts() {
            return tabs.map(tab => row(tab).count).join(" ")
        }

        function test_counts_are_totals() {
            compare(counts(), "8 8 0 16") // 測試的資料夾清單另外接，見下面
            LibrarySearch.format = "WAV"
            tryCompare(LibraryAlbums, "count", 1)
            compare(counts(), "8 8 0 16")
            LibrarySearch.clearFilters()
            LibrarySearch.text = "找不到的字"
            tryVerify(() => !LibrarySearch.busy)
            compare(counts(), "8 8 0 16")
        }

        function test_counts_follow_library() {
            // 掃描完成後多了一張專輯（1,000 首，千分位）
            pageProbe.addAlbum(9, 1000)
            tryVerify(() => counts() === "9 9 0 1,016", 5000)
            pageProbe.removeAlbum(9)
            tryVerify(() => counts() === "8 8 0 16", 5000)
            // 增減音樂資料夾
            const folder = pageProbe.makeFolder("t-232-folder")
            verify(Library.addFolder(folder))
            tryCompare(row("folders"), "count", "1")
            tryVerify(() => !Library.scanning, 10000)
            pageProbe.removeFolder(folder)
            tryCompare(row("folders"), "count", "0", 10000)
        }

        // T-231 留下的限制：帶 tab 開音樂庫、換到別頁，切到設定再按「音樂」，要回到離開前那一頁
        function test_music_tab_returns_to_last_page() {
            openTab("folders")
            keyClick(Qt.Key_Tab, Qt.ControlModifier)
            verifyShown("tracks")
            mouseClick(findChild(shell, "topTab-settings"))
            compare(Navigator.currentPage, "settings")
            mouseClick(findChild(shell, "topTab-music"))
            compare(Navigator.currentPage, "library")
            verifyShown("tracks")

            press("artists")
            mouseClick(findChild(shell, "topTab-settings"))
            mouseClick(findChild(shell, "topTab-music"))
            verifyShown("artists")
        }

        // 搜尋結果也是一頁：去設定、開別頁再回來還在；清除後留在所有曲目，返回（Alt+←）是搜尋前那一頁
        function test_search_page() {
            openTab("folders")
            searchAll("曲目")
            verifyShown("tracks")
            verify(Navigator.open("library/album", { albumId: 2 }))
            verify(Navigator.back())
            verifyShown("tracks")
            compare(LibrarySearch.text, "曲目")
            mouseClick(findChild(shell, "topTab-settings"))
            mouseClick(findChild(shell, "topTab-music"))
            verifyShown("tracks")
            compare(LibrarySearch.text, "曲目")
            searchChip().cleared()
            compare(LibrarySearch.text, "")
            verifyShown("tracks")

            // 從播放清單頁開始搜尋：返回是播放清單頁；資料夾頁也一樣
            verify(Navigator.open("playlist", { id: 1 }))
            searchAll("曲目")
            verifyShown("tracks")
            searchChip().cleared()
            verifyShown("tracks")
            verify(Navigator.back())
            compare(Navigator.currentPage, "playlist")
            openTab("folders")
            searchAll("曲目")
            verify(Navigator.back())
            verifyShown("folders")
            compare(LibrarySearch.text, "")

            // 搜尋中按別的頁：清除搜尋
            openTab("folders")
            searchAll("曲目")
            press("artists")
            verifyShown("artists")
            compare(LibrarySearch.text, "")
        }

        // 所有曲目有搜尋字時，篩選列最前面寫著它，按下、Enter、Delete 都清得掉（T-240）
        function test_search_chip_data() {
            return [
                { tag: "滑鼠", clear: chip => mouseClick(chip) },
                { tag: "Enter", clear: chip => { chip.forceActiveFocus(Qt.TabFocusReason); keyClick(Qt.Key_Return) } },
                { tag: "Delete", clear: chip => { chip.forceActiveFocus(Qt.TabFocusReason); keyClick(Qt.Key_Delete) } }
            ]
        }
        function test_search_chip(data) {
            openTab("tracks")
            const chip = searchChip()
            verify(!chip.visible)
            searchAll("曲目 1")
            verify(chip.visible)
            compare(chip.text, "搜尋 曲目 1")
            LibrarySearch.format = "FLAC" // 只清搜尋字，篩選留著
            waitForPolish(shell.Window.window)
            data.clear(chip)
            compare(LibrarySearch.text, "")
            compare(LibrarySearch.format, "FLAC")
            verify(!chip.visible)
            if (data.tag !== "滑鼠")
                verify(findChild(shell, "filterFormat").activeFocus)
            // 很長的搜尋字截斷，後面的篩選還看得到
            LibrarySearch.text = "很長的搜尋字".repeat(10)
            verify(chip.text.length < 32 && chip.text.endsWith("…"))
        }

        // 封面牆有焦點時字母、數字是跳轉，不打開指令面板（沒有符合的也一樣）；焦點離開後打字才打開（T-240）
        function test_wall_keeps_letters() {
            const grid = findChild(shell, "albumGrid")
            verify(grid !== null)
            tryCompare(grid, "count", 8)
            grid.forceActiveFocus(Qt.TabFocusReason)
            grid.currentIndex = 0
            keyClick("5") // ㄓ：「專輯 n」
            verify(!PaletteModel.opened)
            compare(grid.currentIndex, 1)
            keyClick("q")
            verify(!PaletteModel.opened)
            compare(grid.currentIndex, 1)
            shell.forceActiveFocus()
            keyClick("q")
            verify(PaletteModel.opened)
            compare(PaletteModel.text, "q")
            PaletteModel.close()
        }

        function scrollAndOpenAlbum() {
            const grid = findChild(shell, "albumGrid")
            tryVerify(() => grid.contentHeight > grid.height + 40, 5000)
            grid.contentY = 40
            findChild(shell, "libraryAlbumsPage").openAlbum(0)
            compare(Navigator.currentPage, "library/album")
            tryVerify(() => findChild(shell, "libraryAlbumPage") !== null)
        }

        // 專輯詳細頁按「專輯」（T-205）：中間去過設定也回到專輯頁與原本的捲動位置
        function test_detail_albums_after_settings() {
            root.height = 420 // 矮一點封面牆才捲得動
            scrollAndOpenAlbum()
            mouseClick(findChild(shell, "topTab-settings"))
            mouseClick(findChild(shell, "topTab-music"))
            compare(Navigator.currentPage, "library/album")
            press("albums")
            compare(Navigator.currentPage, "library")
            verifyShown("albums")
            tryVerify(() => findChild(shell, "albumGrid") !== null && findChild(shell, "albumGrid").contentY === 40)
            root.height = 640
        }

        // 從播放清單頁按「專輯」是開新的一頁，不套用很久以前記下的捲動位置
        function test_albums_from_other_page_starts_at_top() {
            root.height = 420
            scrollAndOpenAlbum()
            verify(Navigator.open("playlist", { id: 1 }))
            press("albums")
            verifyShown("albums")
            const grid = findChild(shell, "albumGrid")
            tryVerify(() => grid.contentHeight > grid.height + 40, 5000)
            wait(50) // 捲回是版面排完之後才做
            verify(grid.contentY <= grid.originY)
            root.height = 640
        }
    }
}
