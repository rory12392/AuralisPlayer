import QtQuick
import QtTest
import Auralis.Ui

// NumberField 與 Slider 的 centered 變體（介面規範 §3、§7；M-08 等化器頻段表與前級增益，T-128）。
Item {
    id: root
    width: 800
    height: 600

    function focusItem() {
        return root.Window.activeFocusItem
    }

    function findByName(item, name) {
        for (let i = 0; i < item.children.length; ++i) {
            const child = item.children[i]
            if (child.objectName === name)
                return child
            const found = findByName(child, name)
            if (found)
                return found
        }
        return null
    }

    Column {
        spacing: 8
        width: 400
        Button { id: start; text: "起點" }
        // 使用處照規範在 onCommitted 寫回 value（受控元件）
        NumberField {
            id: freq
            width: 104
            label: "第 1 段頻率"
            unit: "Hz"
            from: 20; to: 20000; grouping: true
            step: Math.pow(2, 1 / 12); logStep: true
            value: 1000
            errorText: "頻率要在 20–20,000 Hz 之間。"
            onCommitted: v => freq.value = v
        }
        NumberField {
            id: q
            width: 56
            label: "第 1 段 Q"
            from: 0.1; to: 10; decimals: 2; step: 0.1
            value: 0.7
            onCommitted: v => q.value = v
        }
        Button { id: after; text: "終點" }
        // 使用處直接標錯（展示頁的錯誤狀態）：載入時不能被清掉
        NumberField {
            id: flagged
            label: "第 2 段頻率"
            from: 20; to: 20000; grouping: true
            value: 16000
            invalid: true
            errorText: "頻率要在 20–20,000 Hz 之間。"
            activeFocusOnTab: false
        }
        Slider { id: gain; width: 300; label: "第 1 段增益"; variant: "centered"; from: -15; to: 15; keyStep: 0.5; value: 0 }
        Slider { id: preamp; width: 300; label: "前級增益"; variant: "centered"; from: -30; to: 0; keyStep: 0.5; value: 0 }
    }

    SignalSpy { id: freqCommitted; target: freq; signalName: "committed" }
    SignalSpy { id: qCommitted; target: q; signalName: "committed" }

    TestCase {
        name: "NumberField"
        when: windowShown

        function init() {
            freq.value = 1000
            q.value = 0.7
            start.forceActiveFocus(Qt.TabFocusReason)
            freqCommitted.clear()
            qCommitted.clear()
        }

        function typeText(s) {
            keySequence(StandardKey.SelectAll)
            for (let i = 0; i < s.length; ++i)
                keyClick(s[i])
        }

        function test_tab_label_and_grouping_display() {
            keyClick(Qt.Key_Tab)
            compare(root.focusItem(), freq)
            compare(freq.Accessible.name, "第 1 段頻率")
            compare(freq.text, "1,000")
            keyClick(Qt.Key_Tab)
            compare(root.focusItem(), q)
            compare(q.text, "0.70")
        }

        function test_enter_commits_and_unchanged_does_not() {
            freq.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Return)
            compare(freqCommitted.count, 0)
            // 同一個值、沒有逗號：值沒變不送，重新排版
            typeText("1000")
            keyClick(Qt.Key_Return)
            compare(freqCommitted.count, 0)
            compare(freq.text, "1,000")
            // 有無逗號都接受
            typeText("2,500")
            keyClick(Qt.Key_Return)
            compare(freqCommitted.count, 1)
            compare(freqCommitted.signalArguments[0][0], 2500)
            typeText("12000")
            keyClick(Qt.Key_Enter)
            compare(freqCommitted.count, 2)
            compare(freq.value, 12000)
            compare(freq.text, "12,000")
        }

        function test_focus_out_commits() {
            q.forceActiveFocus(Qt.TabFocusReason)
            typeText("1.234")
            keyClick(Qt.Key_Tab)
            compare(root.focusItem(), after)
            compare(qCommitted.count, 1)
            compare(qCommitted.signalArguments[0][0], 1.23)
            compare(q.text, "1.23")
        }

        function test_out_of_range_and_garbage_rejected() {
            freq.forceActiveFocus(Qt.TabFocusReason)
            typeText("25000")
            keyClick(Qt.Key_Return)
            compare(freqCommitted.count, 0)
            verify(freq.invalid)
            compare(freq.Accessible.description, "頻率要在 20–20,000 Hz 之間。")
            compare(freq.text, "25000")
            // 修改中不算錯；解讀不了的文字一樣不送
            typeText("abc")
            verify(!freq.invalid)
            keyClick(Qt.Key_Return)
            verify(freq.invalid)
            compare(freqCommitted.count, 0)
            // 焦點離開回到 value
            keyClick(Qt.Key_Tab)
            compare(freqCommitted.count, 0)
            verify(!freq.invalid)
            compare(freq.text, "1,000")
            compare(freq.Accessible.description, "")
        }

        function test_declared_invalid_survives_load() {
            verify(flagged.invalid)
            compare(flagged.text, "16,000")
            compare(flagged.Accessible.description, "頻率要在 20–20,000 Hz 之間。")
        }

        function test_escape_reverts() {
            q.forceActiveFocus(Qt.TabFocusReason)
            typeText("5")
            keyClick(Qt.Key_Escape)
            compare(q.text, "0.70")
            compare(root.focusItem(), q)
            keyClick(Qt.Key_Tab)
            compare(qCommitted.count, 0)
            compare(q.value, 0.7)
        }

        function test_arrow_linear_step_rounds_and_clamps() {
            q.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Up)
            compare(qCommitted.count, 1)
            compare(q.value, 0.8)
            compare(q.text, "0.80")
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Down)
            compare(q.value, 0.6)
            q.value = 9.95
            keyClick(Qt.Key_Up)
            compare(q.value, 10)
            qCommitted.clear()
            // 已在上限：值沒變不送
            keyClick(Qt.Key_Up)
            compare(qCommitted.count, 0)
            q.value = 0.15
            keyClick(Qt.Key_Down)
            compare(q.value, 0.1)
        }

        function test_arrow_log_step() {
            freq.forceActiveFocus(Qt.TabFocusReason)
            keyClick(Qt.Key_Up)
            compare(freq.value, 1059) // 1000 × 2^(1/12) = 1059.46
            keyClick(Qt.Key_Down)
            compare(freq.value, 1000) // 1059 ÷ 2^(1/12) = 999.57
            freq.value = 19500
            keyClick(Qt.Key_Up)
            compare(freq.value, 20000)
            freq.value = 21
            keyClick(Qt.Key_Down)
            compare(freq.value, 20)
            freqCommitted.clear()
            keyClick(Qt.Key_Down)
            compare(freqCommitted.count, 0)
            // 打到一半按上下鍵：從輸入的數字算
            typeText("500")
            keyClick(Qt.Key_Up)
            compare(freq.value, 530) // 500 × 2^(1/12) = 529.73
        }
    }

    TestCase {
        name: "SliderCentered"
        when: windowShown

        function test_filled_starts_at_zero_in_middle() {
            const filled = findByName(gain, "filled")
            const tick = findByName(gain, "zeroTick")
            const track = filled.parent.width
            verify(tick.visible)
            fuzzyCompare(tick.x, track / 2, 1)
            gain.value = 7.5
            fuzzyCompare(filled.x, track / 2, 1)
            fuzzyCompare(filled.width, track / 4, 1)
            gain.value = -15
            fuzzyCompare(filled.x, 0, 1)
            fuzzyCompare(filled.width, track / 2, 1)
            gain.value = 0
            fuzzyCompare(filled.width, 0, 0.001)
        }

        function test_zero_at_right_end() {
            const filled = findByName(preamp, "filled")
            const tick = findByName(preamp, "zeroTick")
            const track = filled.parent.width
            // 刻度在右端、不超出軌道
            fuzzyCompare(tick.x + tick.width, track, 0.001)
            preamp.value = -6
            fuzzyCompare(filled.x, track * 0.8, 1)
            fuzzyCompare(filled.x + filled.width, track, 1)
        }

        function test_key_step() {
            gain.value = 0
            gain.forceActiveFocus(Qt.TabFocusReason)
            compare(gain.Accessible.name, "第 1 段增益")
            keyClick(Qt.Key_Right)
            compare(gain.value, 0.5)
            keyClick(Qt.Key_Left)
            keyClick(Qt.Key_Left)
            compare(gain.value, -0.5)
            gain.value = 15
            keyClick(Qt.Key_Right)
            compare(gain.value, 15)
        }

        function test_mouse_lands_without_snapping() {
            gain.value = 0
            // 落在 0.3 的位置：−15 + 0.3 × 30 = −6.0 附近，但不會被取到 0.5 的級距上
            mouseClick(gain, gain.width * 0.3 + 0.37, gain.height / 2)
            verify(Math.abs(gain.value - (-6)) < 0.5)
            verify(Math.abs(gain.value * 2 - Math.round(gain.value * 2)) > 0.001)
        }
    }
}
