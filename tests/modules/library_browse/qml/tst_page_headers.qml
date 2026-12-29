import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lib

// T-236（US-37）：封面牆的方向鍵邊界、Home／End／PageUp／PageDown、按字母與注音鍵跳轉（AC-37-6），
// 藝人頁的頁首（AC-37-2）與狀態列不重複專輯數。
// 測試資料是 8 張「專輯 n」、藝人「藝人 n」：首字注音是ㄓ（5 鍵）與ㄧ（U 鍵）。
Item {
    id: root
    width: 1100
    height: 720

    // 沒被吃掉的按鍵會傳到這裡
    property var leaked: []
    Keys.onPressed: event => root.leaked.push(event.key)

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

    AlbumGrid {
        id: grid
        width: 1000
        height: 600
    }

    ArtistsPage {
        id: artistsPage
        width: 1000
        height: 600
        visible: false
    }

    TestCase {
        name: "AlbumGridKeys"
        when: windowShown

        function init() {
            LibrarySearch.clearFilters()
            LibraryAlbums.sort = "title"
            LibraryAlbums.load()
            tryVerify(() => LibraryAlbums.loaded && grid.count === 8, 5000)
            fakePlayback.reset(0, -1)
            grid.visible = true
            artistsPage.visible = false
            grid.width = 1000
            grid.height = 600
            grid.currentIndex = 0
            grid.forceActiveFocus()
            root.leaked = []
        }

        function press(key, expected) {
            keyClick(key)
            compare(grid.currentIndex, expected)
        }

        function test_arrows_at_edges() {
            compare(grid.columns, 5) // 兩列：5 張與 3 張
            press(Qt.Key_Left, 0)
            press(Qt.Key_Right, 1)
            press(Qt.Key_Up, 1) // 第一列往上：留在原地
            press(Qt.Key_Down, 6)
            press(Qt.Key_Down, 6) // 最後一列往下：留在原地
            press(Qt.Key_Up, 1)
            grid.currentIndex = 4
            press(Qt.Key_Right, 5) // 接到下一列
            press(Qt.Key_Left, 4) // 接回上一列
            press(Qt.Key_Down, 7) // 下一列不滿、沒有對齊的格子：最後一張
            press(Qt.Key_Right, 7)
        }

        function test_arrows_after_resize() {
            grid.width = 600
            compare(grid.columns, 3) // 三列：3、3、2
            grid.currentIndex = 2
            press(Qt.Key_Down, 5)
            press(Qt.Key_Down, 7)
            press(Qt.Key_Down, 7)
            press(Qt.Key_Up, 4)
        }

        function test_scrolls_into_view() {
            grid.width = 600
            grid.height = 300
            tryVerify(() => grid.contentHeight >= 3 * grid.cellHeight) // 等三列排好
            press(Qt.Key_End, 7)
            tryVerify(() => grid.currentItem.y >= grid.contentY
                            && grid.currentItem.y + grid.currentItem.height <= grid.contentY + grid.height + 1)
            press(Qt.Key_Home, 0)
            tryVerify(() => grid.currentItem.y >= grid.contentY) // GridView 捲動有動畫
        }

        function test_home_end_page() {
            grid.width = 600
            grid.height = grid.cellHeight + 20 // 一頁一列
            press(Qt.Key_PageDown, 3)
            press(Qt.Key_PageDown, 6)
            press(Qt.Key_PageDown, 7)
            press(Qt.Key_PageUp, 4)
            press(Qt.Key_Home, 0)
            press(Qt.Key_End, 7)
        }

        function test_jump() {
            // 專輯名排序：5（ㄓ）一張一張跳，到底從頭接
            for (let i = 1; i <= 8; ++i)
                press(Qt.Key_5, i % 8)
            // U（ㄧ）是藝人的首字：沒有符合的專輯，不動、也不往外傳
            press(Qt.Key_U, 0)
            press(Qt.Key_Q, 0)
            press(Qt.Key_Comma, 0)
            compare(root.leaked, [])
            // 依專輯藝人排序時比藝人
            LibraryAlbums.sort = "artist"
            grid.currentIndex = 0
            press(Qt.Key_U, 1)
            press(Qt.Key_5, 1)
        }

        function test_other_keys() {
            press(Qt.Key_5, 1)
            // 空白鍵留給主視窗的播放／暫停；帶 Ctrl、Alt 的照舊
            keyClick(Qt.Key_Space)
            keyClick(Qt.Key_5, Qt.AltModifier)
            keyClick(Qt.Key_5, Qt.ControlModifier)
            compare(grid.currentIndex, 1)
            verify(root.leaked.indexOf(Qt.Key_Space) >= 0)
            keyClick(Qt.Key_A, Qt.ControlModifier)
            compare(grid.selection.trackCount, 16)
        }

        function test_empty_library() {
            LibrarySearch.format = "沒有這種格式"
            compare(grid.count, 0)
            tryCompare(grid, "currentIndex", -1) // 清單變空後，下一次排版才換掉目前的位置
            keyClick(Qt.Key_5)
            keyClick(Qt.Key_End)
            keyClick(Qt.Key_PageDown)
            keyClick(Qt.Key_Down)
            compare(grid.currentIndex, -1)
            LibrarySearch.clearFilters()
        }
    }

    TestCase {
        name: "ArtistHeader"
        when: windowShown

        function init() {
            LibraryAlbums.view = "grid"
            LibraryAlbums.sort = "added"
            grid.visible = false
            artistsPage.visible = true
            tryVerify(() => LibraryArtists.loaded && LibraryArtists.artistCount === 8, 5000)
            fakePlayback.reset(0, -1)
            LibraryArtists.select(0)
        }

        function test_all_artists_has_no_header() {
            verify(!find(artistsPage, "artistHeader").visible)
            compare(find(artistsPage, "artistAlbumsLoader").y, 0)
            compare(artistsPage.statusText, "8 張專輯")
        }

        function test_header_and_actions() {
            const list = find(artistsPage, "artistList")
            list.forceActiveFocus()
            keyClick(Qt.Key_Down)
            const header = find(artistsPage, "artistHeader")
            verify(header.visible)
            compare(find(header, "artistTitle").text, "藝人 1")
            compare(find(header, "artistSummary").text, "1 張專輯　2 首　6:00")
            // 專輯數在頁首，狀態列不重複；專輯接在頁首下面
            compare(artistsPage.statusText, "")
            compare(find(artistsPage, "artistAlbumsLoader").y, header.height)

            keyClick(Qt.Key_Tab)
            verify(find(header, "artistPlay").activeFocus)
            keyClick(Qt.Key_Return)
            compare(fakePlayback.calls, ["playFrom 0"])
            compare(fakePlayback.paths, ["C:/t/1-1.flac", "C:/t/1-2.flac"])
            keyClick(Qt.Key_Tab)
            verify(find(header, "artistEnqueue").activeFocus)
            keyClick(Qt.Key_Return)
            compare(fakePlayback.calls, ["playFrom 0", "enqueueLast 2"])
            keyClick(Qt.Key_Tab)
            verify(find(artistsPage, "albumGrid").activeFocus)
        }
    }
}
