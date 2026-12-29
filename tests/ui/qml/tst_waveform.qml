import QtQuick
import QtTest
import Auralis.Ui

// 波形進度條（AC-37-5，T-235）：WaveformSeek 有沒有輪廓時滑鼠與鍵盤的行為都和 Slider 的 progress 一樣；
// 播放位置改變只動遮罩、不重畫長條；播放列在有輪廓時換成波形、換曲的當下不留上一首的；
// 狀態列不顯示分析的工作。輪廓由測試的 WaveformService 從 libraryProbe 產生的 WAV 算。
Item {
    id: root
    width: 1440
    height: 900

    readonly property var steps: Uint8Array.from({ length: 1000 }, (_, i) => i < 500 ? 255 : 51).buffer

    AppShell {
        id: shell
        anchors.fill: parent
        focus: true
        playbarSource: "qrc:/qt/qml/Auralis/Ui/shell/Playbar.qml"
    }

    // 蓋在殼上面的三個進度條：原本的 Slider、有輪廓、沒有輪廓
    Rectangle {
        id: bench
        width: 700
        height: 200
        color: Theme.bg
        visible: false
        // 停用的進度條不接點擊，擋住才不會按到底下主視窗殼的指令面板入口
        MouseArea { anchors.fill: parent }
        // 不能有位移：grabImage 用項目的 x、y 裁切，不換算上層的位置
        Column {
            spacing: 20
            Slider { id: plain; width: 600; label: "進度"; variant: "progress"; to: 200000; keyStep: 5000 }
            WaveformSeek { id: wave; width: 600; label: "進度"; to: 200000; keyStep: 5000; peaks: root.steps }
            WaveformSeek { id: empty; width: 600; label: "進度"; to: 200000; keyStep: 5000 }
        }
    }
    SignalSpy { id: moved; signalName: "moved" }

    TestCase {
        name: "Waveform"
        when: windowShown

        function item(parent, name) {
            const found = findChild(parent, name)
            verify(found !== null, name)
            return found
        }

        function init() {
            bench.visible = true
            for (const slider of [plain, wave, empty]) {
                slider.enabled = true
                slider.value = 0
            }
        }

        function cleanup() {
            bench.visible = false
            Player.stop()
            fakePlayback.reset(0, -1)
        }

        // 一連串滑鼠與鍵盤操作，回傳每一步之後的值與把手位置
        function drive(slider) {
            const log = []
            const note = step => log.push([step, Math.round(slider.value), Math.round(slider.handle.x * 100),
                                           slider.pressed, slider.visualFocus, moved.count].join(" "))
            moved.target = slider
            moved.clear()
            const y = slider.height / 2
            mousePress(slider, 150, y)
            note("按下")
            mouseMove(slider, 333, y)
            note("拖曳")
            mouseMove(slider, 900, y)
            note("拖出右邊")
            mouseMove(slider, 421, y)
            mouseRelease(slider, 421, y)
            note("放開")
            mouseClick(slider, 77, 2)
            note("點最上緣")
            slider.forceActiveFocus(Qt.TabFocusReason)
            note("焦點")
            keyClick(Qt.Key_Right)
            note("右")
            keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Left)
            note("左左")
            slider.value = 2000
            keyClick(Qt.Key_Left)
            note("左到底")
            slider.enabled = false
            mouseClick(slider, 300, y)
            note("停用")
            return log
        }

        function test_same_behaviour() {
            const expected = drive(plain)
            verify(expected.length === 10)
            compare(drive(wave), expected)
            compare(drive(empty), expected)
        }

        function test_accessibility() {
            for (const slider of [wave, empty]) {
                compare(slider.Accessible.name, "進度")
                compare(slider.Accessible.role, plain.Accessible.role)
                compare(slider.focusPolicy, plain.focusPolicy)
                compare(slider.implicitHeight, plain.implicitHeight)
            }
        }

        function test_look() {
            // 有輪廓：波形取代軌道；沒有：和原本完全一樣
            verify(wave.hasWaveform)
            verify(item(wave, "waveform").visible)
            verify(!wave.background.visible)
            verify(!empty.hasWaveform)
            verify(!item(empty, "waveform").visible)
            verify(empty.background.visible)

            wave.value = 100000
            const image = grabImage(wave)
            const top = 2
            // 前半滿高、後半兩成高；播過的 amber、還沒播的 lineStrong（每 3 像素的第 1、2 個是長條）
            compare(image.pixel(150, top), Theme.amber)
            compare(image.pixel(152, top), Theme.bg)
            wave.value = 0
            const start = grabImage(wave)
            compare(start.pixel(150, top), Theme.lineStrong)
            compare(start.pixel(450, top), Theme.bg)
            compare(start.pixel(450, wave.height / 2), Theme.lineStrong)
            // 停用時不是 amber
            wave.value = 100000
            wave.enabled = false
            compare(grabImage(wave).pixel(150, top), Theme.inkFaint)
        }

        function test_position_does_not_repaint() {
            const bars = [item(wave, "unplayedBars"), item(wave, "playedBars")]
            tryVerify(() => bars.every(bar => bar.paintCount() > 0))
            waitForRendering(bench, 200)
            const before = bars.map(bar => bar.paintCount())
            for (let i = 1; i <= 20; ++i) {
                wave.value = i * 9000
                waitForRendering(bench, 200)
            }
            fuzzyCompare(item(wave, "playedMask").width, 0.9 * wave.width, 0.01)
            compare(bars.map(bar => bar.paintCount()), before)
            // 寬度改變才重畫
            wave.width = 500
            tryVerify(() => bars.every((bar, i) => bar.paintCount() > before[i]))
            wave.width = 600
        }

        function play(folder, count) {
            const tracks = []
            for (let i = 0; i < count; ++i)
                tracks.push({ path: folder + "\\" + i + ".wav", subsong: 0 })
            verify(Player.playTracks(JSON.stringify({ tracks: tracks })))
            Player.togglePause()
        }

        function test_playbar() {
            bench.visible = false
            const progress = item(shell, "progressSlider")
            fakePlayback.resetPaused(2, 0) // 不存在的檔案：沒有輪廓
            wait(100)
            verify(!Waveform.available)
            verify(progress.background.visible)

            play(libraryProbe.makeFolder("waveform", 2, false), 2)
            // 分析是背景優先權，電腦忙碌時會等很久；平常不到半秒
            tryVerify(() => Waveform.available, 30000)
            compare(Waveform.count, 1000)
            verify(progress.hasWaveform)
            verify(item(progress, "waveform").visible)
            verify(!progress.background.visible)
            // 有輪廓時點一下照樣跳轉
            mouseClick(progress, progress.width / 2, progress.height / 2)
            compare(fakePlayback.calls.filter(call => call.startsWith("seek ")).length, 1)

            // 換成沒有輪廓的曲目：同一個事件裡就換回一般進度條
            fakePlayback.resetPaused(1, 0)
            verify(!Waveform.available)
            verify(!progress.hasWaveform)
            verify(progress.background.visible)
        }

        function test_job_hidden() {
            const id = jobsProbe.start("波形輪廓", false)
            wait(600)
            verify(!Jobs.active)
            jobsProbe.finish(id)
        }
    }
}
