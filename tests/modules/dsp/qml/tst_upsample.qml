import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Dsp

// 升頻的畫面（S-16 第 3a 項「升頻」、S-14 升頻那一列，T-134）：設定頁與輸出面板兩處同步、
// 上限取樣率、兩個以上外掛時的擇一、外掛不可用的原因與「外掛設定」、上次選的沒載入、
// 狀態行的幾種情況（含 PCM 轉 DSD，T-154）、外掛出錯時兩處一起取消勾選與通知列；等化器改了會請引擎重做（AC-21-6）。
// upProbe.restart 模擬下一次啟動（已載入的外掛、外掛清單的狀態、設定）。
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

    Button { id: start; text: "起點" }

    Rectangle {
        id: settingsFrame
        y: 40
        width: 680
        height: 900
        color: Theme.bg

        UpsampleBlock {
            id: settings
            width: 680
        }
    }

    Rectangle {
        id: panelFrame
        x: 800
        y: 40
        width: 680
        height: panel.implicitHeight + 2 * Theme.space6
        color: Theme.surface

        DspPanelSection {
            id: panel
            x: Theme.space6
            y: Theme.space6
            width: 680 - 2 * Theme.space6
        }
    }

    TestCase {
        name: "Upsample"
        when: windowShown

        function settingsBox() { return find(settings, "upsampleEnabled") }
        function panelBox() { return find(panel, "dspPanelUpsampleEnabled") }
        function status() { return find(settings, "upsampleStatus") }
        function panelStatus() { return find(panel, "dspPanelUpsampleStatus") }

        function init() {
            upProbe.restart(["official"], "enabled", false, "")
            start.forceActiveFocus()
        }

        // 發佈版的樣子：只有官方的一個（沒有「升頻外掛」那一列）、預設關閉；兩處一邊改另一邊跟著變
        function test_a_toggleSyncsBothWays() {
            verify(!find(settings, "upsamplePluginRow").visible)
            verify(!find(settings, "upsampleUnavailable").visible)
            verify(settingsBox().enabled && panelBox().enabled)
            verify(!settingsBox().checked && !panelBox().checked)
            verify(!status().visible)
            verify(!upProbe.hasConverter())
            mouseClick(panelBox())
            verify(Upsample.enabled)
            verify(settingsBox().checked)
            verify(upProbe.hasConverter())
            compare(upProbe.converterName(), "升頻（libsoxr）")
            mouseClick(settingsBox())
            verify(!Upsample.enabled)
            verify(!panelBox().checked)
            verify(!upProbe.hasConverter())
            settingsBox().forceActiveFocus()
            keyClick(Qt.Key_Space)
            verify(panelBox().checked)
            compare(panelBox().Accessible.name, "開啟升頻")
        }

        // 上限取樣率預設 384 kHz；改了立即換一個新的轉換器
        function test_b_maxRate() {
            const rates = find(settings, "upsampleMaxRate")
            compare(rates.currentIndex, 1)
            compare(rates.model[0].text, "192 kHz")
            compare(rates.model[2].text, "768 kHz")
            Upsample.enabled = true
            compare(upProbe.maxRate(), 384000)
            rates.choose(2)
            compare(Upsample.maxRateIndex, 2)
            compare(upProbe.maxRate(), 768000)
            rates.choose(0)
            compare(upProbe.maxRate(), 192000)
        }

        // 外掛不可用：兩處的開關停用、寫原因（依核心的外掛狀態，T-183），「外掛設定」捲到外掛分區（AC-20-0）
        function test_c_unavailableReasons() {
            const cases = [
                ["disabled", "升頻外掛已停用，可以在「外掛」分區啟用。", "升頻外掛已停用"],
                ["version", "升頻外掛版本不符，請重新安裝主程式。", "升頻外掛版本不符"],
                ["initFailed", "升頻外掛初始化失敗，已停用。", "升頻外掛初始化失敗"],
                ["suspectedCrash", "升頻外掛疑似造成當掉，已停用。", "升頻外掛疑似造成當掉"],
                ["fileChanged", "升頻外掛檔案已變更，未載入。", "升頻外掛檔案已變更"],
                ["file", "升頻外掛檔案不符或損毀。", "升頻外掛檔案不符或損毀"],
                ["", "升頻外掛檔案不符或損毀。", "升頻外掛檔案不符或損毀"],
            ]
            for (const c of cases) {
                upProbe.restart([], c[0], true, "")
                verify(!settingsBox().enabled, c[0])
                verify(!panelBox().enabled, c[0])
                verify(!settingsBox().checked && !panelBox().checked, c[0])
                verify(find(settings, "upsampleUnavailable").visible, c[0])
                compare(find(settings, "upsampleReason").text, c[1])
                compare(panelStatus().text, c[2])
                verify(!upProbe.hasConverter())
            }
            compare(find(settings, "upsampleReason").color, Theme.signal)
            upProbe.restart([], "disabled", false, "")
            compare(find(settings, "upsampleReason").color, Theme.inkMuted)
            // Column 在下一次繪製前才重新排位置：等排好再點
            waitForRendering(settings)
            let saved = false
            settingsFrame.grabToImage(r => { saved = r.saveToFile(shotDir + "/t-183-disabled.png") })
            tryVerify(() => saved, 3000)
            mouseClick(find(settings, "upsamplePluginSettings"))
            tryCompare(Navigator, "currentPage", "settings")
            compare(Navigator.params.section, "plugins")
        }

        // 兩個以上外掛時出現「升頻外掛」，選了立即生效（AC-22-1）
        function test_d_choosePlugin() {
            upProbe.restart(["official", "research"], "enabled", true, "")
            const row = find(settings, "upsamplePluginRow")
            verify(row.visible)
            const plugins = find(settings, "upsamplePlugin")
            compare(plugins.model.length, 2)
            compare(plugins.model[1].text, "研究用升頻")
            compare(plugins.currentIndex, 0)
            compare(upProbe.converterName(), "升頻（libsoxr）")
            plugins.choose(1)
            compare(Upsample.pluginIndex, 1)
            compare(upProbe.converterName(), "研究用升頻")
        }

        // 第三方升頻外掛照「升頻外掛」擇一列出，名稱後接「（第三方）」（S-16 第 3a 項，T-183）
        function test_k_thirdPartyLabel() {
            upProbe.restart(["official", "third"], "enabled", true, "")
            const plugins = find(settings, "upsamplePlugin")
            verify(find(settings, "upsamplePluginRow").visible)
            compare(plugins.model.length, 2)
            compare(plugins.model[0].text, "升頻（libsoxr）")
            compare(plugins.model[1].text, "第三方升頻（第三方）")
            plugins.choose(1)
            compare(upProbe.converterName(), "第三方升頻")
            // 選中項的底色與文字有轉場：等轉場結束再截
            wait(600)
            waitForRendering(settings)
            let saved = false
            settingsFrame.grabToImage(r => { saved = r.saveToFile(shotDir + "/t-183-third-party.png") })
            tryVerify(() => saved, 3000)
        }

        // 上次選的沒載入：升頻關閉、不自動換，狀態行說明；重新勾選才用載入的那一個
        function test_e_missingPlugin() {
            upProbe.restart(["official"], "enabled", true, "ResearchUpsampler")
            verify(settingsBox().enabled)
            verify(!settingsBox().checked && !panelBox().checked)
            verify(!upProbe.hasConverter())
            verify(status().visible)
            compare(status().text,
                    "上次選的升頻外掛「ResearchUpsampler」這次沒有載入，升頻已關閉。")
            compare(panelStatus().text, "上次選的升頻外掛這次沒有載入")
            mouseClick(settingsBox())
            verify(panelBox().checked)
            compare(upProbe.converterName(), "升頻（libsoxr）")
            verify(!status().visible)
        }

        // 狀態行：升頻中、不升頻的兩種原因；停止時不顯示、暫停時保留（核心的狀態）
        function test_f_statusLines() {
            upProbe.convert(1, 44100, 352800)
            verify(!status().visible) // 升頻關著
            Upsample.enabled = true
            compare(status().text, "目前這首 44.1 → 352.8 kHz")
            compare(panelStatus().text, "44.1 → 352.8 kHz")
            upProbe.convert(2, 384000, 384000)
            compare(status().text,
                    "目前這首不升頻：裝置與上限允許的最高取樣率（384 kHz）不高於來源")
            upProbe.convert(3, 2822400, 176400)
            compare(status().text, "目前這首不升頻：DSD 曲目不升頻")
            compare(panelStatus().text, "目前這首不升頻：DSD 曲目不升頻")
            upProbe.convert(0, 0, 0)
            verify(!status().visible)
            verify(!panelStatus().visible)
        }

        // 外掛不處理這個格式（T-197，核心 Unsupported）：設定頁與面板各自的文字，截圖留證
        function test_j_unsupportedStatus() {
            Upsample.enabled = true
            upProbe.convert(5, 44100, 44100)
            compare(status().text, "目前這首不升頻：升頻外掛不處理這個格式")
            compare(panelStatus().text, "不升頻：外掛不處理這個格式")
            let saved = 0
            settingsFrame.grabToImage(r => { if (r.saveToFile(shotDir + "/t-197-settings.png")) ++saved })
            panelFrame.grabToImage(r => { if (r.saveToFile(shotDir + "/t-197-panel.png")) ++saved })
            tryVerify(() => saved === 2, 3000)
            upProbe.convert(0, 0, 0)
            verify(!status().visible)
        }

        // PCM 轉 DSD（AC-28-5）：設定頁寫「目前這首 … （調變）」，面板只寫轉換；關閉後不顯示
        function test_i_toDsdStatus() {
            Upsample.enabled = true
            upProbe.convert(4, 44100, 5644800)
            verify(status().visible)
            compare(status().text, "目前這首 44.1 kHz → DSD128（調變）")
            verify(panelStatus().visible)
            compare(panelStatus().text, "44.1 kHz → DSD128")
            upProbe.convert(0, 0, 0)
            verify(!status().visible)
        }

        // DSD 重新調變（US-31）：外掛做不到時沒有這一列（AC-31-4）；做得到時升頻開著才能勾，
        // 勾了換一個收 DSD 的轉換器，狀態行寫三個速率，面板去掉「目前這首」（AC-31-2）
        function test_l_remodulate() {
            const row = find(settings, "upsampleRemodulateRow")
            const box = find(settings, "upsampleRemodulate")
            const note = find(settings, "upsampleRemodulateNote")
            verify(!row.visible)
            compare(row.height, 0)
            upProbe.setPluginDsd(true)
            upProbe.restart(["official"], "enabled", false, "")
            verify(row.visible)
            verify(!box.enabled && !box.checked)
            compare(box.Accessible.name, "開啟 DSD 重新調變")
            verify(note.text.endsWith("開啟後 DSD 不再是位元完美。開啟升頻後才能使用。"))
            Upsample.enabled = true
            verify(box.enabled && !box.checked)
            verify(note.text.endsWith("開啟後 DSD 不再是位元完美。"))
            verify(!upProbe.acceptsDsd())
            waitForRendering(settings)
            mouseClick(box)
            verify(box.checked && Upsample.remodulateDsd)
            verify(upProbe.acceptsDsd())
            keyClick(Qt.Key_Space)
            verify(!box.checked && !upProbe.acceptsDsd())
            keyClick(Qt.Key_Space)
            verify(box.checked)
            upProbe.convert(6, 2822400, 11289600)
            compare(status().text, "目前這首 DSD64 → PCM 352.8 kHz → DSD256（重新調變）")
            compare(panelStatus().text, "DSD64 → PCM 352.8 kHz → DSD256（重新調變）")
            verify(!panelStatus().truncated)
            // 截圖給人看（不比對）：960 與 1600 寬視窗的內容欄寬
            const shots = [[680, "960x640"], [720, "1600x900"]]
            for (const shot of shots) {
                settingsFrame.width = shot[0]
                settings.width = shot[0]
                wait(300)
                waitForRendering(settings)
                verify(box.x + box.width <= settings.width)
                let saved = false
                settingsFrame.grabToImage(r => { saved = r.saveToFile(shotDir + "/t-223-" + shot[1] + ".png") })
                tryVerify(() => saved, 3000)
            }
            settingsFrame.width = 680
            settings.width = 680
            upProbe.setPluginDsd(false)
            Upsample.refreshRemodulation()
            verify(!row.visible)
            verify(!upProbe.acceptsDsd())
        }

        // 外掛出錯（AC-20-7）：兩處一起取消勾選，通知列照規格寫，動作開設定頁的音訊處理分區
        function test_g_failure() {
            Upsample.enabled = true
            verify(settingsBox().checked && panelBox().checked)
            upProbe.fail()
            verify(!settingsBox().checked)
            verify(!panelBox().checked)
            compare(upProbe.lastNotice(),
                    "升頻發生錯誤，已關閉升頻，用原取樣率繼續播放；等化器照常。要再試時重新勾選「開啟升頻」。")
            upProbe.runNoticeAction()
            compare(Navigator.currentPage, "settings")
            compare(Navigator.params.section, "dsp")
        }

        // 等化器的開關改了會請引擎重做緩衝（AC-21-6）
        function test_h_equalizerRedo() {
            const before = upProbe.redoRequests()
            Equalizer.enabled = !Equalizer.enabled
            verify(upProbe.redoRequests() > before)
            Equalizer.enabled = false
        }
    }
}
