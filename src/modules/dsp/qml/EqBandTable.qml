pragma ComponentBehavior: Bound
import QtQuick
import Auralis.Ui
import "EqFormat.js" as EqFormat

// 等化器的頻段表（畫面規格 S-16 第 3a 項「頻段表」「頻段表的鍵盤」「高於 Nyquist 的頻段」，AC-21-1）：
// 表頭、固定 10 列、下方的錯誤行（輸入超出範圍時；列高固定，所以不放在列裡）與略過說明。
// 欄寬照規格：段號 32、啟用 24、類型 96、頻率 104、增益滑桿吃剩下的寬度（最小 120）＋讀數 64、Q 56、
// 略過 40，欄距 12；合計最小 620，960 寬時內容欄 680 放得下、不出現橫向捲軸。
// 列的 Repeater 用固定的 10，不綁 Equalizer.bands：值一改清單就整個換掉，綁它的話每改一次列就重建、焦點會掉。
Column {
    id: table

    readonly property int columnGap: Theme.space3
    readonly property int numberWidth: Theme.space8
    readonly property int enabledWidth: Theme.space6
    readonly property int typeWidth: Theme.space24
    readonly property int freqWidth: Theme.space24 + Theme.space2
    readonly property int gainMinWidth: Theme.space24 + Theme.space6
    readonly property int readoutWidth: 2 * Theme.space8
    readonly property int qWidth: Theme.space12 + Theme.space2
    readonly property int skipWidth: Theme.space8 + Theme.space2
    readonly property int gainWidth: Math.max(gainMinWidth, width - numberWidth - enabledWidth - typeWidth
                                              - freqWidth - readoutWidth - qWidth - skipWidth - 7 * columnGap)

    /// 表格下方的錯誤行：哪個欄位、要顯示什麼（欄位回到原值時清掉）
    property Item errorOwner: null
    property string errorText

    function reportError(field, invalid, text) {
        if (invalid) {
            errorOwner = field
            errorText = text
        } else if (errorOwner === field) {
            errorOwner = null
            errorText = ""
        }
    }

    objectName: "eqBandTable"
    spacing: 0

    Row {
        spacing: table.columnGap
        height: Theme.rowHeightCompact

        Repeater {
            model: [
                { name: "Number", text: qsTr("頻段"), width: table.numberWidth },
                { name: "Enabled", text: qsTr("啟用"), width: table.enabledWidth },
                { name: "Type", text: qsTr("類型"), width: table.typeWidth },
                { name: "Freq", text: qsTr("頻率"), width: table.freqWidth, right: true },
                { name: "Gain", text: qsTr("增益"), width: table.gainWidth + table.columnGap + table.readoutWidth },
                { name: "Q", text: qsTr("Q"), width: table.qWidth, right: true },
                { name: "Skip", text: "", width: table.skipWidth }
            ]
            // 不截斷：「啟用」欄只有 24 寬，表頭文字比欄寬長一點，伸進欄距裡。
            // 頻率與 Q 的數值靠右，表頭跟著靠右
            delegate: Text {
                required property var modelData
                objectName: "eqHeader" + modelData.name
                width: modelData.width
                horizontalAlignment: modelData.right ? Text.AlignRight : Text.AlignLeft
                anchors.verticalCenter: parent.verticalCenter
                text: modelData.text
                font: Theme.label
                color: Theme.inkMuted
            }
        }
    }
    Rectangle {
        width: table.width
        height: Theme.hairline
        color: Theme.line
    }
    Repeater {
        model: 10
        delegate: EqBandRow {
            required property int index
            width: table.width
            band: index
            owner: table
        }
    }
    Text {
        objectName: "eqBandError"
        width: table.width
        visible: table.errorText.length > 0
        topPadding: Theme.space2
        text: table.errorText
        font: Theme.small
        color: Theme.signal
        wrapMode: Text.Wrap
    }
    Text {
        objectName: "eqSkippedNote"
        width: table.width
        visible: Equalizer.skippedBands.length > 0
        topPadding: Theme.space2
        text: qsTr("第 %1 段不低於這首的上限頻率（%2），播放這首時略過。")
                  .arg(EqFormat.bandList(Equalizer.skippedBands)).arg(EqFormat.hz(Equalizer.nyquist))
        font: Theme.small
        color: Theme.inkMuted
        wrapMode: Text.Wrap
    }
}
