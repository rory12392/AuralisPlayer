import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lyr

// 迷你播放器（S-19，US-24，T-165）：400×128 無框視窗；尚未播放、暫停、播放中、有同步歌詞、
// 沒有同步歌詞（歌詞列留空、版面不動）；置頂切換寫 LYR/mini/topmost；記住的位置不在螢幕內時
// 回主螢幕右下角；Ctrl+M、Alt+F4、「回到主視窗」都回主視窗；空白鍵、Ctrl+←／→ 同主視窗；
// Tab 順序。替代視窗的建立與隱藏是核心的事（tst_window_mode），這裡用 miniProbe 直接把核心的
// 視窗模式登記成本視窗、切到替代視窗，看本視窗呼叫 WindowMode.showMain() 之後回到主視窗。
Item {
    id: root
    width: 400
    height: 200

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

    Component {
        id: miniComponent
        MiniPlayerWindow {}
    }

    TestCase {
        name: "MiniPlayer"
        when: windowShown

        property var mini: null

        function part(name) {
            return root.find(mini.contentItem, name)
        }

        function grab(name) {
            wait(Theme.motionTint + 100) // 換主題後按鈕底色的過渡跑完再截
            let saved = false
            mini.contentItem.grabToImage(result => { saved = result.saveToFile(shotDir + "/" + name + ".png") })
            tryVerify(() => saved, 3000)
        }

        function initTestCase() {
            mini = miniComponent.createObject(root)
            verify(mini)
            mini.show()
            tryVerify(() => mini.visible, 2000)
        }

        function cleanupTestCase() {
            ThemeController.mode = "system"
            mini.destroy()
        }

        function init() {
            ThemeController.mode = "void"
            MiniPlayerSettings.setTopmost(true)
            lyricsProbe.setOnline(false)
            fakePlayback.resetPaused(3, 0)
            fakePlayback.tick(0)
        }

        function activate() {
            mini.requestActivate()
            tryVerify(() => mini.active, 2000)
            part("miniContent").forceActiveFocus()
        }

        function test_a_window() {
            compare(mini.width, 400)
            compare(mini.height, 128)
            compare(mini.minimumWidth, 400)
            compare(mini.maximumHeight, 128)
            verify(mini.flags & Qt.FramelessWindowHint)
            verify(mini.flags & Qt.WindowStaysOnTopHint)
            compare(part("miniCover").size, 104)
            // 沒有進度條與音量（AC-24-2）
            compare(root.find(mini.contentItem, "volumeSlider"), null)
            compare(root.find(mini.contentItem, "seekSlider"), null)
        }

        function test_b_idle() {
            fakePlayback.reset(3, 0) // 已停止
            compare(part("miniTitle").text, "尚未播放")
            compare(part("miniArtist").text, "")
            compare(part("miniLyric").text, "")
            verify(part("miniPlay").enabled) // 佇列不空時播放鍵可按
            compare(mini.title, "AuralisPlayer")
            fakePlayback.reset(0, -1) // 沒有曲目
            compare(part("miniTitle").text, "尚未播放")
            verify(!part("miniPlay").enabled)
            ThemeController.mode = "paper"
            grab("t-165-mini-idle-paper")
        }

        function test_c_paused_and_playing() {
            compare(part("miniTitle").text, "全螢幕曲名 0")
            compare(part("miniArtist").text, "全螢幕藝人")
            compare(part("miniPlay").text, "播放")
            compare(part("miniPlay").iconName, "play")
            mouseClick(part("miniPlay"))
            verify(fakePlayback.isPlaying)
            compare(part("miniPlay").text, "暫停")
            compare(mini.title, "全螢幕曲名 0 - 全螢幕藝人 — AuralisPlayer")
            mouseClick(part("miniNext"))
            verify(fakePlayback.calls.indexOf("next") >= 0)
            mouseClick(part("miniPrevious"))
            verify(fakePlayback.calls.indexOf("previous") >= 0)
        }

        function test_d_synced_lyric_line() {
            lyricsProbe.load("[00:01.00]第一行\n[00:02.00]第二行")
            tryVerify(() => Lyrics.state === "synced", 15000)
            fakePlayback.tick(500)
            compare(part("miniLyric").text, "") // 第一行之前
            fakePlayback.tick(1500)
            compare(part("miniLyric").text, "第一行")
            fakePlayback.tick(2500)
            compare(part("miniLyric").text, "第二行")
            grab("t-165-mini-synced-void")
            ThemeController.mode = "paper"
            grab("t-165-mini-synced-paper")
        }

        function test_e_no_synced_lyrics_keeps_layout() {
            lyricsProbe.load("[00:01.00]第一行")
            tryVerify(() => Lyrics.state === "synced", 15000)
            fakePlayback.tick(1500)
            const lyricY = part("miniLyric").y
            const playY = part("miniPlay").y
            // 純文字（沒有時間軸）與沒有歌詞時這一列留空、其他列位置不動
            lyricsProbe.load("純文字歌詞")
            tryVerify(() => Lyrics.state === "plain", 15000)
            compare(part("miniLyric").text, "")
            compare(part("miniLyric").y, lyricY)
            compare(part("miniPlay").y, playY)
            lyricsProbe.load("")
            tryVerify(() => Lyrics.state === "none", 15000)
            compare(part("miniLyric").text, "")
            compare(mini.height, 128)
            grab("t-165-mini-nolyrics-void")
            ThemeController.mode = "paper"
            grab("t-165-mini-nolyrics-paper")
        }

        function test_f_topmost_toggle_writes_setting() {
            const pin = part("miniPin")
            compare(pin.iconName, "pin")
            compare(pin.text, "取消置頂")
            verify(pin.checked)
            mouseClick(pin)
            verify(!MiniPlayerSettings.topmost)
            compare(miniProbe.setting("mini/topmost"), false)
            verify(!(mini.flags & Qt.WindowStaysOnTopHint))
            verify(mini.flags & Qt.FramelessWindowHint)
            compare(pin.text, "置頂")
            verify(!pin.checked)
            mouseClick(pin)
            verify(MiniPlayerSettings.topmost)
            compare(miniProbe.setting("mini/topmost"), true)
            verify(mini.flags & Qt.WindowStaysOnTopHint)
        }

        function test_g_offscreen_position_goes_bottom_right() {
            const s = Application.screens[0]
            const expectX = s.virtualX + s.width - Theme.space6 - mini.width
            const expectY = s.virtualY + s.height - Theme.space6 - mini.height
            MiniPlayerSettings.savePosition(-5000, -5000)
            mini.placeOnScreen()
            compare(mini.x, expectX)
            compare(mini.y, expectY)
            // 在螢幕內的位置照用，移動後（停一下）寫回設定
            MiniPlayerSettings.savePosition(s.virtualX + 10, s.virtualY + 20)
            mini.placeOnScreen()
            compare(mini.x, s.virtualX + 10)
            compare(mini.y, s.virtualY + 20)
            mini.x = s.virtualX + 30
            tryVerify(() => {
                const saved = miniProbe.setting("mini/geometry")
                return saved !== undefined && saved.x === s.virtualX + 30 && saved.y === s.virtualY + 20
            }, 3000)
        }

        function test_h_back_to_main() {
            // 「回到主視窗」
            verify(miniProbe.enterMini())
            mouseClick(part("miniMainWindow"))
            verify(!WindowMode.alternate)
            // Ctrl+M
            verify(miniProbe.enterMini())
            activate()
            keyClick(Qt.Key_M, Qt.ControlModifier)
            verify(!WindowMode.alternate)
            // Alt+F4：回主視窗，不結束程式
            verify(miniProbe.enterMini())
            activate()
            keyClick(Qt.Key_F4, Qt.AltModifier)
            verify(!WindowMode.alternate)
        }

        function test_i_keys_like_main_window() {
            activate()
            keyClick(Qt.Key_Space)
            verify(fakePlayback.isPlaying)
            keyClick(Qt.Key_Space)
            verify(!fakePlayback.isPlaying)
            keyClick(Qt.Key_Right, Qt.ControlModifier)
            verify(fakePlayback.calls.indexOf("next") >= 0)
            keyClick(Qt.Key_Left, Qt.ControlModifier)
            verify(fakePlayback.calls.indexOf("previous") >= 0)
        }

        function test_j_tab_order() {
            activate()
            const order = ["miniPin", "miniMainWindow", "miniPrevious", "miniPlay", "miniNext", "miniPin"]
            for (let i = 0; i < order.length; ++i) {
                keyClick(Qt.Key_Tab)
                verify(part(order[i]).activeFocus, "第 " + (i + 1) + " 次 Tab 應該在 " + order[i])
            }
        }
    }
}
