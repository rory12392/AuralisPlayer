import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lyr

// 全螢幕的新外觀（US-37，T-238）：寬體字只給曲名（AC-37-2）；警告色的狀態標籤不直接疊在封面底色上；
// 最小視窗 960×640、長曲名、長藝人名、長輸出說明時互不重疊；鍵盤的焦點順序；暫停、停止、視窗縮小時
// 視覺化不再推進畫面，減少動態時轉場直接到位（AC-37-7）。
Item {
    id: root
    width: 1600
    height: 900

    readonly property string longText: "很長很長的名字，長到這一列一定放不下 A Very Long Name ".repeat(6)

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
            text += "[00:" + (i + 1 < 10 ? "0" : "") + (i + 1) + ".00]外觀第 " + (i + 1) + " 行\n"
        return text
    }

    Binding {
        target: ThemeController
        property: "fullscreen"
        value: true
    }
    Binding {
        target: ThemeController
        property: "fullscreenTheme"
        value: page ? page.fullscreenTheme : "dark"
    }

    property Item page: null
    Component {
        id: pageComponent
        FullscreenPage {
            anchors.fill: parent
        }
    }

    TestCase {
        name: "FullscreenLook"
        when: windowShown

        function part(name) {
            const item = root.find(root.page, name)
            verify(item, name)
            return item
        }
        function rect(name) {
            const item = part(name)
            return item.mapToItem(root.page, 0, 0, item.width, item.height)
        }
        function loadSynced() {
            lyricsProbe.load(root.syncedText())
            // 載入要寫測試資料庫，電腦同時在建置時曾經超過 5 秒
            tryCompare(Lyrics, "state", "synced", 15000)
            verify(root.page.showLyrics)
            wait(50) // 換歌後清單會再對齊一次（Qt.callLater），等它做完才量位置
        }
        // 視覺化用來推進畫面的兩個來源（一般與暫緩時）有沒有在跑
        function driving() {
            const list = Array.from(part("fsVisualizer").resources)
            return list.find(item => item.objectName === "fsVisualizerFrames").running
                || list.find(item => item.objectName === "fsVisualizerLimitTimer").running
        }

        // 每一項用新的頁面：有的測試直接改文字，會斷開繫結
        function init() {
            lyricsProbe.setReduceMotion(false)
            visualizerProbe.setDeferring(false)
            root.width = 1600
            root.height = 900
            fakePlayback.reset(3, 0)
            fakePlayback.setOutput("WASAPI 獨占", [], "")
            fakePlayback.tick(0)
            Lyrics.setFullscreenTheme("dark")
            Visualizer.setMode("off")
            visualizerProbe.setSignal("stopped")
            root.page = pageComponent.createObject(root, { idleDelay: 60000 })
            root.page.forceActiveFocus()
            tryCompare(part("fsArtistAlbum"), "text", "全螢幕藝人　全螢幕專輯", 5000)
        }
        function cleanup() {
            lyricsProbe.setReduceMotion(false)
            visualizerProbe.setDeferring(false)
            Visualizer.setMode("off")
            visualizerProbe.setSignal("stopped")
            const old = root.page
            root.page = null
            old.destroy()
            wait(0)
        }

        function test_ac37_2_wide_font_only_for_title() {
            const wide = Theme.title.family
            verify(wide !== Theme.body.family)
            compare(part("fsTitle").font.family, wide)
            const artist = part("fsArtistAlbum")
            compare(artist.font.family, Theme.body.family)
            compare(artist.font.pixelSize, Theme.textHeading) // 字級不變
            compare(artist.color, Theme.inkMuted)
            for (const name of ["fsTopLabel", "fsKeyHints", "fsPosition", "fsDuration", "fsOutputText"])
                verify(part(name).font.family !== wide, name)
        }

        function test_ac37_2_signal_tag_has_plain_background() {
            fakePlayback.setOutput("WASAPI 獨占", [], "裝置被其他程式使用中")
            const tag = part("fsStatusTag")
            compare(tag.variant, "signal")
            const back = part("fsStatusBack")
            verify(back.visible)
            const covers = () => {
                const b = rect("fsStatusBack")
                const t = rect("fsStatusTag")
                return b.x < t.x && b.y < t.y && b.x + b.width > t.x + t.width && b.y + b.height > t.y + t.height
            }
            verify(covers())
            for (const theme of ["dark", "light"]) {
                Lyrics.setFullscreenTheme(theme)
                verify(Qt.colorEqual(back.color, Theme.bg), theme)
            }
            // 其他狀態照舊直接放在底色上
            fakePlayback.setOutput("WASAPI 獨占", [], "")
            verify(!back.visible)
        }

        function test_ac37_2_small_window_long_text_no_overlap() {
            part("fsTitle").text = root.longText
            part("fsArtistAlbum").text = root.longText
            for (const size of [[960, 640], [1280, 720], [1600, 900]]) {
                root.width = size[0]
                root.height = size[1]
                for (const mode of ["off", "spectrum"]) {
                    Visualizer.setMode(mode)
                    wait(0)
                    verify(waitForPolish(part("fsInfo")))
                    const label = size[0] + "×" + size[1] + " " + mode + "："
                    compare(part("fsTitle").lineCount, 2, label + "曲名要是兩行")
                    compare(part("fsArtistAlbum").lineCount, 1, label + "藝人列只有一行")
                    const top = rect("fsTopBar")
                    const cover = rect("fsCover")
                    const title = rect("fsTitle")
                    const artist = rect("fsArtistAlbum")
                    const middle = rect("fsMiddle")
                    verify(cover.y >= top.y + top.height, label + "封面上緣 " + cover.y + " 頂到上列")
                    verify(cover.y + cover.height <= title.y, label + "封面和曲名重疊")
                    verify(title.y + title.height <= artist.y, label + "曲名和藝人列重疊")
                    verify(artist.y + artist.height <= middle.y + middle.height,
                           label + "藝人列下緣 " + (artist.y + artist.height) + " 超出中段 " + (middle.y + middle.height))
                    const topLabel = rect("fsTopLabel")
                    verify(topLabel.x + topLabel.width < rect("fsKeyHints").x, label + "上列文字重疊")
                }
            }
        }

        function test_ac37_2_small_window_long_output_keeps_progress() {
            root.width = 960
            root.height = 640
            fakePlayback.setOutput("WASAPI 共享", ["ReplayGain 已套用", "音量 85%", "等化器", "經 Windows 混音"], "")
            tryVerify(() => part("fsOutputText").text.indexOf("WASAPI 共享") > 0, 5000)
            wait(0)
            const progress = rect("fsProgress")
            const duration = rect("fsDuration")
            const output = rect("fsOutputText")
            const tag = rect("fsStatusTag")
            verify(progress.width >= Theme.space24, "進度條只剩 " + progress.width)
            verify(progress.x + progress.width <= duration.x)
            verify(duration.x + duration.width <= output.x)
            verify(output.x + output.width <= tag.x)
            verify(tag.x + tag.width <= root.width - Theme.space12 + 1)
        }

        // 下列拆成自己的檔之後，焦點順序與按鍵照舊
        function test_ac37_9_focus_order_and_keys() {
            loadSynced()
            root.page.forceActiveFocus()
            for (const name of ["fsLyrics", "fsVisualizerButton", "fsThemeButton", "fsProgress"]) {
                keyClick(Qt.Key_Tab)
                verify(part(name).activeFocus, "Tab 應該到 " + name)
            }
            keyClick(Qt.Key_Backtab)
            verify(part("fsThemeButton").activeFocus)
            keyClick(Qt.Key_Tab)
            // 進度條有焦點：左右鍵跳轉、空白鍵與 V、T 照樣有用、上下兩列保持顯示
            fakePlayback.tick(60000)
            keyClick(Qt.Key_Left)
            verify(fakePlayback.calls.indexOf("seek 55000") >= 0)
            verify(fakePlayback.calls.indexOf("previous") < 0)
            keyClick(Qt.Key_Space)
            verify(fakePlayback.isPlaying)
            keyClick(Qt.Key_V)
            compare(Visualizer.mode, "spectrum")
            keyClick(Qt.Key_T)
            compare(Lyrics.fullscreenTheme, "light")
            root.page.idleDelay = 50
            root.page.wake()
            tryVerify(() => root.page.idle, 2000)
            verify(root.page.controlsShown)
            root.page.forceActiveFocus()
            verify(!root.page.controlsShown)
        }

        function test_ac37_7_paused_visualizer_stops_driving() {
            for (const limited of [false, true]) {
                visualizerProbe.setDeferring(limited)
                Visualizer.setMode("spectrum")
                visualizerProbe.setSignal("ok")
                tryCompare(Visualizer, "state", "active", 3000)
                verify(driving())
                visualizerProbe.setSignal("paused")
                tryCompare(Visualizer, "state", "paused", 3000)
                tryVerify(() => !driving(), 1000, "暫停後還在推進畫面")
                const reads = visualizerProbe.reads()
                wait(200)
                compare(visualizerProbe.reads(), reads)
                verify(Visualizer.spectrumLevels.some(level => level > 0), "暫停時停住最後一格")
                // 暫停中按停止：清空，之後也不再推進
                visualizerProbe.setSignal("stopped")
                tryCompare(Visualizer, "state", "stopped", 1000)
                verify(Visualizer.spectrumLevels.every(level => level === 0))
                verify(!driving())
                // 再播放：自己接回
                visualizerProbe.setSignal("ok")
                verify(driving())
                tryVerify(() => Visualizer.spectrumLevels.some(level => level > 0), 3000)
            }
        }

        function test_ac37_7_minimized_window_stops_driving() {
            Visualizer.setMode("spectrum")
            visualizerProbe.setSignal("ok")
            tryVerify(() => driving(), 1000)
            const window = root.Window.window
            window.visibility = Window.Minimized
            tryVerify(() => !driving(), 1000, "視窗縮小後還在推進畫面")
            window.visibility = Window.Windowed
            tryVerify(() => driving(), 1000)
        }

        function test_ac37_7_reduce_motion_jumps() {
            loadSynced()
            lyricsProbe.setReduceMotion(true)
            compare(Theme.motionPanel, 0)
            const list = part("fsLyrics")
            const before = list.contentY
            fakePlayback.tick(9500)
            compare(list.activeLine, 8)
            const jumped = list.contentY
            verify(jumped > before)
            wait(100)
            compare(list.contentY, jumped)
            root.page.idleDelay = 50
            root.page.wake()
            tryVerify(() => root.page.idle, 2000)
            compare(part("fsTopBar").opacity, 0)
            compare(part("fsBottomBar").opacity, 0)
            root.page.idleDelay = 60000
            root.page.wake()
            compare(part("fsTopBar").opacity, 1)
            compare(part("fsBottomBar").opacity, 1)
            lyricsProbe.setNextCover("ff0000")
            lyricsProbe.load("")
            tryCompare(Lyrics, "fullscreenBackdrop", "#240f0f", 5000)
            verify(Qt.colorEqual(part("fsBackdrop").color, "#240f0f"))
        }
    }
}
