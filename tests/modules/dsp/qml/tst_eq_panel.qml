import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Dsp

// 輸出面板的「音訊處理」區塊（S-14，T-133）：等化器那一列（開關、預設組、DSD 直通的註明）、
// 和設定頁的分區讀同一份狀態（一邊改另一邊立即跟著變）、「音訊處理設定」關面板並開設定頁的 dsp 分區。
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

        DspSettingsSection {
            id: settings
            width: 680
        }
    }

    // 輸出面板寬 680，內距 space6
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
        name: "EqPanel"
        when: windowShown

        function init() {
            start.forceActiveFocus()
        }

        function cleanup() {
            eqProbe.stop()
            // 有上限：刪不掉時不要卡住整個測試程式
            for (let i = 0; i < 20 && Equalizer.presets.length > 1; ++i) {
                Equalizer.selectPreset(1)
                Equalizer.removePreset()
            }
            compare(Equalizer.presets.length, 1, "清不掉的預設組")
            Equalizer.enabled = false
        }

        function test_a_toggleSyncsBothWays() {
            const panelBox = find(panel, "dspPanelEqEnabled")
            const settingsBox = find(settings, "eqEnabled")
            verify(!panelBox.checked && !settingsBox.checked)
            mouseClick(panelBox)
            verify(Equalizer.enabled)
            verify(settingsBox.checked)
            mouseClick(settingsBox)
            verify(!Equalizer.enabled)
            verify(!panelBox.checked)
            // 鍵盤：空白鍵
            panelBox.forceActiveFocus()
            keyClick(Qt.Key_Space)
            verify(Equalizer.enabled)
            verify(settingsBox.checked)
            compare(panelBox.Accessible.name, "開啟等化器")
        }

        // 預設組清單相同（第一項「平坦」），面板切換後設定頁跟著變；設定頁新增後面板也看得到
        function test_b_presetSyncsBothWays() {
            verify(Equalizer.addPreset())
            find(settings, "eqPresetRow").finishRename(false)
            const panelSelect = find(panel, "dspPanelEqPreset")
            const settingsSelect = find(settings, "eqPresetSelect")
            compare(panelSelect.count, 2)
            compare(panelSelect.textAt(0), "平坦")
            compare(panelSelect.currentIndex, 1)
            compare(panelSelect.displayText, "新預設組")
            panelSelect.forceActiveFocus()
            keyClick(Qt.Key_Up)
            compare(Equalizer.currentName, "平坦")
            compare(settingsSelect.currentIndex, 0)
            settingsSelect.forceActiveFocus()
            keyClick(Qt.Key_Down)
            compare(panelSelect.currentIndex, 1)
            compare(panelSelect.displayText, "新預設組")
        }

        function test_c_dsdNote() {
            const note = find(panel, "dspPanelEqDsdNote")
            verify(!note.visible)
            eqProbe.playDop()
            tryVerify(() => note.visible)
            compare(note.text, "DSD 直通時無法使用")
            verify(find(panel, "dspPanelEqEnabled").enabled)
            verify(find(panel, "dspPanelEqPreset").enabled)
            eqProbe.playPcm(44100)
            tryVerify(() => !note.visible)
        }

        function test_d_settingsButton() {
            Output.panelOpen = true
            mouseClick(find(panel, "dspPanelSettings"))
            verify(!Output.panelOpen)
            compare(Navigator.currentPage, "settings")
            compare(Navigator.params.section, "dsp")
        }

        // 升頻那一列（T-134）與設定分區的匯入（T-135）、升頻段都已放進去
        function test_e_slotsFilled() {
            verify(find(panel, "dspPanelUpsampleSlot").visible)
            verify(find(settings, "dspUpsampleSlot").visible)
            verify(find(settings, "eqImportSlot").visible)
        }
    }
}
