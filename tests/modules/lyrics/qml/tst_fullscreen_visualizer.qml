import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lyr

// 全螢幕視覺化（US-23，S-15「視覺化」、S-16 第 4 項，T-164）：預設關閉、關閉時沒有橫帶（版面同 v1.3）、
// 上列的「視覺化」按鈕與浮層（選了立即生效、不自動關）、V 鍵循環、頻譜條與波形照資料畫、暫停停住、
// 停止清空、DSD 直通的文字、頁面看不到時取消讀者、設定頁「全螢幕視覺化」與重新啟動後保留（AC-23-1、
// AC-23-2、AC-23-4）。資料來自單例 Visualizer，輸出監看是假的（visualizerProbe）。
Item {
    id: root
    width: 1600
    height: 900

    property bool fullscreenOpen: true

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
    function findAll(item, name, out) {
        if (!item)
            return out
        if (item.objectName === name)
            out.push(item)
        const kids = item.children
        for (let i = 0; i < kids.length; ++i)
            findAll(kids[i], name, out)
        return out
    }
    function findText(item, text) {
        if (!item)
            return null
        if (item.text === text && item.clicked !== undefined)
            return item
        const kids = item.children
        for (let i = 0; i < kids.length; ++i) {
            const found = findText(kids[i], text)
            if (found)
                return found
        }
        return null
    }

    Binding {
        target: ThemeController
        property: "fullscreen"
        value: root.fullscreenOpen
    }
    Binding {
        target: ThemeController
        property: "fullscreenTheme"
        value: page.fullscreenTheme
    }

    FullscreenPage {
        id: page
        anchors.fill: parent
        visible: root.fullscreenOpen
    }

    Rectangle {
        id: settingsFrame
        visible: !root.fullscreenOpen
        width: 720 + 2 * Theme.space6
        height: settingsSection.implicitHeight + 2 * Theme.space6
        color: Theme.bg

        LyricsSettingsSection {
            id: settingsSection
            x: Theme.space6
            y: Theme.space6
            width: 720
        }
    }

    TestCase {
        name: "FullscreenVisualizer"
        when: windowShown

        function grab(item, name) {
            let saved = false
            item.grabToImage(result => { saved = result.saveToFile(shotDir + "/" + name + ".png") })
            tryVerify(() => saved, 3000)
        }
        function maxBar() {
            const bars = root.findAll(page, "fsVisualizerBar", [])
            return Math.max(...bars.map(bar => bar.height))
        }

        function init() {
            root.fullscreenOpen = true
            ThemeController.mode = "void"
            Lyrics.setFullscreenTheme("dark")
            Visualizer.setMode("off")
            visualizerProbe.setSignal("stopped")
            page.idleDelay = 3000
            page.wake()
            page.forceActiveFocus()
        }

        function cleanupTestCase() {
            Visualizer.setMode("off")
            visualizerProbe.setSignal("stopped")
            root.fullscreenOpen = false
            ThemeController.mode = "system"
        }

        function test_a_off_by_default_keeps_v13_layout() {
            compare(Visualizer.mode, "off")
            compare(visualizerProbe.reloadedMode(), "off")
            const band = root.find(page, "fsVisualizer")
            verify(band)
            verify(!band.visible)
            // 中段＝上下兩列之間（和 v1.3 相同）
            const middle = root.find(page, "fsMiddle")
            compare(middle.height, page.height - (Theme.space12 + Theme.space4) - Theme.space24)
            compare(visualizerProbe.readers(), 0)
        }

        function test_b_button_and_popover() {
            const button = root.find(page, "fsVisualizerButton")
            verify(button)
            compare(button.iconName, "visualizer")
            compare(button.text, "視覺化")
            compare(button.width, 24)
            const theme = root.find(page, "fsThemeButton")
            verify(button.x + button.width <= theme.x, "視覺化按鈕要在主題切換鈕左邊")
            mouseClick(button)
            verify(button.popover.opened)
            const mode = button.popover.contentItem
            const spectrum = root.findText(mode, "頻譜條")
            verify(spectrum)
            mouseClick(spectrum)
            compare(Visualizer.mode, "spectrum")
            compare(visualizerProbe.storedMode(), "spectrum")
            // 選了立即生效、浮層不自動關
            verify(button.popover.opened)
            const band = root.find(page, "fsVisualizer")
            verify(band.visible)
            compare(band.height, Math.round(900 * 0.12))
            compare(visualizerProbe.readers(), 1)
            const middle = root.find(page, "fsMiddle")
            compare(middle.height, page.height - (Theme.space12 + Theme.space4) - Theme.space24 - band.height)
            mouseClick(root.findText(mode, "波形"))
            compare(Visualizer.mode, "waveform")
            verify(button.popover.opened)
            mouseClick(root.findText(mode, "關閉"))
            compare(Visualizer.mode, "off")
            verify(!band.visible)
            compare(visualizerProbe.readers(), 0)
            // 浮層開著時上下兩列保持顯示；Esc 關閉
            keyClick(Qt.Key_Escape)
            verify(!button.popover.opened)
        }

        function test_c_v_key_cycles() {
            keyClick(Qt.Key_V)
            compare(Visualizer.mode, "spectrum")
            keyClick(Qt.Key_V)
            compare(Visualizer.mode, "waveform")
            keyClick(Qt.Key_V)
            compare(Visualizer.mode, "off")
            // 帶組合鍵的 V 不接
            keyClick(Qt.Key_V, Qt.ControlModifier)
            compare(Visualizer.mode, "off")
            const hints = root.find(page, "fsKeyHints").text
            verify(hints.indexOf("V 視覺化") >= 0)
            verify(hints.indexOf("V 視覺化") < hints.indexOf("T 深淺色"))
        }

        function test_d_spectrum_draws_and_band_height_limits() {
            Visualizer.setMode("spectrum")
            const band = root.find(page, "fsVisualizer")
            // 登記後還沒有資料：只有基線，沒有錯誤訊息
            verify(root.find(page, "fsVisualizerBaseline").visible)
            compare(maxBar(), 0)
            verify(!root.find(page, "fsVisualizerDsd").visible)
            visualizerProbe.setSignal("ok")
            tryVerify(() => maxBar() > band.height / 2, 3000)
            const bars = root.findAll(page, "fsVisualizerBar", [])
            compare(bars.length, 64)
            verify(Qt.colorEqual(bars[0].color, Theme.fsInkMuted))
            grab(page, "fullscreen-visualizer-spectrum-dark")
            Lyrics.setFullscreenTheme("light")
            verify(Qt.colorEqual(bars[0].color, Theme.fsInkMuted))
            wait(100)
            grab(page, "fullscreen-visualizer-spectrum-light")
            // 高＝視窗高 12%，64～160
            root.height = 400
            compare(band.height, 64)
            root.height = 2160
            compare(band.height, 160)
            root.height = 900
        }

        function test_e_waveform_draws() {
            Visualizer.setMode("waveform")
            const wave = root.find(page, "fsVisualizerWave")
            verify(!wave.visible) // 沒有資料時不畫零線
            visualizerProbe.setSignal("ok")
            tryVerify(() => wave.visible, 3000)
            compare(wave.points.length, 256)
            grab(page, "fullscreen-visualizer-waveform-dark")
        }

        function test_f_pause_freezes_stop_clears() {
            Visualizer.setMode("spectrum")
            visualizerProbe.setSignal("ok")
            tryVerify(() => maxBar() > 0, 3000)
            visualizerProbe.setSignal("paused")
            tryCompare(Visualizer, "state", "paused", 2000)
            const frozen = maxBar()
            verify(frozen > 0)
            wait(400) // 超過回落時間也不動
            compare(maxBar(), frozen)
            visualizerProbe.setSignal("stopped")
            tryCompare(Visualizer, "state", "stopped", 2000)
            tryVerify(() => maxBar() === 0, 2000)
            verify(root.find(page, "fsVisualizerBaseline").visible)
        }

        function test_g_dsd_text() {
            Visualizer.setMode("spectrum")
            visualizerProbe.setSignal("ok")
            tryVerify(() => maxBar() > 0, 3000)
            const text = root.find(page, "fsVisualizerDsd")
            visualizerProbe.setSignal("dsd")
            tryVerify(() => text.visible, 2000)
            compare(text.text, "DSD 直通時無法顯示")
            verify(!root.find(page, "fsVisualizerBars").visible)
            grab(page, "fullscreen-visualizer-dsd-dark")
            visualizerProbe.setSignal("converterDsd")
            wait(100)
            verify(text.visible)
            // 轉成 PCM（或換回 PCM 曲目）照常畫
            visualizerProbe.setSignal("ok")
            tryVerify(() => !text.visible, 2000)
            tryVerify(() => maxBar() > 0, 3000)
            Visualizer.setMode("waveform")
            visualizerProbe.setSignal("dsd")
            tryVerify(() => text.visible, 2000)
            verify(!root.find(page, "fsVisualizerWave").visible)
        }

        function test_h_hidden_page_releases_reader() {
            Visualizer.setMode("waveform")
            compare(visualizerProbe.readers(), 1)
            root.fullscreenOpen = false
            compare(visualizerProbe.readers(), 0)
            root.fullscreenOpen = true
            compare(visualizerProbe.readers(), 1)
        }

        function test_i_settings_section() {
            root.fullscreenOpen = false
            const control = root.find(settingsSection, "lyricsVisualizer")
            verify(control)
            compare(control.label, "全螢幕視覺化")
            compare(control.model.map(o => o.text), ["關閉", "頻譜條", "波形"])
            compare(control.currentIndex, 0)
            // 排在「全螢幕主題」之後
            const theme = root.find(settingsSection, "lyricsFullscreenTheme")
            verify(control.mapToItem(settingsSection, 0, 0).y > theme.mapToItem(settingsSection, 0, 0).y)
            control.activated(2)
            compare(Visualizer.mode, "waveform")
            compare(control.currentIndex, 2)
            compare(visualizerProbe.reloadedMode(), "waveform") // 重新啟動後保留
            // 全螢幕頁上改的也對回來
            Visualizer.setMode("spectrum")
            compare(control.currentIndex, 1)
            Visualizer.setMode("off")
            compare(control.currentIndex, 0)
            ThemeController.mode = "void"
            wait(50)
            grab(settingsFrame, "settings-lyrics-visualizer-void")
            ThemeController.mode = "paper"
            wait(Theme.motionState + 100)
            grab(settingsFrame, "settings-lyrics-visualizer-paper")
        }
    }
}
