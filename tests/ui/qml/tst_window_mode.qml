import QtQuick
import QtTest
import Auralis.Ui

// 視窗模式（AC-24-1，T-162）：播放列的迷你播放器按鈕只有登記了才出現、Ctrl+M 切換（全螢幕中不作用）；
// 切到替代視窗時主視窗隱藏，切回時回到原本的位置、大小與最大化；替代視窗載不到、根物件不是 Window、
// 登記的模組停用、替代視窗被系統關閉時主視窗都回得來，前三種顯示通知；隱藏中記住的是主視窗原本的狀態。
// WindowMode 是核心真的那一份；windowModeProbe 模擬模組登記與停用。
Item {
    id: root
    width: 1440
    height: 900

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
        playbarSource: "qrc:/qt/qml/Auralis/Ui/shell/Playbar.qml"
    }

    // 主視窗的替身：和 src/app/Main.qml 一樣用 WindowStateKeeper 管視窗狀態與視窗模式
    Component {
        id: windowComponent
        Window {
            id: win
            property alias keeper: keeper
            minimumWidth: 320
            minimumHeight: 240
            WindowStateKeeper {
                id: keeper
                target: win
            }
        }
    }

    TestCase {
        name: "WindowMode"
        when: windowShown

        readonly property string notice: "迷你播放器暫時無法使用。"

        function button() {
            const found = findChild(shell, "miniPlayerButton")
            verify(found !== null, "miniPlayerButton")
            return found
        }

        function noticeText() {
            return Notifier.current.text === undefined ? "" : Notifier.current.text
        }

        function init() {
            windowModeProbe.registerWindow("")
            if (Notifier.current.id !== undefined)
                Notifier.dismiss(Notifier.current.id)
            ShellState.windowWidth = 640
            ShellState.windowHeight = 480
            ShellState.maximized = false
            // 前一個測試的替代視窗與主視窗替身搶走過啟用狀態；測試視窗不在前景時收不到按鍵與點擊
            root.Window.window.requestActivate()
            tryCompare(root.Window, "active", true)
            shell.forceActiveFocus()
        }

        function cleanup() {
            WindowMode.showMain()
            windowModeProbe.registerWindow("")
        }

        function open() {
            const win = createTemporaryObject(windowComponent, root)
            verify(win !== null)
            win.keeper.restore()
            tryCompare(win, "visibility", Window.Windowed)
            return win
        }

        function test_button_only_when_registered() {
            verify(!WindowMode.available)
            verify(!button().visible)
            windowModeProbe.registerWindow("AlternateWindowFixture.qml")
            verify(WindowMode.available)
            verify(button().visible)
            compare(button().text, "迷你播放器（Ctrl+M）")
            compare(button().iconName, "mini-player")
            // 按鈕剛出現：等 Row 排好位置再點
            waitForRendering(shell)
            mouseClick(button())
            verify(WindowMode.alternate)
            verify(WindowMode.showMain())
            verify(!WindowMode.alternate)
            // 960 寬照樣顯示，而且在播放列裡（音量右邊、不超出視窗）
            root.width = 960
            wait(50)
            verify(button().visible)
            const right = button().mapToItem(root, button().width, 0).x
            verify(right <= root.width, "按鈕超出視窗：" + right)
            root.width = 1440
        }

        function test_ctrl_m() {
            keyClick(Qt.Key_M, Qt.ControlModifier)
            verify(!WindowMode.alternate) // 沒有登記：不作用
            windowModeProbe.registerWindow("AlternateWindowFixture.qml")
            keyClick(Qt.Key_M, Qt.ControlModifier)
            verify(WindowMode.alternate)
        }

        function test_ctrl_m_ignored_in_fullscreen() {
            windowModeProbe.registerWindow("AlternateWindowFixture.qml")
            nowPlayingProbe.addFixture("fullscreen", "test/fullscreen", "FullscreenPageFixture.qml", 0)
            verify(Navigator.enterFullscreen())
            keyClick(Qt.Key_M, Qt.ControlModifier)
            verify(!WindowMode.alternate)
            verify(!WindowMode.showAlternate())
            verify(Navigator.leaveFullscreen())
        }

        function test_switch_hides_and_restores_geometry() {
            windowModeProbe.registerWindow("AlternateWindowFixture.qml")
            const win = open()
            win.x = 120
            win.y = 110
            win.width = 700
            win.height = 500
            verify(WindowMode.showAlternate())
            tryCompare(win, "visible", false)
            const mini = win.keeper.alternateWindow
            verify(mini !== null)
            tryCompare(mini, "visible", true)
            compare(mini.title, "替代視窗")
            // 隱藏中關程式：記住的是主視窗原本的狀態，下次啟動照舊開主視窗
            win.keeper.save()
            verify(!ShellState.maximized)
            compare(ShellState.windowWidth, 700)
            compare(ShellState.windowHeight, 500)
            compare(ShellState.windowX, 120)
            verify(WindowMode.showMain())
            tryCompare(win, "visible", true)
            tryCompare(mini, "visible", false)
            compare(win.visibility, Window.Windowed)
            compare(win.x, 120)
            compare(win.y, 110)
            compare(win.width, 700)
            compare(win.height, 500)
            // 再切一次用同一個替代視窗
            verify(WindowMode.showAlternate())
            compare(win.keeper.alternateWindow, mini)
            verify(WindowMode.showMain())
        }

        function test_switch_restores_maximized() {
            windowModeProbe.registerWindow("AlternateWindowFixture.qml")
            const win = open()
            win.showMaximized()
            tryCompare(win, "visibility", Window.Maximized)
            verify(WindowMode.showAlternate())
            tryCompare(win, "visible", false)
            win.keeper.save()
            verify(ShellState.maximized)
            verify(WindowMode.showMain())
            tryCompare(win, "visibility", Window.Maximized)
        }

        function test_bad_url_keeps_main_and_notifies() {
            windowModeProbe.registerWindow("NoSuchAlternateWindow.qml")
            const win = open()
            verify(!WindowMode.showAlternate())
            verify(!WindowMode.alternate)
            verify(win.visible)
            compare(win.keeper.alternateWindow, null)
            compare(noticeText(), notice)
        }

        function test_root_not_window_keeps_main_and_notifies() {
            windowModeProbe.registerWindow("LibraryPageFixture.qml")
            const win = open()
            verify(!WindowMode.showAlternate())
            verify(win.visible)
            compare(win.keeper.alternateWindow, null)
            compare(noticeText(), notice)
        }

        function test_module_stop_restores_main_and_notifies() {
            windowModeProbe.registerWindow("AlternateWindowFixture.qml")
            const win = open()
            verify(WindowMode.showAlternate())
            tryCompare(win, "visible", false)
            windowModeProbe.stopModule()
            verify(!WindowMode.available)
            verify(!WindowMode.alternate)
            tryCompare(win, "visible", true)
            compare(win.keeper.alternateWindow, null)
            compare(noticeText(), notice)
            verify(!button().visible)
        }

        function test_alternate_closed_by_system_returns_to_main() {
            windowModeProbe.registerWindow("AlternateWindowFixture.qml")
            const win = open()
            verify(WindowMode.showAlternate())
            const mini = win.keeper.alternateWindow
            tryCompare(mini, "visible", true)
            mini.close()
            verify(!WindowMode.alternate)
            tryCompare(win, "visible", true)
            compare(noticeText(), "")
        }
    }
}
