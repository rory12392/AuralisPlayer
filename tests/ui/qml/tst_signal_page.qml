import QtQuick
import QtTest
import Auralis.Ui

// 訊號頁（S-22，AC-37-4、AC-37-7，T-234）：在主視窗殼裡跑，SignalStatus 背後是假的 PlaybackService，
// 內容由 signalProbe 設定。正在播放面板的精簡版與觀看者進出平衡在 tst_signal_panel。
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
        name: "SignalPage"
        when: windowShown

        readonly property var cd: ({ bypassed: true, rate: 44100, bits: 16 })

        function item(name) {
            const found = findChild(shell, name)
            verify(found !== null, name)
            return found
        }
        function value(index) { return item("signalNodeValue" + index).text }
        function rowValue(name) { return item(name).value }
        function flows() {
            const path = item("signalPagePath")
            return findChild(path, "signalFlowFrames").running || findChild(path, "signalFlowLimitTimer").running
        }

        // 六段都直通的 CD；changes 是另外要改的欄位，stages 是另外要改的段
        function play(changes, stages) {
            const path = {}
            for (let i = 0; i < 6; ++i)
                path[i] = Object.assign({}, cd)
            path[0].bypassed = false
            path[5].bypassed = false
            Object.assign(path, stages ?? {})
            signalProbe.set(Object.assign({
                state: SignalStatus.Playing, path: path, processors: [], reasons: [],
                bufferMs: 1500, bufferFullMs: 2000, bufferLowestMs: 1200, history: [-1, 0, 1200, 1000],
                underruns: 1, playedMs: 65000
            }, changes ?? {}))
        }
        function openSignal() {
            verify(Navigator.open("signal"))
            tryVerify(() => findChild(shell, "signalPagePath") !== null)
            waitForPolish(shell.Window.window)
        }

        function initTestCase() {
            nowPlayingProbe.registerLibraryPages()
            nowPlayingProbe.addFixture("panel", "panel/now-playing",
                                       "qrc:/qt/qml/Auralis/Ui/shell/NowPlayingPanel.qml", 10)
        }
        function init() {
            root.width = 1600
            root.height = 900
            shell.visible = true
            signalProbe.reset()
            signalProbe.setAnimation(true)
            signalProbe.setDeferring(false)
            nowPlayingProbe.releaseTopTabs()
            nowPlayingProbe.addTopTab("settings", "設定", "qrc:/qt/qml/Auralis/Ui/shell/SettingsPage.qml", 30)
            nowPlayingProbe.addTopTab("signal", "訊號", "qrc:/qt/qml/Auralis/Ui/shell/SignalPage.qml", 10)
            fakePlayback.reset(3, 1)
            fakeOutputs.reset()
            fakePlayback.setOutput("WASAPI 獨占", [], "")
            ShellState.panelOpen = true
            verify(Navigator.open("library"))
            item("sidePanel").currentIndex = UiRegistry.panels.findIndex(entry => entry.id === "panel/now-playing")
            shell.forceActiveFocus()
            waitForPolish(shell.Window.window)
        }
        function cleanupTestCase() {
            signalProbe.setAnimation(true)
            signalProbe.setDeferring(false)
            nowPlayingProbe.releaseTopTabs()
        }

        function test_tab_order() {
            const xs = ["music", "signal", "settings"].map(id => item("topTab-" + id).mapToItem(shell, 0, 0).x)
            verify(xs[0] < xs[1] && xs[1] < xs[2], xs.join(" "))
            mouseClick(item("topTab-signal"))
            compare(Navigator.currentPage, "signal")
            tryVerify(() => findChild(shell, "signalPagePath") !== null)
        }

        function test_direct_pcm() {
            play()
            openSignal()
            tryVerify(() => value(1) === "旁通")
            for (const i of [1, 2, 3, 4]) {
                compare(value(i), "旁通")
                verify(item("signalNodeDashed" + i).visible)
            }
            verify(!item("signalNodeDashed0").visible)
            verify(!item("signalNodeDashed5").visible)
            compare(value(0), "FLAC 96 / 24")
            // 沒有選過裝置時裝置名是空的，寫輸出路徑
            compare(value(5), "WASAPI 獨占")
            compare(item("signalNodeDetail5").text, "")
            compare(item("signalRate0").text, "44.1 kHz")
            compare(item("signalBits4").text, "16 bit")
            verify(item("signalVerdict").visible)
            compare(item("signalVerdict").text, "位元完美")
            compare(item("signalVerdict").variant, "amber")
            verify(!item("signalReasons").visible)
        }

        function test_direct_dsd() {
            const dsd = { bypassed: true, dsdRate: 5644800, bits: 1 }
            play({}, { 0: Object.assign({}, dsd, { bypassed: false }), 1: dsd, 2: dsd, 3: dsd, 4: dsd,
                       5: { bypassed: false, rate: 352800, bits: 24 } })
            openSignal()
            tryVerify(() => item("signalRate0").text === "DSD128")
            compare(item("signalBits4").text, "1 bit")
            compare(value(4), "旁通")
            // 48 kHz 系的 DSD128
            play({}, { 0: { bypassed: false, dsdRate: 6144000, bits: 1 } })
            tryVerify(() => value(1) === "旁通" && item("signalRate1").text === "44.1 kHz")
            compare(item("signalRate0").text, "DSD128")
        }

        function test_dsd_to_pcm() {
            play({ reasons: ["DSD 轉 PCM"] },
                 { 0: { bypassed: false, dsdRate: 2822400, bits: 1 },
                   1: { bypassed: false, rate: 176400, bits: 32, isFloat: true, detail: "DSD 轉 PCM" } })
            openSignal()
            tryVerify(() => value(1) === "DSD 轉 PCM")
            verify(!item("signalNodeDashed1").visible)
            compare(item("signalRate0").text, "DSD64")
            compare(item("signalRate1").text, "176.4 kHz")
            compare(item("signalBits1").text, "32 bit 浮點")
            compare(item("signalReasons").text, "DSD 轉 PCM")
            compare(item("signalVerdict").text, "非位元完美")
        }

        function test_processing_and_upsampling() {
            play({ processors: ["ReplayGain", "等化器"], upsampler: "測試升頻", conversion: 1,
                   reasons: ["ReplayGain", "等化器", "升頻 44.1 → 352.8 kHz", "音量 50%"] },
                 { 2: { bypassed: false, rate: 44100, bits: 32, isFloat: true, detail: "ReplayGain、等化器" },
                   3: { bypassed: false, rate: 352800, bits: 32, isFloat: true, detail: "44.1 → 352.8 kHz" } })
            openSignal()
            tryVerify(() => value(2) === "2 項處理")
            compare(item("signalNodeDetail2").text, "ReplayGain、等化器")
            compare(value(3), "44.1 → 352.8 kHz")
            compare(value(4), "旁通")
            compare(item("signalRate3").text, "352.8 kHz")
            compare(item("signalReasons").text, "ReplayGain、等化器、升頻 44.1 → 352.8 kHz、音量 50%")
            compare(rowValue("signalUpsampleOn"), "開")
            compare(rowValue("signalUpsampler"), "測試升頻")
            compare(item("signalUpsampleText").text, "目前這首 44.1 → 352.8 kHz")
        }

        function test_pcm_to_dsd() {
            play({ upsampler: "測試升頻", conversion: 4, reasons: ["PCM 轉 DSD（調變）"] },
                 { 4: { bypassed: false, dsdRate: 5644800, bits: 1, detail: "DSD128" },
                   5: { bypassed: false, rate: 352800, bits: 24 } })
            openSignal()
            tryVerify(() => value(4) === "DSD128")
            compare(value(3), "旁通")
            compare(item("signalRate4").text, "DSD128")
            compare(item("signalUpsampleText").text, "目前這首 44.1 kHz → DSD128（調變）")
        }

        function test_upsample_skipped_data() {
            return [{ tag: "notHigher", state: 2, text: "目前這首不升頻：裝置與上限允許的最高取樣率不高於來源" },
                    { tag: "dsd", state: 3, text: "目前這首不升頻：DSD 曲目不升頻" },
                    { tag: "unsupported", state: 5, text: "目前這首不升頻" },
                    { tag: "off", state: 0, text: "", off: true }]
        }
        function test_upsample_skipped(data) {
            play({ upsampler: data.off ? "" : "測試升頻", conversion: data.state })
            openSignal()
            tryVerify(() => value(1) === "旁通")
            compare(item("signalUpsampleText").text, data.text)
            compare(rowValue("signalUpsampleOn"), data.off ? "關" : "開")
            compare(rowValue("signalUpsampler"), data.off ? "—" : "測試升頻")
        }

        function test_numbers_and_unknown() {
            play()
            openSignal()
            tryVerify(() => rowValue("signalUnderruns") === "1 次")
            compare(rowValue("signalLowest"), "1200 毫秒（60%）")
            compare(rowValue("signalPlayed"), "1:05")
            compare(rowValue("signalLowUnderruns"), "1 次")
            compare(item("signalBuffer").text, "75%")
            compare(item("signalBuffer").filled, 24)
            // 最後四格：沒有量到、欠載、1200、1000
            verify(!item("signalHistoryBar56").visible)
            verify(item("signalHistoryBar57").visible && item("signalHistoryBar57").underrun)
            verify(item("signalHistoryBar58").height > item("signalHistoryBar59").height)
            verify(!item("signalHistoryBar0").visible)
            compare(item("signalHistoryUnderruns").text, "空心的 1 格有欠載")

            signalProbe.set({ bufferMs: -1, bufferLowestMs: -1, underruns: -1, playedMs: -1, history: [-1] })
            tryVerify(() => rowValue("signalUnderruns") === "—")
            compare(rowValue("signalLowest"), "—")
            compare(rowValue("signalPlayed"), "—")
            compare(rowValue("signalLowUnderruns"), "—")
            compare(item("signalBuffer").text, "—")
            compare(item("signalBuffer").filled, 0)
            verify(!item("signalHistoryBar59").visible)
            verify(!item("signalHistoryUnderruns").visible)

            // 真的是 0 就寫 0；超過一小時
            signalProbe.set({ underruns: 0, bufferLowestMs: 0, playedMs: 3723000 })
            tryVerify(() => rowValue("signalUnderruns") === "0 次")
            compare(rowValue("signalLowest"), "0 毫秒（0%）")
            compare(rowValue("signalPlayed"), "1:02:03")
        }

        function test_stopped() {
            openSignal()
            verify(item("signalStopped").visible)
            compare(item("signalStopped").text, "沒有正在播放的曲目")
            verify(!item("signalVerdict").visible)
            for (const i of [0, 1, 2, 3, 4]) {
                compare(value(i), "—")
                compare(item("signalNodeValue" + i).color, Theme.inkMuted)
                compare(item("signalRate" + i).text, "")
            }
            // 目前的輸出設定照樣顯示
            Output.refreshDevices()
            Output.select(0)
            compare(value(5), "Spring 3")
            compare(item("signalNodeDetail5").text, "WASAPI 獨占")
            compare(item("signalNodeValue5").color, Theme.ink)
            compare(rowValue("signalUnderruns"), "—")
        }

        // 更新時節點還是同一個、焦點還在
        function test_nodes_survive_updates() {
            play()
            openSignal()
            tryVerify(() => value(1) === "旁通")
            const node = item("signalNode5")
            node.forceActiveFocus(Qt.TabFocusReason)
            verify(node.activeFocus)
            play({ playedMs: 70000, processors: ["等化器"], reasons: ["等化器"] },
                 { 2: { bypassed: false, rate: 44100, bits: 32, isFloat: true, detail: "等化器" } })
            tryVerify(() => value(2) === "1 項處理")
            verify(item("signalNode5") === node)
            verify(node.activeFocus)
        }

        function test_open_settings() {
            openSignal()
            // 測試裡沒有 DSP 分區：DSP、升頻、調變不能點，按鈕不顯示
            for (const i of [2, 3, 4])
                verify(!item("signalNode" + i).enabled)
            verify(!item("signalDspSettings").visible)
            mouseClick(item("signalNode3"))
            compare(Navigator.currentPage, "signal")

            for (const [index, key] of [[0, Qt.Key_Return], [1, Qt.Key_Enter], [5, Qt.Key_Space]]) {
                openSignal()
                item("signalNode" + index).forceActiveFocus(Qt.TabFocusReason)
                keyClick(key)
                compare(Navigator.currentPage, "settings")
                compare(Navigator.params.section, "output")
            }
            openSignal()
            mouseClick(item("signalNode5"))
            compare(Navigator.currentPage, "settings")
        }

        function test_tab_reaches_nodes() {
            openSignal()
            item("signalNode0").forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Tab)
            verify(item("signalNode1").activeFocus)
            keyClick(Qt.Key_Tab)
            verify(item("signalNode5").activeFocus)
        }

        function test_flow_only_while_playing_and_visible() {
            play()
            openSignal()
            tryVerify(() => flows())
            const path = item("signalPagePath")
            const before = path.phase
            tryVerify(() => path.phase !== before)
            verify(item("signalFlowDot0").visible)

            // 暫停、停止
            signalProbe.set({ state: SignalStatus.Paused })
            tryVerify(() => !flows())
            verify(!item("signalFlowDot0").visible)
            const still = path.phase
            wait(100)
            compare(path.phase, still)
            play()
            tryVerify(() => flows())
            signalProbe.reset()
            tryVerify(() => !flows())
            play()
            tryVerify(() => flows())
            // 減少動態
            signalProbe.setAnimation(false)
            verify(!flows())
            verify(!item("signalFlowDot0").visible)
            signalProbe.setAnimation(true)
            verify(flows())
            // 播放中暫緩背景工作：換成每秒最多 30 次的計時器
            signalProbe.setDeferring(true)
            verify(!findChild(path, "signalFlowFrames").running)
            verify(findChild(path, "signalFlowLimitTimer").running)
            verify(findChild(path, "signalFlowLimitTimer").interval >= 1000 / 30)
            signalProbe.setDeferring(false)
            // 看不見
            shell.visible = false
            verify(!flows())
            shell.visible = true
            verify(flows())
        }

        // 節點和三欄都不超出頁面；節點的文字放得下
        function test_sizes_data() {
            return [{ tag: "960", w: 960, h: 640 }, { tag: "1200", w: 1200, h: 800 }, { tag: "1600", w: 1600, h: 900 }]
        }
        function test_sizes(data) {
            root.width = data.w
            root.height = data.h
            play({}, { 1: { bypassed: true, rate: 352800, bits: 32, isFloat: true },
                       3: { bypassed: false, rate: 352800, bits: 32, isFloat: true, detail: "44.1 → 352.8 kHz" } })
            openSignal()
            tryVerify(() => item("signalBits1").text === "32 bit 浮點")
            waitForPolish(shell.Window.window)
            const last = item("signalNode5")
            const right = last.mapToItem(shell, 0, 0).x + last.width
            verify(right <= data.w - Theme.space8 + 1, "節點超出：" + right)
            const path = item("signalPagePath")
            verify(item("signalBits1").implicitWidth <= path.gap, "線上的字放不下")
            verify(!item("signalNodeValue0").truncated, "來源放不下")
            verify(!item("signalNodeValue3").truncated, "升頻放不下")
            const history = item("signalHistory")
            verify(history.mapToItem(shell, 0, 0).x + history.width <= data.w - Theme.space8 + 1)
            // 放不下整頁時上下鍵捲得到底
            const flick = item("signalFlick")
            item("signalNode0").forceActiveFocus(Qt.TabFocusReason)
            for (let i = 0; i < 30; ++i)
                keyClick(Qt.Key_Down)
            compare(flick.contentY, Math.max(0, flick.contentHeight - flick.height))
        }
    }
}
