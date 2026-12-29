import QtQuick
import QtTest
import Auralis.Ui

// 記憶體播放的畫面（US-32，T-251）：設定頁「播放」的開關與檔案上限、輸出面板的說明、訊號頁低干擾欄的
// 五項，以及設定頁「音樂資料夾」在掃描被暫緩時的進度。設定是真的，播放的狀態由探針填。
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
        name: "MemoryPlayback"
        when: windowShown

        // MemoryFallback 的順序；0 是沒有退回
        readonly property int tooLarge: 1
        readonly property int readFailed: 4

        function item(name) {
            const found = findChild(shell, name)
            verify(found !== null, name)
            return found
        }
        function shown(name) {
            const found = findChild(shell, name)
            return found !== null && found.visible
        }
        function openPage(id, params) {
            verify(Navigator.open("library", {n: Date.now() + Math.random()}))
            verify(Navigator.open(id, params ?? {}))
            waitForPolish(shell.Window.window)
        }
        function openPlayback() {
            openPage("settings", {section: "playback"})
            tryVerify(() => shown("settingsPlayback"))
        }
        function openPanel() {
            Output.panelOpen = true
            tryVerify(() => shown("outputLowInterference"))
            waitForPolish(shell.Window.window)
        }
        function openSignal() {
            openPage("signal")
            tryVerify(() => shown("signalLowItem4"))
        }
        function signalItems() {
            return [0, 1, 2, 3, 4].map(i => item("signalLowItem" + i))
        }
        function memoryStatus() {
            return findChild(findChild(item("settingsStatusColumn"), "statusRow1"), "statusValue").text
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
            nowPlayingProbe.addTopTab("signal", "訊號", "qrc:/qt/qml/Auralis/Ui/shell/SignalPage.qml", 10)
            nowPlayingProbe.addTopTab("settings", "設定", "qrc:/qt/qml/Auralis/Ui/shell/SettingsPage.qml", 30)
        }
        function init() {
            root.width = 1600
            root.height = 900
            Output.panelOpen = false
            fakeOutputs.reset()
            fakePlayback.reset(3, 0)
            fakePlayback.setOutput("", [], "")
            fakePlayback.setBuffers(-1, -1, false)
            signalProbe.reset()
            signalProbe.setDeferring(false)
            lowInterferenceProbe.reset()
        }
        function cleanup() {
            Output.panelOpen = false
            signalProbe.setDeferring(false)
            Navigator.open("library", {n: Date.now() + Math.random()})
        }

        // AC-32-1：勾選與改上限馬上存檔並交給播放服務；沒有生效時上限停用
        function test_switch_and_limit() {
            openPlayback()
            const limit = item("memoryPlaybackLimit")
            verify(!item("memoryPlayback").checked)
            verify(!limit.enabled)
            compare(limit.displayText, "2 GiB")
            compare(limit.count, 5)
            compare([0, 1, 2, 3, 4].map(i => limit.textAt(i)), ["512 MiB", "1 GiB", "2 GiB", "4 GiB", "8 GiB"])

            fakePlayback.play()
            mouseClick(item("memoryPlayback"))
            verify(limit.enabled)
            compare(lowInterferenceProbe.savedMemory(), "1 2048")
            compare(lowInterferenceProbe.memoryCall(), "1 2048")

            limit.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Down) // 到底不動
            compare(limit.displayText, "8 GiB")
            compare(lowInterferenceProbe.savedMemory(), "1 8192")
            compare(lowInterferenceProbe.memoryCall(), "1 8192")
            // 換過值之後仍跟著設定
            LowInterference.memoryPlaybackLimitMiB = 512
            compare(limit.displayText, "512 MiB")
        }

        // AC-32-5：總開關打開時勾選並停用、上限仍可改；關掉回到自己的設定
        function test_mode() {
            openPlayback()
            openPanel()
            mouseClick(item("outputLowInterferenceMode"))
            const box = item("memoryPlayback")
            verify(box.checked && !box.enabled)
            verify(item("memoryPlaybackLimit").enabled)
            compare(lowInterferenceProbe.memoryCall(), "1 2048")
            compare(lowInterferenceProbe.savedMemory(), "0 2048")
            mouseClick(item("outputLowInterferenceMode"))
            verify(!box.checked && box.enabled)
            verify(!item("memoryPlaybackLimit").enabled)
            compare(lowInterferenceProbe.memoryCall(), "0 2048")
        }

        // AC-32-6：三個畫面用同一份文字；輸出面板另外寫這首從檔案播放的原因
        function test_status_everywhere() {
            openPlayback()
            compare(memoryStatus(), "關")
            LowInterference.memoryPlayback = true
            compare(memoryStatus(), "播放時生效") // 停止時不知道，不寫「關」
            lowInterferenceProbe.setMemory(0, tooLarge)
            fakePlayback.play()
            tryVerify(() => memoryStatus() === "從檔案播放：檔案超過上限")
            openPanel()
            verify(shown("outputMemoryFallback"))
            compare(item("outputMemoryFallback").text, "這首從檔案播放：檔案超過上限（2 GiB）")
            lowInterferenceProbe.setMemory(1, 0)
            tryVerify(() => memoryStatus() === "從記憶體播放")
            verify(!shown("outputMemoryFallback"))
            compare(item("outputLowInterferenceActive").text, "生效中：記憶體播放、退出省電節流、防止睡眠")
        }

        // AC-32-6：訊號頁低干擾欄的五項；更新時只換文字，不重建各列
        function test_signal_items() {
            openSignal()
            compare(signalItems().map(row => row.label),
                    ["記憶體播放", "播放中暫緩背景工作", "退出省電節流", "防止睡眠", "提高優先權"])
            compare(signalItems().map(row => row.value), ["關", "關", "播放時生效", "播放時生效", "關"])
            const first = item("signalLowItem0")
            LowInterference.mode = true
            compare(first.value, "播放時生效")
            lowInterferenceProbe.setMemory(1, 0)
            fakePlayback.play()
            tryVerify(() => first.value === "從記憶體播放")
            compare(signalItems().map(row => row.value), ["從記憶體播放", "開", "開", "開", "開"])
            verify(item("signalLowItem0") === first)
            // 離開之後不再讀快照
            verify(signalProbe.updating())
            verify(Navigator.open("library"))
            tryVerify(() => !signalProbe.updating())
        }

        // AC-32-3：掃描被暫緩時狀態列不顯示進度，設定頁「音樂資料夾」仍看得到掃到哪裡
        function test_deferred_scan_progress() {
            openPage("settings", {section: "library"})
            const path = libraryProbe.makeFolder("memory-deferred-scan", 3, false)
            verify(Library.addFolder(path))
            tryVerify(() => !Library.scanning, 30000)
            verify(!shown("settingsScanProgress"))
            signalProbe.setDeferring(true)
            lowInterferenceProbe.rescanAutomatically()
            verify(Library.scanning && Library.scanDeferred)
            verify(shown("settingsScanProgress"))
            verify(!shown("scanStatus"))
            signalProbe.setDeferring(false)
            tryVerify(() => !Library.scanning, 30000)
            verify(!shown("settingsScanProgress"))
        }

        // 兩種尺寸、深淺色各存一張設定頁、輸出面板與訊號頁；文字不截斷、控制項不超出欄寬
        function test_layout_data() {
            return [
                {tag: "void-960", mode: "void", w: 960, h: 640}, {tag: "paper-960", mode: "paper", w: 960, h: 640},
                {tag: "void-1600", mode: "void", w: 1600, h: 900}, {tag: "paper-1600", mode: "paper", w: 1600, h: 900}
            ]
        }
        function test_layout(data) {
            const originalMode = ThemeController.mode
            const shot = name => {
                wait(200)
                grabImage(root).save(testTmpDir + "/t-251-" + name + "-" + data.tag + ".png")
            }
            root.width = data.w
            root.height = data.h
            ThemeController.overrideMode(data.mode)
            try {
                LowInterference.mode = true
                fakePlayback.setOutput("WASAPI 獨占", ["等化器"], "")
                fakePlayback.setBuffers(682.7, 10, false)
                // 最長的原因
                lowInterferenceProbe.setMemory(0, readFailed)
                fakePlayback.play()
                lowInterferenceProbe.addBackgroundJob()

                openPlayback()
                const section = item("settingsPlayback")
                const limit = item("memoryPlaybackLimit")
                verify(limit.mapToItem(section, limit.width, 0).x <= section.width + 0.5)
                verifyNotTruncated(section, "設定頁")
                tryVerify(() => LowInterference.memoryFallbackText.length > 0)
                shot("settings")
                const flick = item("settingsContent")
                flick.contentY = Math.max(0, flick.contentHeight - flick.height)
                shot("settings-end")

                openPanel()
                const block = item("outputLowInterference")
                verifyNotTruncated(block, "輸出面板")
                const sheet = item("outputPanelContent")
                sheet.contentY = Math.max(0, sheet.contentHeight - sheet.height)
                shot("panel")
                Output.panelOpen = false

                openSignal()
                for (const row of signalItems())
                    verifyNotTruncated(row, "訊號頁")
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
