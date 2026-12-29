import QtQuick
import Auralis.Ui
import "EqFormat.js" as EqFormat

// 頻段表的一列（畫面規格 S-16 第 3a 項「頻段表」，AC-21-1）：段號、啟用、類型、頻率、增益（滑桿＋讀數）、Q、略過。
// Tab 順序就是元件的排列順序：啟用 → 類型 → 頻率 → 增益 → Q。值都從單例 Equalizer 讀、改了就交回去
// （它立即生效並寫進資料庫）；它不收的值（超出範圍）由 Equalizer 的通知把畫面拉回原值。
// 停用的段整列文字 inkMuted，數值照樣能改。
Item {
    id: row

    /// 0 起算的段號
    required property int band
    /// 欄寬與錯誤行（EqBandTable）
    required property EqBandTable owner

    readonly property var values: Equalizer.bands[band] ?? ({})
    readonly property int number: band + 1
    // 內建的「平坦」不能改：整張表停用，段號與增益讀數和 NumberField 一樣用停用色
    readonly property color textColor: !enabled ? Theme.inkFaint : values.enabled ? Theme.ink : Theme.inkMuted

    objectName: "eqBandRow" + band
    implicitHeight: Theme.rowHeightCompact

    Row {
        anchors.verticalCenter: parent.verticalCenter
        spacing: row.owner.columnGap

        Text {
            width: row.owner.numberWidth
            anchors.verticalCenter: parent.verticalCenter
            text: row.number
            font: Theme.monoSmall
            color: row.textColor
        }
        Item {
            width: row.owner.enabledWidth
            height: row.height
            Checkbox {
                id: enabledBox
                objectName: "eqBandEnabled" + row.band
                anchors.verticalCenter: parent.verticalCenter
                // Checkbox 的方框對齊文字第一行（靠上），往下移到和同一列的數值置中
                anchors.verticalCenterOffset: (Theme.hitMin - Theme.lineBody) / 2
                checked: row.values.enabled === true
                Accessible.name: qsTr("第 %1 段 啟用").arg(row.number)
                onToggled: {
                    Equalizer.setBandEnabled(row.band, checked)
                    checked = Qt.binding(() => row.values.enabled === true)
                }
            }
        }
        Select {
            id: typeSelect
            objectName: "eqBandType" + row.band
            width: row.owner.typeWidth
            anchors.verticalCenter: parent.verticalCenter
            model: Equalizer.typeOptions
            Accessible.name: qsTr("第 %1 段 類型").arg(row.number)
            // 選中項一律由 Equalizer 算出；點選時控制項自己寫 currentIndex，用 Binding 才不會斷開
            Binding on currentIndex {
                value: row.values.typeIndex ?? 0
            }
            onActivated: index => {
                Equalizer.setBandType(row.band, index)
                currentIndex = row.values.typeIndex ?? 0
            }
        }
        NumberField {
            id: freqField
            objectName: "eqBandFreq" + row.band
            width: row.owner.freqWidth
            anchors.verticalCenter: parent.verticalCenter
            label: qsTr("第 %1 段 頻率").arg(row.number)
            value: row.values.freq ?? 1000
            from: 20
            to: 20000
            decimals: 0
            grouping: true
            unit: "Hz"
            step: Math.pow(2, 1 / 12)
            logStep: true
            errorText: qsTr("第 %1 段的頻率要在 20–20,000 Hz 之間。").arg(row.number)
            onCommitted: v => Equalizer.setBandFrequency(row.band, v)
            onInvalidChanged: row.owner.reportError(freqField, invalid, errorText)
        }
        Slider {
            id: gainSlider
            objectName: "eqBandGain" + row.band
            width: row.owner.gainWidth
            anchors.verticalCenter: parent.verticalCenter
            variant: "centered"
            label: qsTr("第 %1 段 增益").arg(row.number)
            from: -15
            to: 15
            keyStep: 0.5
            // 拖曳與左右鍵會直接寫 value：用 Binding，Equalizer 的值變了（含被拒絕時）照樣拉回來
            Binding on value {
                value: row.values.gain ?? 0
            }
            onMoved: {
                const next = EqFormat.tenth(value)
                if (next !== row.values.gain)
                    Equalizer.setBandGain(row.band, next)
            }
        }
        Text {
            objectName: "eqBandGainReadout" + row.band
            width: row.owner.readoutWidth
            anchors.verticalCenter: parent.verticalCenter
            horizontalAlignment: Text.AlignRight
            text: EqFormat.db(row.values.gain ?? 0)
            font: Theme.monoSmall
            color: row.textColor
        }
        NumberField {
            id: qField
            objectName: "eqBandQ" + row.band
            width: row.owner.qWidth
            anchors.verticalCenter: parent.verticalCenter
            label: qsTr("第 %1 段 Q").arg(row.number)
            value: row.values.q ?? 1
            from: 0.1
            to: 10
            decimals: 2
            step: 0.05
            errorText: qsTr("第 %1 段的 Q 要在 0.10–10.00 之間。").arg(row.number)
            onCommitted: v => Equalizer.setBandQ(row.band, v)
            onInvalidChanged: row.owner.reportError(qField, invalid, errorText)
        }
        Text {
            objectName: "eqBandSkipped" + row.band
            width: row.owner.skipWidth
            anchors.verticalCenter: parent.verticalCenter
            visible: row.values.skipped === true
            text: qsTr("略過")
            font: Theme.small
            color: Theme.inkMuted
        }
    }
}
