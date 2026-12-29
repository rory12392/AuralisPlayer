import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lyr

// 播放中暫緩時的動畫上限（AC-32-3，T-226）：視覺化每秒最多更新 30 次、全螢幕的轉場（換歌底色、控制列、
// 歌詞捲動）直接到位；全螢幕以外的歌詞面板不受影響；播放中切換上限時正在跑的轉場到位、之後恢復原樣。
// 上限由 visualizerProbe.setDeferring 切換，和主程式用同一個入口。
Item {
    id: root
    width: 1600
    height: 900

    function find(item, name) {
        if (!item)
            return null
        if (item.objectName === name)
            return item
        const kids = item.children
        for (let i = 0; i < kids.length; ++i) {
            const found = find(kids[i], name)
            if (found)
                return found
        }
        return null
    }

    // 20 行同步歌詞，第 n 行（從 0 起）在 n+1 秒
    function syncedText() {
        let text = ""
        for (let i = 0; i < 20; ++i)
            text += "[00:" + (i + 1 < 10 ? "0" : "") + (i + 1) + ".00]上限第 " + (i + 1) + " 行\n"
        return text
    }

    FullscreenPage {
        id: page
        width: 1200
        height: parent.height
    }
    // 全螢幕以外的歌詞清單，同時顯示同一份歌詞
    LyricsPanel {
        id: panel
        anchors.right: parent.right
        width: 360
        height: 600
    }

    TestCase {
        name: "FullscreenFrameLimit"
        when: windowShown

        readonly property Item topBar: root.find(page, "fsTopBar")
        readonly property Item bottomBar: root.find(page, "fsBottomBar")
        readonly property Item backdrop: root.find(page, "fsBackdrop")
        readonly property Item lyrics: root.find(page, "fsLyrics")
        readonly property Item panelLyrics: root.find(panel, "lyricsList")

        function init() {
            visualizerProbe.setDeferring(false)
            fakePlayback.reset(3, 0)
            fakePlayback.tick(0)
            Visualizer.setMode("off")
            visualizerProbe.setSignal("stopped")
            page.visible = true
            page.idleDelay = 60000
            page.wake()
            page.forceActiveFocus()
            tryCompare(topBar, "opacity", 1, 2000)
        }

        function cleanupTestCase() {
            visualizerProbe.setDeferring(false)
            Visualizer.setMode("off")
            visualizerProbe.setSignal("stopped")
        }

        // 讓控制列藏起來並淡出完
        function hideBars() {
            page.idleDelay = 50
            page.wake()
            tryVerify(() => page.idle, 2000)
            page.idleDelay = 60000
            tryCompare(topBar, "opacity", 0, 2000)
            tryCompare(bottomBar, "opacity", 0, 2000)
        }

        // 載入歌詞並停在第 5 行，兩個清單都捲到位
        function loadSynced() {
            lyricsProbe.load(root.syncedText())
            tryVerify(() => Lyrics.state === "synced" && page.showLyrics, 15000)
            fakePlayback.tick(5500)
            tryCompare(lyrics, "activeLine", 4)
            wait(Theme.motionPanel + 150)
        }

        // 換成這個主色的封面，等 C++ 算好底色；畫面上的底色這時可能還在過渡
        function changeCover(cover, expected) {
            lyricsProbe.setNextCover(cover)
            lyricsProbe.load("")
            tryCompare(Lyrics, "fullscreenBackdrop", expected, 5000)
        }

        // ms 毫秒內每秒平均更新幾次
        function updateRate(ms) {
            const before = visualizerProbe.reads()
            const started = Date.now()
            wait(ms)
            return (visualizerProbe.reads() - before) * 1000 / (Date.now() - started)
        }

        function test_ac32_3_visualizer_at_most_30_per_second() {
            Visualizer.setMode("spectrum")
            visualizerProbe.setSignal("ok")
            tryVerify(() => updateRate(500) > 31, 5000, "沒有上限時跟著畫面更新")

            visualizerProbe.setDeferring(true)
            compare(LowInterference.frameRateLimit, 30)
            // 量 2 秒取平均：只看 1 秒時，頭尾剛好各多算一次就會是 31
            const limited = updateRate(2000)
            verify(limited <= 30, "每秒 " + limited + " 次")
            verify(limited > 5, "有在更新：每秒 " + limited + " 次")

            visualizerProbe.setDeferring(false)
            tryVerify(() => updateRate(500) > 31, 5000, "解除後自己恢復")
        }

        function test_ac32_3_visualizer_stop_conditions_apply_to_both() {
            const band = root.find(page, "fsVisualizer")
            const byName = name => Array.from(band.resources).find(item => item.objectName === name)
            const frames = byName("fsVisualizerFrames")
            const timer = byName("fsVisualizerLimitTimer")
            verify(frames)
            verify(timer)
            // 沒在播放時兩個都不跑（T-238，見 tst_fullscreen_look）：這裡看的是播放中的條件
            visualizerProbe.setSignal("ok")
            for (const limited of [false, true]) {
                visualizerProbe.setDeferring(limited)
                Visualizer.setMode("off")
                verify(!frames.running && !timer.running, "模式關閉")
                Visualizer.setMode("waveform")
                compare(frames.running, !limited)
                compare(timer.running, limited)
                page.visible = false
                verify(!frames.running && !timer.running, "頁面看不到")
                page.visible = true
                compare(frames.running, !limited)
                compare(timer.running, limited)
            }
        }

        function test_ac32_3_transitions_jump_when_limited() {
            loadSynced()
            visualizerProbe.setDeferring(true)
            // 控制列：藏起來再出現，兩次都直接到位
            hideBars()
            page.wake()
            compare(topBar.opacity, 1)
            compare(bottomBar.opacity, 1)
            // 歌詞：全螢幕直接到位，歌詞面板照舊平滑捲動
            const before = lyrics.contentY
            const panelBefore = panelLyrics.contentY
            fakePlayback.tick(9500)
            compare(lyrics.activeLine, 8)
            const jumped = lyrics.contentY
            verify(jumped > before)
            compare(panelLyrics.contentY, panelBefore)
            tryVerify(() => panelLyrics.contentY > panelBefore, 2000)
            wait(Theme.motionPanel + 150)
            compare(lyrics.contentY, jumped)
            // 換歌底色
            changeCover("ff0000", "#240f0f")
            verify(Qt.colorEqual(backdrop.color, "#240f0f"))
            changeCover("0000ff", "#0f0f24")
            verify(Qt.colorEqual(backdrop.color, "#0f0f24"))
        }

        function test_ac32_3_running_transitions_finish_when_limit_starts() {
            changeCover("ff0000", "#240f0f")
            tryVerify(() => Qt.colorEqual(backdrop.color, "#240f0f"), 3000)
            loadSynced()
            hideBars()

            // 控制列淡入中
            page.wake()
            verify(topBar.opacity < 1)
            verify(bottomBar.opacity < 1)
            // 歌詞捲動中
            const before = lyrics.contentY
            fakePlayback.tick(9500)
            compare(lyrics.contentY, before)
            visualizerProbe.setDeferring(true)
            compare(topBar.opacity, 1)
            compare(bottomBar.opacity, 1)
            const jumped = lyrics.contentY
            verify(jumped > before)

            // 底色過渡中
            visualizerProbe.setDeferring(false)
            changeCover("0000ff", "#0f0f24")
            verify(!Qt.colorEqual(backdrop.color, "#0f0f24"))
            visualizerProbe.setDeferring(true)
            verify(Qt.colorEqual(backdrop.color, "#0f0f24"))

            // 解除後停在原處，之後的轉場照舊有過渡
            visualizerProbe.setDeferring(false)
            wait(100)
            compare(topBar.opacity, 1)
            verify(Qt.colorEqual(backdrop.color, "#0f0f24"))
            hideBars()
            page.wake()
            verify(topBar.opacity < 1)
            verify(bottomBar.opacity < 1)
            tryCompare(topBar, "opacity", 1, 2000)
            tryCompare(bottomBar, "opacity", 1, 2000)
            changeCover("ff0000", "#240f0f")
            verify(!Qt.colorEqual(backdrop.color, "#240f0f"))
            tryVerify(() => Qt.colorEqual(backdrop.color, "#240f0f"), 3000)
        }
    }
}
