import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Dsp

// 設定頁「音訊處理」分區的等化器段（S-16 第 3a 項，T-133）：「平坦」時停用與說明、新增後原地重新命名、
// 名稱錯誤、刪除確認對話框、可能削波與「套用建議值」、保存失敗的提示、DSD 直通的說明。
// 分區寬 680（960 寬視窗時設定頁內容欄的寬度）；截圖給人看、不比對。
Item {
    id: root
    width: 1000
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
        id: frame
        y: 40
        width: 680 + 2 * Theme.space6
        height: section.implicitHeight + 2 * Theme.space6
        color: Theme.bg

        DspSettingsSection {
            id: section
            x: Theme.space6
            y: Theme.space6
            width: 680
        }
    }

    TestCase {
        name: "EqSettings"
        when: windowShown

        function grab(item, name) {
            let saved = false
            item.grabToImage(result => { saved = result.saveToFile(shotDir + "/" + name + ".png") })
            tryVerify(() => saved, 3000)
        }

        function presetRow() { return find(section, "eqPresetRow") }
        function nameField() { return find(section, "eqPresetNameField") }

        // 新增一組（從「平坦」複製），用 Enter 存成 name
        function addPreset(name) {
            mouseClick(find(section, "eqPresetAdd"))
            tryVerify(() => presetRow().editing)
            nameField().text = name
            keyClick(Qt.Key_Return)
            tryVerify(() => !presetRow().editing)
        }

        function init() {
            start.forceActiveFocus()
        }

        function cleanup() {
            eqProbe.failWrites(false)
            eqProbe.stop()
            if (presetRow().deleteDialog.opened)
                presetRow().deleteDialog.close()
            if (presetRow().editing)
                presetRow().finishRename(false)
            // 有上限：刪不掉時不要卡住整個測試程式
            for (let i = 0; i < 20 && Equalizer.presets.length > 1; ++i) {
                Equalizer.selectPreset(1)
                Equalizer.removePreset()
            }
            compare(Equalizer.presets.length, 1, "清不掉的預設組")
            Equalizer.enabled = false
        }

        function test_a_builtInFlatIsLocked() {
            compare(Equalizer.currentName, "平坦")
            verify(find(section, "eqBuiltInNote").visible)
            compare(find(section, "eqBuiltInNote").text, "「平坦」不能修改。要調整時先按「新增預設組」。")
            verify(!find(section, "eqPresetRename").enabled)
            verify(!find(section, "eqPresetDelete").enabled)
            verify(find(section, "eqPresetAdd").enabled)
            verify(!find(section, "eqPreamp").enabled)
            verify(!find(section, "eqBandTable").enabled)
            compare(find(section, "eqPreampReadout").text, "0.0 dB")
            grab(frame, "dsp-settings-flat")
        }

        // AC-21-3：新增複製目前組、名稱「新預設組」、建好直接進入重新命名（全文選取），Enter 存
        function test_b_addThenRenameInPlace() {
            mouseClick(find(section, "eqPresetAdd"))
            tryVerify(() => presetRow().editing)
            verify(!find(section, "eqPresetSelect").visible)
            compare(Equalizer.currentName, "新預設組")
            compare(nameField().text, "新預設組")
            compare(nameField().input.selectedText, "新預設組")
            verify(nameField().input.activeFocus)
            nameField().text = "耳機 A"
            keyClick(Qt.Key_Return)
            tryVerify(() => !presetRow().editing)
            compare(Equalizer.currentName, "耳機 A")
            verify(find(section, "eqPresetSelect").visible)
            verify(!find(section, "eqBuiltInNote").visible)
            verify(find(section, "eqPresetRename").enabled)
            verify(find(section, "eqBandTable").enabled)
        }

        // 空白、重名時欄位下方寫原因、不存；Esc 取消（新增後按 Esc 保留自動取的名稱）
        function test_c_renameErrorsAndEscape() {
            addPreset("耳機 A")
            mouseClick(find(section, "eqPresetAdd"))
            tryVerify(() => presetRow().editing)
            nameField().text = "平坦"
            keyClick(Qt.Key_Return)
            verify(presetRow().editing)
            compare(nameField().errorText, "已經有叫「平坦」的預設組。")
            nameField().text = "耳機 A"
            keyClick(Qt.Key_Return)
            compare(nameField().errorText, "已經有叫「耳機 A」的預設組。")
            nameField().text = "   "
            keyClick(Qt.Key_Return)
            compare(nameField().errorText, "名稱不能空白。")
            keyClick(Qt.Key_Escape)
            verify(!presetRow().editing)
            compare(Equalizer.currentName, "新預設組")
            // 焦點離開時存
            mouseClick(find(section, "eqPresetRename"))
            tryVerify(() => presetRow().editing)
            nameField().text = "喇叭"
            start.forceActiveFocus()
            tryVerify(() => !presetRow().editing)
            compare(Equalizer.currentName, "喇叭")
        }

        // 刪除用確認對話框；取消不刪，確認後退回「平坦」並取消勾選「開啟等化器」
        function test_d_deleteAsksFirst() {
            addPreset("要刪的")
            Equalizer.enabled = true
            const dialog = presetRow().deleteDialog
            mouseClick(find(section, "eqPresetDelete"))
            tryVerify(() => dialog.opened)
            compare(dialog.title, "刪除預設組 要刪的")
            compare(dialog.message, "這個預設組的設定會消失，無法復原。")
            compare(dialog.confirmText, "刪除預設組")
            dialog.reject()
            tryVerify(() => !dialog.visible)
            compare(Equalizer.currentName, "要刪的")
            mouseClick(find(section, "eqPresetDelete"))
            tryVerify(() => dialog.opened)
            dialog.accept()
            tryVerify(() => !dialog.visible)
            compare(Equalizer.currentName, "平坦")
            verify(!Equalizer.enabled)
            verify(!find(section, "eqEnabled").checked)
        }

        // AC-21-5：最大提升＋前級增益 > 0 dB 時提示與建議值；「套用建議值」後消失。等化器關著也提示
        function test_e_mayClipAndApplySuggested() {
            addPreset("削波")
            Equalizer.setBandEnabled(0, true)
            Equalizer.setBandGain(0, 6.5)
            Equalizer.setPreamp(-3)
            verify(!Equalizer.enabled)
            const warning = find(section, "eqClipWarning")
            tryVerify(() => warning.visible)
            compare(warning.children[0].text,
                    "可能削波：最大提升 +6.5 dB，前級增益 −3.0 dB。建議把前級增益設為 −6.5 dB。")
            grab(frame, "dsp-settings-clip")
            mouseClick(find(section, "eqApplySuggested"))
            compare(Equalizer.preamp, -6.5)
            compare(find(section, "eqPreampReadout").text, "−6.5 dB")
            tryVerify(() => !warning.visible)
        }

        // 前級增益：左右鍵 ±0.5 dB，0 在右端
        function test_f_preampKeys() {
            addPreset("前級")
            const slider = find(section, "eqPreamp")
            slider.forceActiveFocus()
            keyClick(Qt.Key_Left)
            compare(Equalizer.preamp, -0.5)
            compare(find(section, "eqPreampReadout").text, "−0.5 dB")
            keyClick(Qt.Key_Right)
            keyClick(Qt.Key_Right)
            compare(Equalizer.preamp, 0)
        }

        // 寫入失敗時分區上方一行 signal，畫面上的值保留；下一次成功就清掉
        function test_g_saveErrorLine() {
            addPreset("存不了")
            eqProbe.failWrites(true)
            Equalizer.setBandGain(2, 3)
            const line = find(section, "eqSaveError")
            tryVerify(() => line.visible)
            verify(line.text.startsWith("預設組沒有存起來："))
            verify(line.text.endsWith("。"))
            compare(Equalizer.bands[2].gain, 3)
            eqProbe.failWrites(false)
            Equalizer.setBandGain(2, 4)
            tryVerify(() => !line.visible)
        }

        // AC-21-7：DoP／原生 DSD 播放中說明後接「DSD 直通時無法使用。」，設定照樣能改
        function test_h_dsdPassthroughNote() {
            const box = find(section, "eqEnabled")
            compare(box.description, "依耳機或喇叭修正頻率響應。開啟後不再是位元完美。")
            eqProbe.playDop()
            tryCompare(box, "description",
                       "依耳機或喇叭修正頻率響應。開啟後不再是位元完美。DSD 直通時無法使用。")
            mouseClick(box)
            verify(Equalizer.enabled)
            eqProbe.stop()
            tryCompare(box, "description", "依耳機或喇叭修正頻率響應。開啟後不再是位元完美。")
        }
    }
}
