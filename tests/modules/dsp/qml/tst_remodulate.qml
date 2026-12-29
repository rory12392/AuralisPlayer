import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Dsp

// DSD 重新調變時的「音訊處理」（US-31，T-257）：等化器可以用（AC-31-3）、設定頁升頻段與輸出面板的
// 狀態行寫三個速率（AC-31-2）。播放狀態是假的（eqProbe.playDsd），公開版的外掛做不到重新調變。
Item {
    id: root
    width: 1600
    height: 1400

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

    // 960 寬視窗的內容欄與輸出面板都是 680
    Rectangle {
        id: settingsFrame
        width: 680
        height: settings.implicitHeight
        color: Theme.bg

        DspSettingsSection {
            id: settings
            width: 680
        }
    }

    Rectangle {
        id: panelFrame
        x: 800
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
        name: "Remodulate"
        when: windowShown

        readonly property string eqText: "依耳機或喇叭修正頻率響應。開啟後不再是位元完美。"
        readonly property string change: "DSD64 → PCM 352.8 kHz → DSD256（重新調變）"

        function init() {
            upProbe.setPluginDsd(true)
            upProbe.restart(["official"], "enabled", true, "")
            Upsample.remodulateDsd = true
        }
        function cleanup() {
            upProbe.setPluginDsd(false)
            upProbe.restart(["official"], "enabled", false, "")
        }

        // AC-31-3：重新調變時沒有「DSD 直通時無法使用」；切到直通照舊顯示，再切回來又沒有
        function test_equalizer_data() {
            return [{ tag: "remodulatedDop", direct: "dop" }, { tag: "remodulatedNative", direct: "native" }]
        }
        function test_equalizer(data) {
            const box = find(settings, "eqEnabled")
            const note = find(panel, "dspPanelEqDsdNote")
            for (let i = 0; i < 2; ++i) {
                eqProbe.playDsd(data.tag)
                verify(!note.visible)
                compare(box.description, eqText)
                verify(box.enabled)
                eqProbe.playDsd(data.direct)
                verify(note.visible)
                compare(box.description, eqText + "DSD 直通時無法使用。")
            }
        }

        // AC-31-2：深淺色各一張給人看（不比對）；文字不截斷
        function test_layout_data() {
            return [{ tag: "void", mode: "void" }, { tag: "paper", mode: "paper" }]
        }
        function test_layout(data) {
            const originalMode = ThemeController.mode
            ThemeController.overrideMode(data.mode)
            try {
                eqProbe.playDsd("remodulatedDop")
                const status = find(settings, "upsampleStatus")
                const panelStatus = find(panel, "dspPanelUpsampleStatus")
                compare(status.text, "目前這首 " + change)
                compare(panelStatus.text, change)
                verify(!status.truncated && !panelStatus.truncated)
                wait(300)
                for (const [frame, name] of [[settingsFrame, "settings"], [panelFrame, "panel"]]) {
                    let saved = false
                    frame.grabToImage(r => {
                        saved = r.saveToFile(shotDir + "/t-257-dsp-" + name + "-" + data.tag + ".png")
                    })
                    tryVerify(() => saved, 3000)
                }
            } finally {
                ThemeController.overrideMode(originalMode)
            }
        }
    }
}
