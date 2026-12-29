import QtQuick
import QtTest
import Auralis.Ui

// DSD 重新調變時的畫面（US-31 AC-31-2，T-257）：輸出按鈕、輸出面板、設定頁「輸出」、正在播放面板與訊號頁
// 寫的來源、中間、送出三個速率一致；直通與轉 PCM 照舊。公開版的外掛做不到重新調變，播放狀態是假的
// （signalProbe.playDsd）。設定頁升頻段在音訊處理模組的 tst_remodulate。
Rectangle {
    id: root
    width: 1600
    height: 900
    color: Theme.bg

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
        playbarSource: "qrc:/qt/qml/Auralis/Ui/shell/Playbar.qml"
    }

    TestCase {
        name: "Remodulate"
        when: windowShown

        readonly property string change: "DSD64 → PCM 352.8 kHz → DSD256（重新調變）"

        function item(name) {
            const found = findChild(shell, name)
            verify(found !== null, name)
            return found
        }
        function open(id, params) {
            verify(Navigator.open("library", {n: Date.now() + Math.random()}))
            verify(Navigator.open(id, params ?? {}))
            waitForPolish(shell.Window.window)
        }
        function openSignal() {
            open("signal")
            tryVerify(() => findChild(shell, "signalPagePath") !== null)
        }
        function values() { return [0, 1, 2, 3, 4].map(i => item("signalNodeValue" + i).text) }
        function rates() { return [0, 1, 2, 3, 4].map(i => item("signalRate" + i).text) }
        function statusValue(row) {
            return findChild(findChild(item("settingsStatusColumn"), "statusRow" + row), "statusValue").text
        }
        // 元件裡看得到的文字都沒有被截斷
        function verifyNotTruncated(parent, what) {
            for (const child of Array.from(parent.children)) {
                if (!child.visible)
                    continue
                verify(child.truncated !== true, what + "：" + child.text)
                verifyNotTruncated(child, what)
            }
        }

        function initTestCase() {
            nowPlayingProbe.registerLibraryPages()
            nowPlayingProbe.addFixture("panel", "panel/now-playing",
                                       "qrc:/qt/qml/Auralis/Ui/shell/NowPlayingPanel.qml", 10)
            nowPlayingProbe.addTopTab("signal", "訊號", "qrc:/qt/qml/Auralis/Ui/shell/SignalPage.qml", 10)
            nowPlayingProbe.addTopTab("settings", "設定", "qrc:/qt/qml/Auralis/Ui/shell/SettingsPage.qml", 30)
        }
        function init() {
            root.width = 1600
            root.height = 900
            Output.panelOpen = false
            fakeOutputs.reset()
            signalProbe.reset()
            fakePlayback.reset(3, 0)
            fakePlayback.play()
            ShellState.panelOpen = true
            verify(Navigator.open("library", {n: Date.now() + Math.random()}))
            item("sidePanel").currentIndex = UiRegistry.panels.findIndex(entry => entry.id === "panel/now-playing")
        }
        function cleanupTestCase() {
            Output.panelOpen = false
            signalProbe.reset()
            nowPlayingProbe.releaseTopTabs()
        }

        // sent 是送到 DAC 的寫法，device 是訊號路徑最後一段（裝置實際開的格式）
        function test_rates_data() {
            return [{ tag: "remodulatedDop", sent: "DSD256（DoP）" },
                    { tag: "remodulatedNative", sent: "DSD256（原生）" }]
        }
        function test_rates(data) {
            signalProbe.playDsd(data.tag, ["等化器"])
            // 輸出按鈕與正在播放面板
            compare(item("outputFormatText").text, data.sent)
            verify(item("outputFormatText").parent.parent.parent.Accessible.name.includes(data.sent))
            compare(item("signalMiniFormat").text, data.sent)
            // 訊號狀態每 250 毫秒更新，之前可能還是前一個測試的節點：等全部到位
            const active = () => [0, 1, 2, 3, 4, 5].filter(i => item("signalMiniNode" + i).color == Theme.ink)
            tryVerify(() => active().join() === "0,1,2,4,5")
            // 輸出面板
            Output.panelOpen = true
            tryVerify(() => item("signalPathDac").visible)
            compare(item("signalPathSourceText").text, "FLAC DSD64")
            compare(item("signalPathProcessingText").text, change + "、等化器")
            compare(item("signalPathDacText").text, data.sent)
            Output.panelOpen = false
            // 設定頁「輸出」
            open("settings", {section: "output"})
            tryVerify(() => findChild(item("settingsStatusColumn"), "statusRow3") !== null)
            compare(statusValue(2), data.sent)
            compare(statusValue(3), change + "、等化器")
            // 訊號頁
            openSignal()
            tryVerify(() => values()[4] === "DSD256")
            compare(values(), ["FLAC DSD64", "DSD 轉 PCM", "1 項處理", "旁通", "DSD256"])
            compare(rates(), ["DSD64", "352.8 kHz", "352.8 kHz", "352.8 kHz", "DSD256"])
            compare(item("signalUpsampleText").text, "目前這首 " + change)
            compare(item("signalReasons").text, change + "、等化器")
        }

        // 播放中從重新調變切到直通或轉 PCM：每一處都跟著變回原本的寫法
        function test_other_routes_data() {
            return [{ tag: "dop", sent: "DSD64（DoP）", decode: "旁通", middle: "DSD64" },
                    { tag: "native", sent: "DSD64（原生）", decode: "旁通", middle: "DSD64" },
                    { tag: "pcm", sent: "DSD64（轉 PCM）", decode: "DSD 轉 PCM", middle: "176.4 kHz" }]
        }
        function test_other_routes(data) {
            signalProbe.playDsd("remodulatedDop", [])
            openSignal()
            tryVerify(() => values()[4] === "DSD256")
            signalProbe.playDsd(data.tag, [])
            compare(item("outputFormatText").text, data.sent)
            tryVerify(() => values()[4] === "旁通")
            compare(values(), ["FLAC DSD64", data.decode, "旁通", "旁通", "旁通"])
            compare(rates(), ["DSD64"].concat(Array(4).fill(data.middle)))
            compare(item("signalUpsampleText").text, "目前這首不升頻：DSD 曲目不升頻")
        }

        // 960×640 深淺色各存一張輸出面板、設定頁「輸出」與訊號頁（給人看，不比對）；文字不截斷
        function test_layout_data() {
            return [{ tag: "void", mode: "void" }, { tag: "paper", mode: "paper" }]
        }
        function test_layout(data) {
            const originalMode = ThemeController.mode
            const shot = name => {
                wait(300)
                grabImage(root).save(testTmpDir + "/t-257-" + name + "-" + data.tag + "-960.png")
            }
            root.width = 960
            root.height = 640
            ThemeController.overrideMode(data.mode)
            try {
                Output.refreshDevices()
                Output.select(0)
                signalProbe.playDsd("remodulatedNative", ["等化器"])
                Output.panelOpen = true
                tryVerify(() => item("signalPath").visible)
                waitForPolish(shell.Window.window)
                verifyNotTruncated(item("signalPath"), "輸出面板")
                shot("panel")
                const sheet = item("outputPanelContent")
                sheet.contentY = Math.max(0, sheet.contentHeight - sheet.height)
                shot("panel-end")
                Output.panelOpen = false

                open("settings", {section: "output"})
                shot("settings")

                openSignal()
                tryVerify(() => values()[4] === "DSD256")
                waitForPolish(shell.Window.window)
                verifyNotTruncated(item("signalPagePath"), "訊號路徑")
                verifyNotTruncated(item("signalReasons").parent, "原因")
                verify(!item("signalUpsampleText").truncated)
                shot("signal")
                const page = item("signalFlick")
                page.contentY = Math.max(0, page.contentHeight - page.height)
                shot("signal-end")
            } finally {
                ThemeController.overrideMode(originalMode)
            }
        }
    }
}
