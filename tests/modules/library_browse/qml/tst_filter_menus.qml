import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lib

// 篩選列的四個選單打開時才建項目（T-244，AC-37-8）：切頁會重建篩選列，藝人有幾百位時
// 每次都先建好全部的項目很慢。打開之後項目齊全、鍵盤可以選，和之前一樣。
Item {
    id: root
    width: 1000
    height: 600

    // 選單打開過就留著項目，所以每一項測試用新的一條
    Component {
        id: barComponent
        LibraryFilterBar {
            width: root.width
        }
    }

    TestCase {
        name: "FilterMenus"
        when: windowShown

        function initTestCase() {
            LibrarySearch.loadOptions()
            tryVerify(() => LibrarySearch.optionsLoaded, 5000)
        }

        function cleanup() {
            LibrarySearch.clearFilters()
        }

        function test_items_are_created_on_open_data() {
            // 年份的寫法相同，但測試的音樂庫沒有年份選項
            return [
                { tag: "filterFormat", options: () => LibrarySearch.formatOptions.map(o => o) },
                { tag: "filterSampleRate", options: () => LibrarySearch.sampleRateOptions.map(o => o.text) },
                { tag: "filterArtist", options: () => LibrarySearch.artistOptions.map(o => o) }
            ]
        }

        function test_items_are_created_on_open(data) {
            const chip = findChild(createTemporaryObject(barComponent, root), data.tag)
            const wanted = data.options()
            verify(wanted.length > 0)
            compare(chip.menu.count, 0)
            // 開兩次：第二次不會重複加
            for (let round = 0; round < 2; ++round) {
                chip.forceActiveFocus()
                keyClick(Qt.Key_Return)
                tryVerify(() => chip.menu.opened)
                const titles = []
                for (let i = 0; i < chip.menu.count; ++i)
                    titles.push(chip.menu.itemAt(i).text)
                compare(titles, wanted)
                keyClick(Qt.Key_Escape)
                tryVerify(() => !chip.menu.visible)
                verify(chip.activeFocus)
            }
        }

        function test_choose_with_keyboard_on_first_open() {
            const chip = findChild(createTemporaryObject(barComponent, root), "filterArtist")
            chip.forceActiveFocus()
            keyClick(Qt.Key_Return)
            tryVerify(() => chip.menu.opened)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            tryCompare(LibrarySearch, "artist", LibrarySearch.artistOptions[0])
            tryVerify(() => !chip.menu.visible)
        }
    }
}
