import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lib

// 第一次掃描、音樂庫還是空的（T-243，AC-37-9）：專輯、藝人、資料夾、所有曲目頁的空狀態說正在掃描，
// 不請人加入資料夾；掃描完還是沒有時照原本的。掃描是真的（空的資料夾），音樂庫的內容是記憶體裡的。
Item {
    id: root
    width: 1000
    height: 600

    AlbumsPage { id: albumsPage; anchors.fill: parent }
    ArtistsPage { id: artistsPage; anchors.fill: parent }
    FoldersPage { id: foldersPage; anchors.fill: parent }
    TracksPage { id: tracksPage; anchors.fill: parent }

    TestCase {
        name: "ScanningEmpty"
        when: windowShown

        readonly property var pages: [
            { page: albumsPage, name: "albumsEmpty", title: "音樂庫裡還沒有專輯" },
            { page: artistsPage, name: "artistsEmpty", title: "音樂庫裡還沒有藝人" },
            { page: foldersPage, name: "foldersEmpty", title: "音樂庫裡還沒有資料夾" },
            { page: tracksPage, name: "libraryTracksEmpty", title: "音樂庫裡還沒有曲目" }
        ]

        function initTestCase() {
            pageProbe.setNoFolders(true)
            for (let id = 1; id <= 8; ++id)
                pageProbe.removeAlbum(id)
            LibraryFolders.reload()
            LibrarySearch.refresh()
        }
        // 其他測試檔用同一份音樂庫
        function cleanupTestCase() {
            pageProbe.setNoFolders(false)
            for (let id = 1; id <= 8; ++id)
                pageProbe.addAlbum(id, 2)
        }

        function test_empty_while_scanning() {
            const folder = pageProbe.makeFolder("t-243-scan")
            for (const entry of pages) {
                entry.item = findChild(entry.page, entry.name)
                tryVerify(() => entry.item.visible, 5000, entry.name)
                compare(entry.item.title, entry.title)
                compare(entry.item.actionText, "加入音樂資料夾")
            }
            // 加入後馬上是掃描中；結束的通知要等事件迴圈，這裡一定還沒到
            verify(Library.addFolder(folder))
            verify(Library.scanning)
            for (const entry of pages) {
                compare(entry.item.title, "正在掃描音樂庫", entry.name)
                compare(entry.item.actionText, "", entry.name)
                verify(entry.item.visible, entry.name)
            }
            tryVerify(() => !Library.scanning, 10000)
            for (const entry of pages) {
                compare(entry.item.title, entry.title)
                compare(entry.item.actionText, "加入音樂資料夾")
            }
            pageProbe.removeFolder(folder)
        }
    }
}
