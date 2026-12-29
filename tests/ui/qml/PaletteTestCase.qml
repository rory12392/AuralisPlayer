import QtQuick
import QtTest
import Auralis.Ui

// 指令面板兩個測試檔（tst_command_palette、tst_command_palette_use）共用的準備與小工具。
// bench 是測試檔的根（決定視窗大小），shell 是真的主視窗殼；結果與指令是假的模組（paletteProbe）。
TestCase {
    required property Item bench
    required property Item shell

    when: windowShown

    function item(name) {
        const found = findChild(shell, name)
        verify(found !== null, name)
        return found
    }
    function focused() {
        return shell.Window.activeFocusItem
    }
    function inPalette(name) {
        const found = findChild(item("commandPalette").contentItem, name)
        verify(found !== null, name)
        return found
    }
    function field() {
        return inPalette("paletteField")
    }
    function rowItem(index) {
        return inPalette("paletteRow-" + index)
    }
    function type(text) {
        field().text = text
        tryVerify(() => PaletteModel.currentIndex >= 0 || PaletteModel.emptyText.length > 0)
    }
    // 開著、焦點在輸入框、文字是 text
    function verifyOpen(text) {
        verify(PaletteModel.opened && item("commandPalette").visible, "面板沒有打開")
        verify(field().activeFocus, "焦點不在輸入框")
        compare(field().text, text)
        compare(field().cursorPosition, text.length)
    }
    function verifyClosed(after) {
        verify(!PaletteModel.opened && !item("commandPalette").visible, "面板開著：" + (after || "") + "「" + PaletteModel.text + "」")
    }
    function rectOf(target) {
        const at = target.mapToItem(bench, 0, 0)
        return Qt.rect(at.x, at.y, target.width, target.height)
    }

    function initTestCase() {
        nowPlayingProbe.registerLibraryPages()
        nowPlayingProbe.addTopTab("settings", "設定", "qrc:/qt/qml/Auralis/Ui/shell/SettingsPage.qml", 30)
        nowPlayingProbe.addFixture("fullscreen", "test/palette-fullscreen", "ToolbarPageFixture.qml", 960)
    }
    function init() {
        bench.width = 1600
        bench.height = 900
        PaletteModel.close()
        Output.panelOpen = false
        paletteProbe.reset()
        paletteProbe.install()
        fakeOutputs.reset()
        fakePlayback.reset(3, 1)
        verify(Navigator.open("library", {tab: "artists"}))
        shell.forceActiveFocus()
        waitForPolish(shell.Window.window)
    }
    function cleanup() {
        PaletteModel.close()
        ThemeController.mode = "system"
    }
}
