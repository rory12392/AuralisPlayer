import QtQuick
import QtTest
import Auralis.Ui

// 低干擾播放的畫面（US-32）：設定頁「播放」分區（S-16 第 2b 項）、輸出面板的「低干擾」（S-14）與狀態列。
// 設定是真的、寫進這個測試自己的 ini；系統呼叫與播放是假的。離開播放後 0.4 秒就恢復（探針的設定）。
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
        name: "SettingsPlayback"
        when: windowShown

        readonly property var switches: ["memoryPlayback", "deferBackground", "powerThrottlingOff", "preventSleep", "raisePriority"]

        function item(name) {
            const found = findChild(shell, name)
            verify(found !== null, name)
            return found
        }
        function shown(name) {
            const found = findChild(shell, name)
            return found !== null && found.visible
        }
        function openPlayback() {
            verify(Navigator.open("library", {n: Date.now() + Math.random()}))
            verify(Navigator.open("settings", {section: "playback"}))
            tryVerify(() => shown("settingsPlayback"))
            waitForPolish(shell.Window.window)
        }
        // 設定列的說明文字
        function note(name) {
            let row = item(name)
            while (row && findChild(row, "settingNote") === null)
                row = row.parent
            return findChild(row, "settingNote").text
        }
        function values(place) {
            return [0, 1, 2, 3, 4, 5, 6, 7].map(i => findChild(findChild(item(place), "statusRow" + i), "statusValue").text)
        }
        function focused() {
            return shell.Window.activeFocusItem
        }
        // 焦點所在的控制項：Checkbox 自己，或 SegmentedControl 裡選取的那格
        function focusedName() {
            for (let it = focused(); it; it = it.parent) {
                if (it.objectName.length > 0)
                    return it.objectName
            }
            return ""
        }
        function openPanel() {
            Output.panelOpen = true
            tryVerify(() => shown("outputLowInterference"))
            waitForPolish(shell.Window.window)
        }

        function initTestCase() {
            nowPlayingProbe.registerLibraryPages()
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
            lowInterferenceProbe.reset()
            tryCompare(LowInterference, "frameRateLimit", 0)
        }
        function cleanup() {
            Output.panelOpen = false
            Navigator.open("library", {n: Date.now() + Math.random()})
        }

        // AC-32-5：總開關開著時五項顯示為勾選而且停用，關掉回到各項原本的設定；寫進設定檔
        function test_mode_covers_items() {
            openPlayback()
            const checks = () => switches.map(name => item(name).checked)
            compare(checks(), [false, false, true, true, false])
            mouseClick(item("preventSleep"))
            compare(lowInterferenceProbe.saved(), "0 0 1 0 0 500 0")

            mouseClick(item("lowInterferenceMode"))
            verify(item("lowInterferenceMode").checked)
            compare(checks(), [true, true, true, true, true])
            for (const name of switches) {
                verify(!item(name).enabled, name)
                verify(note(name).endsWith("由低干擾模式開啟。"), note(name))
            }
            compare(lowInterferenceProbe.saved(), "1 0 1 0 0 500 0")
            // 解碼超前與裝置緩衝不受影響
            verify(item("decodeAhead").enabled && item("deviceBuffer").enabled)

            mouseClick(item("lowInterferenceMode"))
            compare(checks(), [false, false, true, false, false])
            for (const name of switches) {
                verify(item(name).enabled, name)
                verify(note(name).indexOf("由低干擾模式開啟") < 0)
            }
            compare(lowInterferenceProbe.saved(), "0 0 1 0 0 500 0")
        }

        // AC-32-5：設定頁與輸出面板是同一份設定，哪一邊改了另一邊立刻跟著變
        function test_page_and_panel_in_sync() {
            openPlayback()
            openPanel()
            const inPage = item("lowInterferenceMode")
            const inPanel = item("outputLowInterferenceMode")
            mouseClick(inPanel)
            verify(inPanel.checked && inPage.checked)
            mouseClick(inPanel)
            verify(!inPanel.checked && !inPage.checked)
            Output.panelOpen = false
            tryVerify(() => !shown("outputLowInterference"))
            mouseClick(inPage)
            openPanel()
            verify(inPanel.checked)
        }

        // Tab 由上到下、停用的跳過；空白鍵切 Checkbox，左右鍵切 SegmentedControl，焦點列捲進看得到的範圍
        function test_keyboard() {
            root.width = 960
            root.height = 640
            openPlayback()
            item("settingsNav-playback").forceActiveFocus(Qt.TabFocusReason)
            const flick = item("settingsContent")
            const order = ["lowInterferenceMode"].concat(switches, ["decodeAhead", "deviceBuffer"])
            for (const name of order) {
                keyClick(Qt.Key_Tab)
                compare(focusedName(), name)
                const top = focused().mapToItem(flick, 0, 0).y
                verify(top >= 0 && top + focused().height <= flick.height, "看得到：" + name + " " + top)
            }
            // 裝置緩衝：左右鍵，到頭不動
            const device = item("deviceBuffer")
            keyClick(Qt.Key_Left)
            compare(device.currentIndex, 0)
            keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Right)
            compare(LowInterference.deviceBufferMs, 50)
            keyClick(Qt.Key_Backtab)
            compare(focusedName(), "decodeAhead")
            keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Right)
            compare(LowInterference.decodeAheadMs, 2000)
            keyClick(Qt.Key_Left)
            compare(lowInterferenceProbe.saved(), "0 0 1 1 0 1000 50")
            keyClick(Qt.Key_Backtab)
            keyClick(Qt.Key_Space)
            verify(LowInterference.raisePriority)
            // 總開關開著時五項停用，Tab 到記憶體播放的檔案上限（這時能改），再到解碼超前
            for (let i = 0; i < 5; ++i)
                keyClick(Qt.Key_Backtab)
            compare(focusedName(), "lowInterferenceMode")
            verify(item("lowInterferenceMode").mapToItem(flick, 0, 0).y >= 0)
            keyClick(Qt.Key_Space)
            verify(LowInterference.mode)
            keyClick(Qt.Key_Tab)
            compare(focusedName(), "memoryPlaybackLimit")
            keyClick(Qt.Key_Tab)
            compare(focusedName(), "decodeAhead")
        }

        // AC-32-2：只有 WASAPI 獨占能調裝置緩衝；其他輸出停用並說明，值照留
        function test_device_buffer_per_output_data() {
            return [
                {tag: "獨占", path: "WASAPI 獨占", enabled: true, asio: false,
                 note: "WASAPI 獨占時裝置一次取多少聲音。裝置不接受時改用裝置預設。"},
                {tag: "共享", path: "WASAPI 共享", enabled: false, asio: false, note: "WASAPI 共享的緩衝大小固定。"},
                {tag: "ASIO", path: "ASIO", enabled: false, asio: true,
                 note: "緩衝大小由 ASIO® 驅動決定，請在驅動的控制面板調整。"},
                {tag: "第三方", path: "某某串流輸出", enabled: false, asio: false, note: "緩衝大小由輸出外掛決定。"}
            ]
        }
        function test_device_buffer_per_output(data) {
            LowInterference.deviceBufferMs = 20
            fakePlayback.setOutput(data.path, [], "")
            openPlayback()
            const device = item("deviceBuffer")
            compare(device.enabled, data.enabled)
            compare(device.currentIndex, 1)
            compare(note("deviceBuffer"), data.note)
            compare(shown("settingsPlaybackAsioMark"), data.asio)
            verify(item("decodeAhead").enabled)
        }

        // AC-32-6：右欄「現在的狀態」跟著播放變；離開分區後不再讀
        function test_status_column() {
            openPlayback()
            const place = "settingsStatusColumn"
            compare(values(place), ["關", "關", "關", "播放時生效", "播放時生效", "關", "—", "—"])
            LowInterference.mode = true
            fakePlayback.setOutput("WASAPI 獨占", [], "")
            fakePlayback.setBuffers(682.7, 10, false)
            lowInterferenceProbe.setMemory(1, 0)
            fakePlayback.play()
            tryVerify(() => values(place)[6] === "實際 683 毫秒")
            compare(values(place), ["開", "從記憶體播放", "開", "開", "開", "開", "實際 683 毫秒", "實際 10 毫秒"])
            lowInterferenceProbe.addBackgroundJob()
            tryVerify(() => values(place)[2] === "開，已暫緩 1 項")
            fakePlayback.stop()
            tryVerify(() => values(place)[6] === "—")
            compare(values(place).slice(1, 6), Array(5).fill("播放時生效"))
            mouseClick(item("settingsNav-about"))
            const before = fakePlayback.readCount()
            wait(600)
            compare(fakePlayback.readCount(), before)
        }

        // AC-32-6：輸出面板的讀數、生效中的項目、退回時的說明；停止時寫「—」、不顯示「生效中」
        function test_panel_readouts() {
            openPanel()
            const texts = () => ["outputBufferText", "outputDeviceBufferText", "outputUnderrunsText"].map(n => item(n).text)
            compare(texts(), ["緩衝 —", "裝置 —", "欠載 —"])
            verify(!shown("outputLowInterferenceActive"))
            verify(!shown("outputBufferFallback"))
            fakePlayback.setOutput("WASAPI 獨占", [], "")
            fakePlayback.setBuffers(682.7, 10, false)
            lowInterferenceProbe.setUnderruns(0)
            fakePlayback.play()
            tryVerify(() => texts()[0] === "緩衝 683 毫秒")
            compare(texts(), ["緩衝 683 毫秒", "裝置 10 毫秒", "欠載 0 次"])
            compare(item("outputUnderrunsText").color, Theme.inkMuted)
            lowInterferenceProbe.setUnderruns(3)
            tryVerify(() => texts()[2] === "欠載 3 次")
            compare(item("outputUnderrunsText").color, Theme.ink)
            verify(shown("outputLowInterferenceActive"))
            compare(item("outputLowInterferenceActive").text, "生效中：退出省電節流、防止睡眠")
            LowInterference.deviceBufferMs = 100
            fakePlayback.setBuffers(682.7, 10.1, true)
            tryVerify(() => shown("outputBufferFallback"))
            compare(item("outputBufferFallback").text, "裝置不接受 100 毫秒的緩衝，改用裝置預設")
            fakePlayback.stop()
            tryVerify(() => !shown("outputLowInterferenceActive"))
            compare(texts(), ["緩衝 —", "裝置 —", "欠載 —"])
            verify(!shown("outputBufferFallback"))
        }

        // 面板只用鍵盤：Tab 到「低干擾模式」按空白鍵、再到「播放設定」按 Enter，開到播放分區
        function test_panel_keyboard() {
            shell.forceActiveFocus()
            keyClick(Qt.Key_O, Qt.ControlModifier)
            tryVerify(() => shown("outputLowInterference"))
            for (let i = 0; i < 20 && focusedName() !== "outputLowInterferenceMode"; ++i)
                keyClick(Qt.Key_Tab)
            compare(focusedName(), "outputLowInterferenceMode")
            keyClick(Qt.Key_Space)
            verify(LowInterference.mode)
            keyClick(Qt.Key_Tab)
            compare(focusedName(), "outputPlaybackSettings")
            keyClick(Qt.Key_Return)
            tryVerify(() => !Output.panelOpen)
            tryVerify(() => shown("settingsPlayback"))
        }

        // 視窗放不下整個面板時內容捲動：面板不超出視窗，鍵盤移到的控制項都看得到
        function test_panel_scrolls_in_short_window() {
            root.width = 960
            root.height = 400
            shell.forceActiveFocus()
            keyClick(Qt.Key_O, Qt.ControlModifier)
            tryVerify(() => shown("outputLowInterference"))
            const scope = item("outputPanel")
            const sheet = item("outputPanelContent")
            tryVerify(() => sheet.contentHeight > sheet.height)
            tryVerify(() => scope.mapToItem(shell, 0, scope.height).y <= root.height)
            compare(sheet.contentY, 0)
            const seen = []
            for (let i = 0; i < 20 && focusedName() !== "outputAdvanced"; ++i) {
                keyClick(Qt.Key_Tab)
                seen.push(focusedName())
                tryVerify(() => {
                    const top = focused().mapToItem(sheet, 0, 0).y
                    return top >= 0 && top + focused().height <= sheet.height
                }, 5000, "看得到：" + focusedName())
            }
            for (const name of ["outputLowInterferenceMode", "outputPlaybackSettings", "outputAdvanced"])
                verify(seen.indexOf(name) >= 0, name)
            verify(sheet.contentY > 0)
        }

        // AC-32-3：狀態列播放中與暫停後的兩種文字，恢復後消失；frameRateLimit 跟著變
        function test_status_bar() {
            verify(!shown("deferredStatus"))
            LowInterference.deferBackground = true
            fakePlayback.play()
            compare(LowInterference.frameRateLimit, 30)
            verify(!shown("deferredStatus"))
            lowInterferenceProbe.addBackgroundJob()
            tryVerify(() => shown("deferredStatus"))
            compare(item("deferredStatus").text, "播放中，已暫緩 1 項背景工作")
            fakePlayback.pause()
            compare(item("deferredStatus").text, "已暫緩 1 項背景工作")
            tryVerify(() => !shown("deferredStatus"))
            compare(LowInterference.frameRateLimit, 0)
        }

        // 兩種尺寸、深淺色各存一張設定頁與輸出面板；內容不超出欄寬、面板在視窗內
        function test_layout_data() {
            return [
                {tag: "void-960", mode: "void", w: 960, h: 640}, {tag: "paper-960", mode: "paper", w: 960, h: 640},
                {tag: "void-1600", mode: "void", w: 1600, h: 900}, {tag: "paper-1600", mode: "paper", w: 1600, h: 900}
            ]
        }
        function test_layout(data) {
            const originalMode = ThemeController.mode
            root.width = data.w
            root.height = data.h
            ThemeController.overrideMode(data.mode)
            try {
                LowInterference.mode = true
                LowInterference.deviceBufferMs = 100
                fakePlayback.setOutput("WASAPI 獨占", ["等化器"], "")
                fakePlayback.setBuffers(682.7, 10, true)
                lowInterferenceProbe.setUnderruns(2)
                fakePlayback.play()
                lowInterferenceProbe.addBackgroundJob()
                openPlayback()
                const section = item("settingsPlayback")
                for (const name of ["deferBackground", "decodeAhead", "deviceBuffer"]) {
                    const control = item(name)
                    verify(control.mapToItem(section, control.width, 0).x <= section.width + 0.5, name)
                }
                tryVerify(() => LowInterference.fallbackText.length > 0)
                wait(200)
                grabImage(root).save(testTmpDir + "/t-224-settings-" + data.tag + ".png")
                openPanel()
                const scope = item("outputPanel")
                tryVerify(() => scope.mapToItem(shell, 0, scope.height).y <= root.height, 5000, "面板在視窗內")
                wait(200)
                grabImage(root).save(testTmpDir + "/t-224-panel-" + data.tag + ".png")
            } finally {
                ThemeController.overrideMode(originalMode)
            }
        }
    }
}
