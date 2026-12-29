import QtQuick
import QtTest
import Auralis.Ui

// 指令面板（S-23，AC-37-3，T-240）的打開與關閉，在真的主視窗殼裡：三種開啟方式、直接打字的第一個字
// 不漏不重複、不該開的情況（輸入框、頁面用掉的鍵、對話框、浮層、全螢幕）、關閉後的焦點、滑鼠、版面不超出視窗。
// 打開以後的操作在 tst_command_palette_use.qml。
Item {
    id: root
    width: 1600
    height: 900

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
        playbarSource: "qrc:/qt/qml/Auralis/Ui/shell/Playbar.qml"

        // 頁面裡的輸入框，以及像封面牆一樣吃掉字母的元件
        TextField {
            id: pageField
            z: 1
            x: 400
            y: 300
            width: 200
        }
        Item {
            id: jumper
            property string typed
            Keys.onPressed: event => {
                // onPressed 的 accepted 預設是 false：用掉的鍵要自己標，和封面牆一樣
                event.accepted = event.text.length > 0 && event.key !== Qt.Key_Space
                if (event.accepted)
                    typed += event.text
            }
        }
        Button {
            id: pageButton
            z: 1
            x: 400
            y: 400
            text: "頁面的按鈕"
        }
    }

    Dialog {
        id: dialog
        parent: shell
        title: "確認"
        variant: "confirm"
    }

    PaletteTestCase {
        name: "CommandPalette"
        bench: root
        shell: shell

        function test_open_data() {
            return [
                {tag: "Ctrl+K", act: () => keyClick(Qt.Key_K, Qt.ControlModifier)},
                {tag: "Ctrl+F", act: () => keySequence(StandardKey.Find)},
                {tag: "入口按鈕（滑鼠）", act: () => mouseClick(item("paletteButton"))},
                {tag: "入口按鈕（Enter）", act: () => keyClick(Qt.Key_Return), from: "paletteButton"},
                {tag: "入口按鈕（空白鍵）", act: () => keyClick(Qt.Key_Space), from: "paletteButton"}
            ]
        }
        // 每種方式都打開同一個面板，關閉後焦點回到開啟前的元件；再開一次也一樣
        function test_open(data) {
            for (let i = 0; i < 2; ++i) {
                const from = data.from ? item(data.from) : pageButton
                from.forceActiveFocus(Qt.TabFocusReason)
                data.act()
                verifyOpen("")
                verify(rowItem(0).header && rowItem(0).title === "常用指令")
                keyClick(Qt.Key_Escape)
                verifyClosed()
                compare(focused(), from)
            }
            compare(fakePlayback.calls.length, 0)
        }

        function test_typing_opens_data() {
            return [
                {tag: "殼", from: () => shell}, {tag: "按鈕", from: () => pageButton},
                {tag: "側欄", from: () => item("sidebarPage-library")}
            ]
        }
        // 直接打字：第一個字帶進輸入框，接著很快打的字也不漏、不重複
        function test_typing_opens(data) {
            data.from().forceActiveFocus(Qt.TabFocusReason)
            keyClick("a")
            verifyOpen("a")
            keyClick("b")
            keyClick("7")
            verifyOpen("ab7")
            keyClick(Qt.Key_Escape)
            verifyClosed()
            compare(focused(), data.from())
            // 大寫（Shift）也算打字
            keyClick("Q", Qt.ShiftModifier)
            compare(field().text.toLowerCase(), "q")
        }

        function test_typing_does_not_open() {
            // 空白鍵是播放／暫停；Enter、方向鍵、Delete、帶 Ctrl 或 Alt 的都不算
            keyClick(Qt.Key_Space)
            verifyClosed("空白鍵")
            compare(fakePlayback.calls.length, 1)
            for (const key of [Qt.Key_Return, Qt.Key_Down, Qt.Key_Delete, Qt.Key_Backspace, Qt.Key_Escape, Qt.Key_F5]) {
                keyClick(key)
                verifyClosed("按鍵 0x" + key.toString(16))
            }
            keyClick(Qt.Key_J, Qt.ControlModifier)
            verifyClosed("Ctrl+J")
            keyClick(Qt.Key_J, Qt.AltModifier)
            verifyClosed("Alt+J")
            // 輸入框
            pageField.text = ""
            pageField.input.forceActiveFocus()
            keyClick("a")
            verifyClosed("輸入框")
            compare(pageField.text, "a")
            // 元件自己用掉的字（封面牆的跳轉）
            jumper.typed = ""
            jumper.forceActiveFocus()
            keyClick("b")
            verifyClosed("自己用掉的字")
            compare(jumper.typed, "b")
        }

        function test_not_open_over_dialog_and_popover() {
            dialog.open()
            tryVerify(() => dialog.opened)
            keyClick("a")
            keyClick(Qt.Key_K, Qt.ControlModifier)
            verifyClosed("對話框")
            dialog.close()
            tryVerify(() => !dialog.visible)
            // 輸出面板：數字鍵是它自己的
            keyClick(Qt.Key_O, Qt.ControlModifier)
            tryVerify(() => Output.panelOpen && Output.devices.length === 3)
            keyClick("a")
            keyClick("2")
            verifyClosed("輸出面板")
            compare(fakeOutputs.selected().join(), "ex2")
        }

        function test_not_open_in_fullscreen() {
            verify(Navigator.open("test/palette-fullscreen"))
            verify(shell.fullscreen)
            keyClick("a")
            keyClick(Qt.Key_K, Qt.ControlModifier)
            keySequence(StandardKey.Find)
            verifyClosed("全螢幕")
            verify(Navigator.back())
        }

        function test_mouse() {
            pageButton.forceActiveFocus()
            keyClick(Qt.Key_K, Qt.ControlModifier)
            type("目 7")
            tryCompare(PaletteModel, "currentTitle", "曲目 7")
            waitForPolish(shell.Window.window)
            paletteProbe.takeLog()
            mouseClick(rowItem(0)) // 小標沒有作用
            verify(PaletteModel.opened)
            mouseClick(rowItem(1))
            compare(paletteProbe.takeLog(), "play tracks/7")
            verifyClosed()
            // 點面板外面＝關閉，下面的按鈕不會被按到
            keyClick(Qt.Key_K, Qt.ControlModifier)
            verifyOpen("")
            mouseClick(root, 20, root.height - 20)
            verifyClosed()
            verify(pageButton.activeFocus)
            compare(fakePlayback.calls.length, 0)
        }

        function test_layout_data() {
            return [{tag: "1600", w: 1600, h: 900}, {tag: "960", w: 960, h: 640}]
        }
        function test_layout(data) {
            root.width = data.w
            root.height = data.h
            keyClick("1")
            tryCompare(PaletteModel, "currentTitle", "曲目 1")
            waitForPolish(shell.Window.window)
            const panel = item("commandPalette")
            compare(panel.width, 680)
            compare(panel.y, 120)
            verify(Math.abs(panel.x - (data.w - panel.width) / 2) <= 1)
            verify(panel.y + panel.height <= data.h - 1, "超出視窗：" + (panel.y + panel.height))
            // 主視窗內容變淡，面板的框是 ink
            compare(panel.background.border.color, Theme.ink)
            // 入口的寬度和原本的搜尋框一樣，不壓到輸出按鈕
            const button = rectOf(item("paletteButton"))
            verify(button.width > 0 && button.width <= Theme.panelWidth - Theme.space12)
            verify(button.x + button.width <= rectOf(item("outputButton")).x)
            // 結果變少時面板跟著變矮
            const tall = panel.height
            type("目 30")
            tryVerify(() => panel.height < tall)
        }
    }
}
