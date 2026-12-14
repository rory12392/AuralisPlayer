import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Dsp

// 設定頁「音訊處理」分區的「外掛處理器」段（S-16 第 3a 項，US-25，T-180）：沒有外掛處理器時不出現、
// 有時排在等化器與升頻之間、每列名稱與「第三方　<版本>」、鍵盤 Tab 到「開啟」用空白鍵切換、
// 外掛出錯時取消勾選與通知列。ppProbe.restart 模擬下一次啟動載入了幾個外掛。
Item {
    id: root
    width: 1000
    height: 2400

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

    /// 分區寬：960 寬視窗時設定頁內容欄 680、1600 寬時 720（截圖用兩種）
    property int sectionWidth: 680

    Button { id: start; text: "起點" }

    Rectangle {
        id: frame
        y: 40
        width: root.sectionWidth + 2 * Theme.space6
        height: section.implicitHeight + 2 * Theme.space6
        color: Theme.bg

        DspSettingsSection {
            id: section
            x: Theme.space6
            y: Theme.space6
            width: root.sectionWidth
        }
    }

    TestCase {
        name: "PluginProcessors"
        when: windowShown

        function grab(item, name) {
            let saved = false
            item.grabToImage(result => { saved = result.saveToFile(shotDir + "/" + name + ".png") })
            tryVerify(() => saved, 3000)
        }

        function block() { return find(section, "pluginProcessorBlock") }
        function row(i) { return find(section, "pluginProcessorRow" + i) }

        function init() {
            ppProbe.restart(0)
            start.forceActiveFocus()
        }

        // 發佈版的樣子：沒有第三方處理器，整段不出現
        function test_a_hiddenWithoutPlugins() {
            verify(!block().visible)
        }

        // 有外掛時出現在等化器（匯入）之後、升頻之前；每列名稱、「第三方　<版本>」、預設不勾
        function test_b_rowsBetweenEqAndUpsample() {
            ppProbe.restart(2)
            tryVerify(() => block().visible)
            waitForRendering(frame)
            const importY = find(section, "eqImportSlot").mapToItem(section, 0, 0).y
            const blockY = block().mapToItem(section, 0, 0).y
            const upY = find(section, "dspUpsampleSlot").mapToItem(section, 0, 0).y
            verify(importY < blockY && blockY < upY,
                   "匯入 " + importY + "、外掛處理器 " + blockY + "、升頻 " + upY)
            compare(find(row(0), "pluginProcessorName").text, "範例增益")
            compare(find(row(0), "pluginProcessorMeta").text, "第三方　0.1.0")
            compare(find(row(1), "pluginProcessorName").text, "另一個增益")
            verify(!find(row(0), "pluginProcessorEnabled").checked)
            compare(find(section, "pluginProcessorNote").text,
                    "外掛的參數由外掛自己的設定檔決定，這裡只能開關。")
            compare(find(row(0), "pluginProcessorEnabled").Accessible.name, "開啟 範例增益")
            waitForRendering(frame)
            grab(frame, "dsp-settings-plugin-processors")
        }

        // 鍵盤：Tab 到「開啟」、空白鍵切換，焦點留在原地（列不重建）
        function test_c_keyboardToggle() {
            ppProbe.restart(1)
            const box = find(row(0), "pluginProcessorEnabled")
            tryVerify(() => box.visible)
            box.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Space)
            tryVerify(() => box.checked)
            verify(ppProbe.enabledSetting(0))
            verify(box.activeFocus)
            keyClick(Qt.Key_Space)
            tryVerify(() => !box.checked)
            verify(!ppProbe.enabledSetting(0))
            // 從前一個元件 Tab 進來（升頻的開關在後面，Shift+Tab 從它回來會落在這裡）
            const upsample = find(section, "upsampleEnabled")
            upsample.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Tab, Qt.ShiftModifier)
            verify(box.activeFocus)
        }

        // 外掛出錯（AC-20-7、AC-25-4）：只有那一列取消勾選，通知列照抄文字
        function test_d_failureUnchecksOnlyThatOne() {
            ppProbe.restart(2)
            const first = find(row(0), "pluginProcessorEnabled")
            const second = find(row(1), "pluginProcessorEnabled")
            tryVerify(() => first.visible)
            // 分區比測試視窗高，這一段在視窗外：用鍵盤切換
            first.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Space)
            second.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Space)
            tryVerify(() => first.checked && second.checked)
            ppProbe.fail(0)
            tryVerify(() => !first.checked)
            verify(second.checked)
            verify(!ppProbe.enabledSetting(0))
            compare(ppProbe.lastNotice(), "外掛處理器「範例增益」發生錯誤，已關閉；其他處理照常。")
        }

        // 截圖給人看（不比對）：960 與 1600 寬視窗的內容欄寬、Void 與 Paper 各一張；第一列開著
        function test_e_screenshots() {
            ppProbe.restart(2)
            const first = find(row(0), "pluginProcessorEnabled")
            tryVerify(() => first.visible)
            first.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Space)
            tryVerify(() => first.checked)
            const shots = [[680, "960x640"], [720, "1600x900"]]
            for (const mode of ["void", "paper"]) {
                ThemeController.overrideMode(mode)
                for (const [width, label] of shots) {
                    root.sectionWidth = width
                    waitForRendering(frame)
                    grab(frame, "dsp-plugin-processors-" + mode + "-" + label)
                }
            }
            ThemeController.overrideMode("void")
            root.sectionWidth = 680
        }
    }
}
