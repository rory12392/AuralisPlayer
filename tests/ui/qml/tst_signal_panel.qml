import QtQuick
import QtTest
import Auralis.Ui

// 正在播放面板的訊號路徑精簡版（S-11），以及面板與訊號頁的觀看者進出平衡（T-234）：在主視窗殼裡跑，
// SignalStatus 背後是假的 PlaybackService，內容由 signalProbe 設定。訊號頁本身在 tst_signal_page。
Item {
    id: root
    width: 1600
    height: 900

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
        playbarSource: "qrc:/qt/qml/Auralis/Ui/shell/Playbar.qml"
    }

    TestCase {
        name: "SignalPanel"
        when: windowShown

        function item(name) {
            const found = findChild(shell, name)
            verify(found !== null, name)
            return found
        }
        function openSignal() {
            verify(Navigator.open("signal"))
            tryVerify(() => findChild(shell, "signalPagePath") !== null)
        }

        function initTestCase() {
            nowPlayingProbe.registerLibraryPages()
            nowPlayingProbe.addFixture("panel", "panel/now-playing",
                                       "qrc:/qt/qml/Auralis/Ui/shell/NowPlayingPanel.qml", 10)
        }
        function init() {
            shell.visible = true
            signalProbe.reset()
            nowPlayingProbe.releaseTopTabs()
            nowPlayingProbe.addTopTab("settings", "設定", "qrc:/qt/qml/Auralis/Ui/shell/SettingsPage.qml", 30)
            nowPlayingProbe.addTopTab("signal", "訊號", "qrc:/qt/qml/Auralis/Ui/shell/SignalPage.qml", 10)
            fakePlayback.reset(3, 1)
            fakePlayback.setOutput("WASAPI 獨占", [], "")
            ShellState.panelOpen = true
            verify(Navigator.open("library"))
            item("sidePanel").currentIndex = UiRegistry.panels.findIndex(entry => entry.id === "panel/now-playing")
            shell.forceActiveFocus()
            waitForPolish(shell.Window.window)
        }
        function cleanupTestCase() {
            nowPlayingProbe.releaseTopTabs()
        }

        function test_viewers_balance() {
            // 面板在看
            tryVerify(() => signalProbe.updating())
            // 面板收合、沒有曲目
            ShellState.panelOpen = false
            tryVerify(() => !signalProbe.updating())
            ShellState.panelOpen = true
            tryVerify(() => signalProbe.updating())
            fakePlayback.reset(0, -1)
            tryVerify(() => !signalProbe.updating())
            fakePlayback.reset(3, 1)
            tryVerify(() => signalProbe.updating())
            // 換到訊號頁（面板收起）、再換到設定
            for (let i = 0; i < 3; ++i) {
                openSignal()
                verify(signalProbe.updating())
                verify(Navigator.open("settings"))
                tryVerify(() => !signalProbe.updating())
            }
            openSignal()
            shell.visible = false
            verify(!signalProbe.updating())
            shell.visible = true
            verify(signalProbe.updating())
            // 全螢幕
            nowPlayingProbe.addFixture("fullscreen", "test/signal-fullscreen", "FullscreenPageFixture.qml", 10)
            verify(Navigator.enterFullscreen())
            tryVerify(() => !signalProbe.updating())
            verify(Navigator.leaveFullscreen())
            tryVerify(() => signalProbe.updating())
            verify(Navigator.open("library"))
            tryVerify(() => signalProbe.updating())
            ShellState.panelOpen = false
            tryVerify(() => !signalProbe.updating())
        }

        function test_mini_in_panel() {
            const direct = { bypassed: true, rate: 44100, bits: 16 }
            const ends = { bypassed: false, rate: 44100, bits: 16 }
            signalProbe.set({
                state: SignalStatus.Playing, processors: ["等化器"], reasons: ["等化器"],
                path: { 0: ends, 1: direct, 3: direct, 4: direct, 5: ends,
                        2: { bypassed: false, rate: 44100, bits: 32, isFloat: true, detail: "等化器" } }
            })
            const mini = item("nowPlayingSignal")
            tryVerify(() => item("signalMiniNode2").color == Theme.ink)
            compare(item("signalMiniNode0").color, Theme.ink)
            compare(item("signalMiniNode1").color, Theme.transparent)
            compare(item("signalMiniNode5").color, Theme.ink)
            compare(item("signalMiniFormat").text, "96 kHz / 24 bit")
            // 在既有內容下面
            verify(mini.mapToItem(shell, 0, 0).y > item("nowPlayingTitle").mapToItem(shell, 0, 0).y)
            mini.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Return)
            compare(Navigator.currentPage, "signal")

            // 訊號頁沒有登記時只顯示、不能按
            nowPlayingProbe.releaseTopTabs()
            verify(Navigator.open("library"))
            tryVerify(() => !item("nowPlayingSignal").enabled)
        }
    }
}
