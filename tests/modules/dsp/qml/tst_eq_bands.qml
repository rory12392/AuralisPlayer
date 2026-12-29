import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Dsp

// 等化器的頻段表（S-16 第 3a 項「頻段表」「頻段表的鍵盤」「高於 Nyquist 的頻段」，AC-21-1，T-133）：
// Tab 順序、上下鍵步進、超出範圍的錯誤行與 Esc 還原、Accessible.name、略過標記與說明、
// 960 寬（內容欄 680）時欄位放得下、焦點元件捲進設定頁的可見範圍。截圖給人看、不比對。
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

    // 比分區矮的設定頁：分區在 Flickable 裡，焦點移到下面的列時要捲進可見範圍
    Rectangle {
        id: frame
        y: 40
        width: 680 + 2 * Theme.space6
        height: 400
        color: Theme.bg

        Flickable {
            id: flick
            anchors.fill: parent
            contentHeight: column.implicitHeight + 2 * Theme.space6
            clip: true

            Column {
                id: column
                x: Theme.space6
                y: Theme.space6
                width: 680

                DspSettingsSection {
                    id: section
                    width: 680
                }
            }
        }
    }

    TestCase {
        name: "EqBands"
        when: windowShown

        function grab(item, name) {
            let saved = false
            item.grabToImage(result => { saved = result.saveToFile(shotDir + "/" + name + ".png") })
            tryVerify(() => saved, 3000)
        }

        function cell(name, band) { return find(section, name + band) }

        function initTestCase() {
            // 從「平坦」新增一組（頻段表才能改），之後的測試都用它
            verify(Equalizer.addPreset())
            find(section, "eqPresetRow").finishRename(false)
        }

        function init() {
            start.forceActiveFocus()
            flick.contentY = 0
        }

        function cleanup() {
            eqProbe.stop()
        }

        // 每列 啟用 → 類型 → 頻率 → 增益 → Q，再到下一列；Shift+Tab 反向
        function test_a_tabOrder() {
            cell("eqBandEnabled", 0).forceActiveFocus()
            const order = ["eqBandType", "eqBandFreq", "eqBandGain", "eqBandQ"]
            for (let i = 0; i < order.length; ++i) {
                keyClick(Qt.Key_Tab)
                verify(cell(order[i], 0).activeFocus, order[i])
            }
            keyClick(Qt.Key_Tab)
            verify(cell("eqBandEnabled", 1).activeFocus)
            keyClick(Qt.Key_Tab, Qt.ShiftModifier)
            verify(cell("eqBandQ", 0).activeFocus)
        }

        function test_b_accessibleNames() {
            compare(cell("eqBandFreq", 2).Accessible.name, "第 3 段 頻率")
            compare(cell("eqBandEnabled", 2).Accessible.name, "第 3 段 啟用")
            compare(cell("eqBandType", 2).Accessible.name, "第 3 段 類型")
            compare(cell("eqBandGain", 2).Accessible.name, "第 3 段 增益")
            compare(cell("eqBandQ", 2).Accessible.name, "第 3 段 Q")
        }

        // 頻率上下鍵乘除半音、四捨五入到整數 Hz；Q ±0.05；增益左右鍵 ±0.5 dB；改了就交給 Equalizer
        function test_c_keyboardSteps() {
            const freq = cell("eqBandFreq", 5)
            compare(Equalizer.bands[5].freq, 1000)
            compare(freq.text, "1,000")
            freq.forceActiveFocus()
            keyClick(Qt.Key_Up)
            compare(Equalizer.bands[5].freq, 1059)
            compare(freq.text, "1,059")
            keyClick(Qt.Key_Down)
            compare(Equalizer.bands[5].freq, 1000)
            // 上限夾在 20,000
            Equalizer.setBandFrequency(5, 19500)
            keyClick(Qt.Key_Up)
            compare(Equalizer.bands[5].freq, 20000)
            Equalizer.setBandFrequency(5, 1000)

            const q = cell("eqBandQ", 5)
            const before = Equalizer.bands[5].q
            q.forceActiveFocus()
            keyClick(Qt.Key_Up)
            compare(Equalizer.bands[5].q, Math.round((before + 0.05) * 100) / 100)
            keyClick(Qt.Key_Down)
            compare(Equalizer.bands[5].q, before)

            cell("eqBandGain", 5).forceActiveFocus()
            keyClick(Qt.Key_Right)
            compare(Equalizer.bands[5].gain, 0.5)
            compare(cell("eqBandGainReadout", 5).text, "+0.5 dB")
            keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Left)
            compare(Equalizer.bands[5].gain, -0.5)
            compare(cell("eqBandGainReadout", 5).text, "−0.5 dB")
            Equalizer.setBandGain(5, 0)

            // 啟用與類型
            cell("eqBandEnabled", 5).forceActiveFocus()
            keyClick(Qt.Key_Space)
            verify(Equalizer.bands[5].enabled)
            cell("eqBandType", 5).forceActiveFocus()
            keyClick(Qt.Key_Down)
            compare(Equalizer.bands[5].typeIndex, 1)
            keyClick(Qt.Key_Up)
            compare(Equalizer.bands[5].typeIndex, 0)
            Equalizer.setBandEnabled(5, false)
        }

        // 超出範圍：表格下方一行 signal、值不變；Esc 回到原值並清掉這一行；焦點離開也一樣
        function test_d_outOfRangeErrorLine() {
            const freq = cell("eqBandFreq", 2)
            const line = find(section, "eqBandError")
            freq.forceActiveFocus()
            freq.text = "30000"
            keyClick(Qt.Key_Return)
            verify(freq.invalid)
            tryVerify(() => line.visible)
            compare(line.text, "第 3 段的頻率要在 20–20,000 Hz 之間。")
            compare(Equalizer.bands[2].freq, 125)
            keyClick(Qt.Key_Escape)
            compare(freq.text, "125")
            tryVerify(() => !line.visible)

            const q = cell("eqBandQ", 2)
            q.forceActiveFocus()
            q.text = "12"
            keyClick(Qt.Key_Return)
            compare(line.text, "第 3 段的 Q 要在 0.10–10.00 之間。")
            start.forceActiveFocus()
            tryVerify(() => !line.visible)
            compare(q.text, "1.41")

            // 範圍內的值用 Enter 送出
            freq.forceActiveFocus()
            freq.text = "2,500"
            keyClick(Qt.Key_Return)
            compare(Equalizer.bands[2].freq, 2500)
            Equalizer.setBandFrequency(2, 125)
        }

        // 頻率大於或等於 Nyquist 的段寫「略過」，表格下方說明；停止時不判斷
        function test_e_skippedBands() {
            Equalizer.setBandFrequency(8, 16000)
            Equalizer.setBandFrequency(9, 20000)
            const note = find(section, "eqSkippedNote")
            verify(!note.visible)
            verify(!cell("eqBandSkipped", 9).visible)
            eqProbe.playPcm(32000)
            tryVerify(() => note.visible)
            compare(note.text, "第 9、10 段不低於這首的上限頻率（16,000 Hz），播放這首時略過。")
            verify(cell("eqBandSkipped", 8).visible)
            verify(cell("eqBandSkipped", 9).visible)
            verify(!cell("eqBandSkipped", 7).visible)
            compare(cell("eqBandSkipped", 9).text, "略過")
            flick.contentY = flick.contentHeight - flick.height
            frame.height = column.implicitHeight + 2 * Theme.space6
            flick.contentY = 0
            grab(frame, "dsp-settings-skipped")
            frame.height = 400
            eqProbe.stop()
            tryVerify(() => !note.visible)
            verify(!cell("eqBandSkipped", 9).visible)
        }

        // 960 寬時內容欄 680：最右的「略過」欄在表格內、增益滑桿不小於 120，不需要橫向捲動
        function test_f_fitsIn680() {
            const table = find(section, "eqBandTable")
            compare(table.width, 680)
            verify(table.gainWidth >= 120, table.gainWidth)
            const skip = cell("eqBandSkipped", 0)
            const right = skip.mapToItem(table, skip.width, 0).x
            verify(right <= table.width, right)
        }

        // 分區比可見範圍高：Tab 到下面的列時捲進可見範圍
        function test_g_focusScrollsIntoView() {
            compare(flick.contentY, 0)
            const q = cell("eqBandQ", 9)
            q.forceActiveFocus()
            tryVerify(() => flick.contentY > 0)
            const y = q.mapToItem(flick, 0, 0).y
            verify(y >= 0 && y + q.height <= flick.height, y)
            cell("eqBandEnabled", 0).forceActiveFocus()
            const y0 = cell("eqBandEnabled", 0).mapToItem(flick, 0, 0).y
            verify(y0 >= 0 && y0 <= flick.height, y0)
        }

        // 對齊（T-239）：靠右的數值欄（頻率、Q）表頭也靠右、右緣相同；勾選框和同一列的滑桿垂直置中；
        // 列高是 rowHeightCompact；整張表停用時增益讀數和其他數值欄一樣用停用色
        function test_h_columnsAlign() {
            const table = find(section, "eqBandTable")
            for (const [header, field] of [["eqHeaderFreq", "eqBandFreq"], ["eqHeaderQ", "eqBandQ"]]) {
                const head = find(table, header)
                verify(head !== null, header)
                compare(head.horizontalAlignment, Text.AlignRight)
                compare(head.mapToItem(table, head.width, 0).x,
                        cell(field, 0).mapToItem(table, cell(field, 0).width, 0).x)
            }
            compare(cell("eqBandRow", 0).height, Theme.rowHeightCompact)
            const box = cell("eqBandEnabled", 3).indicator
            const slider = cell("eqBandGain", 3)
            compare(box.mapToItem(table, 0, box.height / 2).y, slider.mapToItem(table, 0, slider.height / 2).y)

            // 正負值靠右對齊：右緣相同
            Equalizer.setBandGain(3, 6.5)
            Equalizer.setBandGain(4, -12.5)
            const plus = cell("eqBandGainReadout", 3)
            const minus = cell("eqBandGainReadout", 4)
            compare(plus.text, "+6.5 dB")
            compare(minus.text, "−12.5 dB")
            compare(plus.x + plus.width, minus.x + minus.width)
            verify(minus.paintedWidth <= minus.width)
            Equalizer.setBandGain(3, 0)
            Equalizer.setBandGain(4, 0)

            compare(plus.color, Theme.inkMuted)
            Equalizer.selectPreset(0)
            compare(plus.color, Theme.inkFaint)
            Equalizer.selectPreset(1)
        }
    }
}
