import QtQuick
import QtTest
import Auralis.Ui

// 指令面板（S-23，AC-37-3，T-240）打開以後的操作，在真的主視窗殼裡：三種動作、上下鍵與 Tab、Esc 兩層、
// 輸入法組字、沒有結果與模組停用、核心指令。打開與關閉在 tst_command_palette.qml。
Item {
    id: root
    width: 1600
    height: 900

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
        playbarSource: "qrc:/qt/qml/Auralis/Ui/shell/Playbar.qml"

        Button {
            id: pageButton
            z: 1
            x: 400
            y: 400
            text: "頁面的按鈕"
        }
    }

    PaletteTestCase {
        name: "CommandPaletteUse"
        bench: root
        shell: shell

        function test_actions_data() {
            return [
                {tag: "Enter", modifiers: Qt.NoModifier, log: "play tracks/7"},
                {tag: "Shift+Enter", modifiers: Qt.ShiftModifier, log: "next tracks/7"},
                {tag: "Ctrl+Enter", modifiers: Qt.ControlModifier, log: "queue tracks/7"}
            ]
        }
        function test_actions(data) {
            pageButton.forceActiveFocus()
            keyClick(Qt.Key_K, Qt.ControlModifier)
            type("目 7")
            tryCompare(PaletteModel, "currentTitle", "曲目 7")
            paletteProbe.takeLog()
            keyClick(Qt.Key_Return, data.modifiers)
            compare(paletteProbe.takeLog(), data.log)
            verifyClosed()
            verify(pageButton.activeFocus)
        }

        // 上下鍵跨組；Tab 與上下鍵都到得了「顯示全部結果」；選取列捲得進來
        function test_keyboard_navigation() {
            root.height = 640
            root.width = 960
            keyClick("1")
            tryCompare(PaletteModel, "currentTitle", "曲目 1")
            const titles = []
            for (let i = 0; i < 12; ++i) {
                titles.push(PaletteModel.currentTitle)
                wait(0)
                const row = rectOf(rowItem(PaletteModel.currentIndex))
                const list = rectOf(inPalette("paletteList"))
                verify(rowItem(PaletteModel.currentIndex).selected)
                verify(row.y >= list.y - 1 && row.y + row.height <= list.y + list.height + 1, "選取列看不到：" + PaletteModel.currentTitle)
                keyClick(Qt.Key_Down)
            }
            compare(titles.slice(0, 7).join(), "曲目 1,曲目 10,曲目 11,曲目 12,曲目 13,專輯 1,在所有曲目顯示全部結果")
            compare(titles[11], "在所有曲目顯示全部結果")
            keyClick(Qt.Key_Backtab, Qt.ShiftModifier)
            compare(PaletteModel.currentTitle, "曲目 1")
            keyClick(Qt.Key_Tab)
            compare(PaletteModel.currentKind, PaletteModel.ShowAll)
            verify(field().activeFocus)
            paletteProbe.takeLog()
            keyClick(Qt.Key_Return)
            compare(paletteProbe.takeLog(), "all 1")
            verifyClosed()
        }

        function test_two_levels() {
            keyClick(Qt.Key_K, Qt.ControlModifier)
            type("清單")
            tryCompare(PaletteModel, "currentTitle", "測試清單…")
            keyClick(Qt.Key_Return)
            verifyOpen("")
            compare(inPalette("paletteLevel").text, "測試清單…")
            compare(rowItem(1).title, "乙")
            keyClick(Qt.Key_Escape)
            verifyOpen("清單")
            compare(PaletteModel.currentTitle, "測試清單…")
            keyClick(Qt.Key_Return)
            keyClick(Qt.Key_Down)
            paletteProbe.takeLog()
            keyClick(Qt.Key_Return)
            compare(paletteProbe.takeLog(), "choose b")
            verifyClosed()
        }

        // 組字中（注音）的 Enter、上下鍵、Esc 是輸入法的
        function test_composing_keys_stay_with_input_method() {
            keyClick(Qt.Key_K, Qt.ControlModifier)
            type("曲")
            // 等第一次查詢送出並回來，之後的紀錄才只和組字有關
            tryCompare(PaletteModel, "currentKind", PaletteModel.Result)
            const before = PaletteModel.currentIndex
            paletteProbe.takeLog()
            paletteProbe.compose(field(), "ㄇㄨ")
            compare(field().preeditText, "ㄇㄨ")
            for (const key of [Qt.Key_Down, Qt.Key_Up, Qt.Key_Return, Qt.Key_Tab, Qt.Key_Escape])
                keyClick(key)
            verify(PaletteModel.opened)
            compare(PaletteModel.currentIndex, before)
            compare(paletteProbe.takeLog(), "")
            verify(field().activeFocus)
            // 選好字之後才查詢，按鍵回到面板
            paletteProbe.commit(field(), "目")
            compare(field().text, "曲目")
            compare(PaletteModel.text, "曲目")
            let log = ""
            tryVerify(() => {
                log += paletteProbe.takeLog()
                return log === "search 曲目"
            })
            keyClick(Qt.Key_Down)
            compare(PaletteModel.currentTitle, "曲目 2")
        }

        function test_no_results_and_module_disabled() {
            keyClick(Qt.Key_K, Qt.ControlModifier)
            type("zzzz")
            const empty = inPalette("paletteEmpty")
            tryCompare(empty, "text", "找不到「zzzz」")
            verify(empty.visible)
            keyClick(Qt.Key_Return)
            verify(PaletteModel.opened)
            // 模組停用：只有核心的指令
            paletteProbe.remove()
            type("外觀")
            tryCompare(PaletteModel, "currentTitle", "外觀：深色")
            compare(rowItem(0).title, "指令")
        }

        // T-243：面板開著時裝置才列舉完，「輸出裝置…」右邊補上目前的裝置，選取的列不變
        function test_output_device_arrives_while_open() {
            paletteProbe.remove()
            fakeOutputs.setNoDevices()
            Output.refreshDevices()
            tryCompare(Output, "deviceName", "")
            keyClick(Qt.Key_K, Qt.ControlModifier)
            verifyOpen("")
            compare(rowItem(1).title, "輸出裝置…")
            compare(rowItem(1).detail, "")
            keyClick(Qt.Key_Down)
            const selected = PaletteModel.currentTitle
            fakeOutputs.reset()
            Output.refreshDevices()
            tryCompare(Output, "deviceName", "Spring 3")
            compare(rowItem(1).detail, "Spring 3")
            compare(PaletteModel.currentTitle, selected)
        }

        // 核心的指令在畫面上真的有作用；設定分區的名稱和設定頁每一區的標題相同
        function test_core_commands() {
            paletteProbe.remove()
            keyClick(Qt.Key_K, Qt.ControlModifier)
            type("輸出裝置")
            tryCompare(PaletteModel, "currentTitle", "輸出裝置…")
            keyClick(Qt.Key_Return)
            tryVerify(() => findChild(item("commandPalette").contentItem, "paletteRow-1") !== null)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            verifyClosed()
            compare(fakeOutputs.selected().join(), "ex2")

            keyClick(Qt.Key_K, Qt.ControlModifier)
            type("淺色")
            tryCompare(PaletteModel, "currentTitle", "外觀：淺色")
            keyClick(Qt.Key_Return)
            compare(ThemeController.mode, "paper")

            // 從側欄打開（換頁後側欄收起）：焦點不能留在看不見的元件上
            item("sidebarPage-library").forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_K, Qt.ControlModifier)
            type("設定：播放")
            tryCompare(PaletteModel, "currentTitle", "開啟設定：播放")
            keyClick(Qt.Key_Return)
            compare(Navigator.currentPage, "settings")
            const page = item("pageArea").item
            compare(page.currentSection, "playback")
            verify(focused().visible, "焦點在看不見的元件上")
            keyClick("a")
            verifyOpen("a")
            PaletteModel.close()
            for (const id of ["library", "output", "playback", "plugins", "appearance", "about"]) {
                verify(Navigator.open("settings", {section: id}))
                const title = page.sections.find(s => s.id === id).title
                verify(sectionTitles(page).indexOf(id + "=" + title) >= 0, "分區標題不一樣：" + title)
            }
        }
        // 設定頁裡每一區自己寫的「id=標題」
        function sectionTitles(at) {
            let found = at.sectionId !== undefined && at.title !== undefined ? [at.sectionId + "=" + at.title] : []
            for (const child of at.children)
                found = found.concat(sectionTitles(child))
            return found
        }
    }
}
