import QtQuick
import QtTest
import Auralis.Ui

// 側欄「音樂庫」的選取狀態（S-02 v1.4、S-21，T-202）：目前頁是音樂庫任何一個分頁時為選取狀態，
// 包含舊的頁面 id（library/albums 等，LIB 保留成別名）與專輯詳細頁 library/album；其他頁不選取。
// 音樂庫的頁面由 nowPlayingProbe.registerLibraryPages() 照 LIB 的方式登記（側欄一頁 library＋別名）。
Item {
    id: root
    width: 1600
    height: 900

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
    }

    TestCase {
        name: "Sidebar"
        when: windowShown

        // 側欄裡文字是 title 的 SidebarItem（有 current 屬性的那種）
        function sidebarItem(item, title) {
            if (item.current !== undefined && item.text === title)
                return item
            for (let i = 0; i < item.children.length; ++i) {
                const found = sidebarItem(item.children[i], title)
                if (found)
                    return found
            }
            return null
        }

        function initTestCase() {
            nowPlayingProbe.registerLibraryPages()
            tryVerify(() => sidebarItem(shell, "音樂庫") !== null, 5000, "側欄有「音樂庫」")
        }

        function test_library_selected_data() {
            return [
                {tag: "library", page: "library", params: {tab: "albums"}},
                {tag: "library/albums", page: "library/albums", params: {}},
                {tag: "library/artists", page: "library/artists", params: {artist: "測試藝人"}},
                {tag: "library/folders", page: "library/folders", params: {}},
                {tag: "library/tracks", page: "library/tracks", params: {}},
                {tag: "library/album", page: "library/album", params: {albumId: 7}}
            ]
        }

        // AC：四個舊 id 與專輯詳細頁時側欄「音樂庫」都是選取狀態
        function test_library_selected(data) {
            verify(Navigator.open(data.page, data.params))
            compare(Navigator.currentPage, data.page)
            const library = sidebarItem(shell, "音樂庫")
            verify(library !== null)
            tryVerify(() => library.current, 5000, data.page + " 時「音樂庫」是選取狀態")
            if (data.page === "library/album") {
                wait(200)
                grabImage(root).save(testTmpDir + "/t-202-sidebar-album.png")
            }
        }

        // 不是音樂庫的頁（前綴相同但不是 library/ 底下的也不算）不選取
        function test_other_page_not_selected() {
            verify(Navigator.open("settings"))
            const library = sidebarItem(shell, "音樂庫")
            tryVerify(() => !library.current)
        }
    }
}
