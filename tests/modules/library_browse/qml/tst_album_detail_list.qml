import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lib

// 專輯的詳細檢視只建看得到的曲目列（T-244，AC-37-8）：捲到專輯中間時建立的列數不隨專輯首數增加，
// 而且看得到的每一列都是對的曲目，雙擊與「正在播放」照舊，清單的總高度不變。
Item {
    id: root
    width: 1100
    height: 600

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

    // item 底下所有的曲目列（TrackRow）
    function trackRows(item, out) {
        if ("columnWidths" in item && "playing" in item)
            out.push(item)
        const kids = item.children
        for (let i = 0; i < kids.length; ++i)
            trackRows(kids[i], out)
        return out
    }

    AlbumsPage {
        id: page
        width: 1000
        height: 500
    }

    TestCase {
        name: "AlbumDetailList"
        when: windowShown

        function initTestCase() {
            LibraryAlbums.load()
            tryVerify(() => LibraryAlbums.loaded, 5000)
            const before = LibraryAlbums.total
            pageProbe.addAlbum(21, 40)
            pageProbe.addAlbum(22, 200)
            tryCompare(LibraryAlbums, "total", before + 2, 5000)
            LibraryAlbums.view = "detail"
        }

        function cleanupTestCase() {
            LibrarySearch.clearFilters()
            LibraryAlbums.view = "grid"
            const before = LibraryAlbums.total
            pageProbe.removeAlbum(21)
            pageProbe.removeAlbum(22)
            tryCompare(LibraryAlbums, "total", before - 2, 5000)
        }

        function init() {
            fakePlayback.reset(0, -1)
        }

        // 只留這一張專輯的詳細檢視
        function showOnly(id) {
            LibrarySearch.artist = "藝人 " + id
            compare(LibraryAlbums.count, 1)
            const list = find(page, "albumDetailList")
            verify(list)
            tryVerify(() => list.contentHeight > list.height)
            // 先選好目前這張：點擊才選的話，清單會自己捲去顯示它
            list.currentIndex = 0
            list.forceActiveFocus()
            list.contentY = list.originY
            return list
        }

        // 捲到第 row 首在畫面頂端附近
        function scrollTo(list, row) {
            list.contentY = list.originY + Theme.space4 + row * Theme.rowHeightCompact
        }

        function titlesInView(list) {
            const rows = root.trackRows(list, []).map(row => ({ row: row, y: row.mapToItem(list, 0, 0).y }))
            return rows.filter(entry => entry.y + entry.row.height > 0 && entry.y < list.height)
                       .sort((a, b) => a.y - b.y)
        }

        function test_created_rows_do_not_grow_with_album() {
            scrollTo(showOnly(21), 10)
            wait(0)
            const list = find(page, "albumDetailList")
            const small = root.trackRows(list, []).length
            verify(small > 0)
            scrollTo(showOnly(22), 100)
            wait(0)
            const large = root.trackRows(list, []).length
            verify(large <= small, "40 首的專輯建了 " + small + " 列，200 首的建了 " + large + " 列")
        }

        function test_rows_in_view_are_the_right_tracks() {
            const list = showOnly(22)
            compare(list.contentHeight, 200 * Theme.rowHeightCompact + 2 * Theme.space4 + Theme.hairline)
            // 往下、跳很遠、往回、到底
            for (const first of [0, 3, 120, 60, 187]) {
                scrollTo(list, first)
                const shown = titlesInView(list)
                verify(shown.length >= Math.floor(list.height / Theme.rowHeightCompact), "第 " + first + " 首起")
                for (let i = 0; i < shown.length; ++i) {
                    compare(shown[i].row.title, "曲目 22-" + (first + i + 1))
                    compare(shown[i].row.album, String(first + i + 1))
                    if (i > 0)
                        compare(shown[i].y - shown[i - 1].y, Theme.rowHeightCompact)
                }
            }
        }

        function test_double_click_plays_from_that_track() {
            const list = showOnly(22)
            scrollTo(list, 100)
            const entry = titlesInView(list)[5]
            compare(entry.row.title, "曲目 22-106")
            mouseDoubleClickSequence(entry.row, entry.row.width / 2, entry.row.height / 2)
            compare(fakePlayback.calls, ["playFrom 105"])
            compare(fakePlayback.paths.length, 200)
        }

        function test_right_click_is_that_track_only() {
            const list = showOnly(22)
            scrollTo(list, 100)
            const row = titlesInView(list)[5].row
            // 在游標位置開的選單在 offscreen 平台不會開，這裡看它最後收到的內容（T-245，P-233）
            const menu = list.actions.menu
            menu.payloadJson = ""
            mouseClick(row, row.width / 2, row.height / 2, Qt.RightButton)
            menu.close()
            compare(list.currentIndex, 0)
            const tracks = TrackDragCodec.decode(menu.payloadJson).tracks
            compare(tracks.length, 1)
            compare(tracks[0].path, "C:/t/22-106.flac")
            compare(menu.trackCount, 1)
        }

        // 封面上的右鍵照舊是整張專輯（T-245）
        function test_right_click_on_cover_is_whole_album() {
            const list = showOnly(22)
            const menu = list.actions.menu
            menu.payloadJson = ""
            mouseClick(list, Theme.space6 + list.coverSize / 2, Theme.space4 + list.coverSize / 2, Qt.RightButton)
            menu.close()
            compare(TrackDragCodec.decode(menu.payloadJson).tracks.length, 200)
            compare(menu.trackCount, 200)
        }

        // 掃描後曲目變少：列跟著變少，最後一列是最後一首
        function test_tracks_removed_while_shown() {
            const list = showOnly(22)
            scrollTo(list, 187)
            pageProbe.removeAlbum(22)
            pageProbe.addAlbum(22, 30)
            tryCompare(list, "contentHeight", 30 * Theme.rowHeightCompact + 2 * Theme.space4 + Theme.hairline, 5000)
            list.positionViewAtEnd()
            const shown = titlesInView(list)
            verify(shown.length > 0)
            shown.reverse().forEach((entry, i) => compare(entry.row.title, "曲目 22-" + (30 - i)))
            pageProbe.removeAlbum(22)
            pageProbe.addAlbum(22, 200)
            tryCompare(list, "contentHeight", 200 * Theme.rowHeightCompact + 2 * Theme.space4 + Theme.hairline, 5000)
        }
    }
}
