import QtQuick
import QtQuick.Templates as T

// 數值輸入（介面規範 §3）：只有底線、等寬字，右側 inkMuted 單位。用在等化器頻段表的頻率與 Q。
// 用法：
//   NumberField {
//       label: qsTr("第 3 段頻率"); unit: "Hz"; from: 20; to: 20000; grouping: true
//       step: Math.pow(2, 1 / 12); logStep: true
//       value: band.frequency
//       onCommitted: v => band.frequency = v
//   }
// 受控元件：自己不改 value（免得斷掉使用處的繫結），送出 committed(v) 後由使用處寫回 value，
// 欄位再依 value 重新排版；使用處不寫回時欄位就回到原值。
// Enter、焦點離開、上下鍵送出；值沒變不送。超出 from–to 或解析不了時不送、invalid 設為 true
// （Enter 時文字留著讓人修改；焦點離開或 Esc 回到 value）。grouping 時顯示千分位，輸入有無逗號都接受。
// step：上下鍵加減的量；logStep 為 true 時改成乘除 step（例：頻率 2^(1/12)）；結果依 decimals 四捨五入、夾在範圍內。
// label 是 Accessible.name（畫面上的標籤由使用處決定，例：表頭）；invalid 時 errorText 設進 Accessible.description，
// 錯誤文字顯示在哪也由使用處決定（表格列裡放表格下方）。
T.TextField {
    id: control

    property string label
    property real value: 0
    property real from: 0
    property real to: 100
    property int decimals: 0
    property bool grouping: false
    property string unit
    property real step: 1
    property bool logStep: false
    property bool invalid: false
    property string errorText

    signal committed(real value)

    function format(v) {
        const fixed = Math.abs(v).toFixed(decimals)
        let digits = fixed
        if (grouping) {
            const parts = fixed.split(".")
            parts[0] = parts[0].replace(/\B(?=(\d{3})+(?!\d))/g, ",")
            digits = parts.join(".")
        }
        // 負號用 U+2212（用詞表的數值寫法）
        return (v < 0 && Number(fixed) !== 0 ? "−" : "") + digits
    }

    // 解析不了時回傳 NaN；結果依 decimals 四捨五入
    function parse(s) {
        let t = s.trim().replace(/−/g, "-")
        if (grouping)
            t = t.replace(/,/g, "")
        if (!/^[+-]?(\d+\.?\d*|\.\d+)$/.test(t))
            return NaN
        return roundToDecimals(Number(t))
    }

    function roundToDecimals(v) {
        const factor = Math.pow(10, decimals)
        return Math.round(v * factor) / factor
    }

    // 依 value 重新排版；不動 invalid（使用處可以直接設 invalid，例：別處判定的錯誤）
    function reformat() {
        text = format(value)
    }

    function revert() {
        reformat()
        invalid = false
    }

    // 送出 v（已四捨五入）；超出範圍或不是數字時不送、設 invalid。回傳是否可接受
    function commitValue(v) {
        if (isNaN(v) || v < from || v > to) {
            invalid = true
            return false
        }
        invalid = false
        if (v !== value)
            committed(v)
        return true
    }

    function stepBy(direction) {
        const current = parse(text)
        const base = isNaN(current) ? value : Math.max(from, Math.min(to, current))
        const raw = logStep ? (direction > 0 ? base * step : base / step) : base + direction * step
        const next = Math.max(from, Math.min(to, roundToDecimals(raw)))
        commitValue(next)
        revert()
    }

    implicitWidth: Theme.panelWidth / 2
    implicitHeight: Theme.controlHeight
    leftPadding: 0
    rightPadding: unitText.visible ? unitText.implicitWidth + Theme.space2 : 0
    font: Theme.monoSmall
    color: enabled ? Theme.ink : Theme.inkFaint
    selectionColor: Theme.ink
    selectedTextColor: Theme.bg
    horizontalAlignment: TextInput.AlignRight
    verticalAlignment: TextInput.AlignVCenter
    selectByMouse: true
    activeFocusOnTab: true
    inputMethodHints: Qt.ImhFormattedNumbersOnly
    Accessible.name: label
    Accessible.description: invalid ? errorText : ""

    Component.onCompleted: reformat()
    onValueChanged: reformat()
    onDecimalsChanged: reformat()
    onGroupingChanged: reformat()
    onTextEdited: invalid = false
    onAccepted: {
        if (commitValue(parse(text)))
            revert()
    }
    onActiveFocusChanged: {
        if (!activeFocus) {
            commitValue(parse(text))
            revert()
        }
    }

    Keys.onUpPressed: stepBy(1)
    Keys.onDownPressed: stepBy(-1)
    Keys.onEscapePressed: event => {
        // 沒有改過時讓 Esc 往外傳（例：關對話框）
        if (text === format(value) && !invalid) {
            event.accepted = false
            return
        }
        revert()
    }

    background: Item {
        Text {
            id: unitText
            visible: control.unit.length > 0
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            text: control.unit
            font: Theme.monoSmall
            color: control.enabled ? Theme.inkMuted : Theme.inkFaint
        }
        Rectangle {
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            height: control.activeFocus || control.invalid ? 2 * Theme.hairline : Theme.hairline
            color: control.invalid ? Theme.signal
                   : control.activeFocus ? Theme.amber
                   : control.enabled ? Theme.lineStrong : Theme.line
        }
    }
}
