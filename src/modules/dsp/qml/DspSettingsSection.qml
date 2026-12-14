import QtQuick
import Auralis.Ui
import "EqFormat.js" as EqFormat

// 設定頁的「音訊處理」分區（畫面規格 S-16 第 3a 項，US-20、US-21；分區 id dsp、order 25）。
// 依處理順序分兩段，各有 label 小標，中間一條髮絲線：
// - 等化器（T-133）：開關、預設組、「平坦」的說明、前級增益、可能削波與「套用建議值」、10 段頻段表；
//   importSlot 放「匯入預設組…」（EqImportBlock，T-135）。
// - 外掛處理器（T-180）：PluginProcessorBlock（髮絲線、「外掛處理器」小標、每個外掛一列，
//   單例 PluginProcessors）；沒有外掛處理器時不顯示。
// - 升頻（T-134）：upsampleSlot 放 UpsampleBlock（髮絲線、「升頻」小標與各項，單例 Upsample）。
// 值都在單例 Equalizer（輸出面板的區塊讀同一份），每個值改了就寫進資料庫，沒有「儲存」鈕。
// 分區比視窗高時頁面垂直捲動：鍵盤焦點移到分區裡的元件時，把它捲進設定頁的可見範圍。
SettingsSection {
    id: section

    /// T-135「匯入預設組…」的位置（頻段表下方）
    property alias importSlot: importSlot
    /// T-134「升頻」那一段的位置（分區最下方）
    property alias upsampleSlot: upsampleSlot

    function isInside(item) {
        for (let p = item; p; p = p.parent) {
            if (p === section)
                return true
        }
        return false
    }

    // 往上找設定頁的 Flickable，把焦點元件捲進可見範圍（上下各留一點空間）
    function revealFocus() {
        const item = Window.activeFocusItem
        if (!item || !isInside(item))
            return
        let p = section.parent
        while (p && !(p instanceof Flickable))
            p = p.parent
        const flick = p as Flickable
        if (!flick)
            return
        const top = item.mapToItem(flick.contentItem, 0, 0).y
        const bottom = top + item.height
        const margin = Theme.space6
        if (top - margin < flick.contentY)
            flick.contentY = Math.max(0, top - margin)
        else if (bottom + margin > flick.contentY + flick.height)
            flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height,
                                                  bottom + margin - flick.height))
    }

    objectName: "dspSettingsSection"
    title: qsTr("音訊處理")
    sectionId: "dsp"

    Window.onActiveFocusItemChanged: section.revealFocus()

    Text {
        objectName: "eqSaveError"
        width: section.width
        visible: Equalizer.saveError.length > 0
        text: qsTr("預設組沒有存起來：%1。").arg(Equalizer.saveError)
        font: Theme.small
        color: Theme.signal
        wrapMode: Text.Wrap
    }

    Text {
        text: qsTr("等化器")
        font: Theme.label
        color: Theme.inkMuted
    }

    Checkbox {
        objectName: "eqEnabled"
        width: section.width
        text: qsTr("開啟等化器")
        description: Equalizer.dsdPassthrough
                     ? qsTr("依耳機或喇叭修正頻率響應。開啟後不再是位元完美。DSD 直通時無法使用。")
                     : qsTr("依耳機或喇叭修正頻率響應。開啟後不再是位元完美。")
        checked: Equalizer.enabled
        onToggled: {
            Equalizer.enabled = checked
            checked = Qt.binding(() => Equalizer.enabled)
        }
    }

    EqPresetRow {
        width: section.width
    }
    Text {
        objectName: "eqBuiltInNote"
        width: section.width
        visible: Equalizer.currentBuiltIn
        text: qsTr("「平坦」不能修改。要調整時先按「新增預設組」。")
        font: Theme.small
        color: Theme.inkMuted
        wrapMode: Text.Wrap
    }

    // 前級增益：−30 至 0 dB，0 在右端
    Item {
        width: section.width
        height: Math.max(preampName.implicitHeight, preampControl.implicitHeight)

        Text {
            id: preampName
            anchors.left: parent.left
            anchors.right: preampControl.left
            anchors.rightMargin: Theme.space4
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("前級增益")
            font: Theme.body
            color: Theme.ink
            elide: Text.ElideRight
        }
        Row {
            id: preampControl
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.space3

            Slider {
                id: preampSlider
                objectName: "eqPreamp"
                anchors.verticalCenter: parent.verticalCenter
                variant: "centered"
                label: qsTr("前級增益")
                enabled: !Equalizer.currentBuiltIn
                from: -30
                to: 0
                keyStep: 0.5
                Binding on value {
                    value: Equalizer.preamp
                }
                onMoved: {
                    const next = EqFormat.tenth(value)
                    if (next !== Equalizer.preamp)
                        Equalizer.setPreamp(next)
                }
            }
            Text {
                objectName: "eqPreampReadout"
                width: 2 * Theme.space8
                anchors.verticalCenter: parent.verticalCenter
                horizontalAlignment: Text.AlignRight
                text: EqFormat.db(Equalizer.preamp)
                font: Theme.monoSmall
                color: preampSlider.enabled ? Theme.ink : Theme.inkMuted
            }
        }
    }

    // 可能削波（AC-21-5）：設定的狀態，等化器關著也照樣提示
    Item {
        objectName: "eqClipWarning"
        width: section.width
        visible: Equalizer.mayClip
        height: visible ? Math.max(clipText.implicitHeight, applySuggested.implicitHeight) : 0

        Text {
            id: clipText
            anchors.left: parent.left
            anchors.right: applySuggested.left
            anchors.rightMargin: Theme.space4
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("可能削波：最大提升 %1，前級增益 %2。建議把前級增益設為 %3。")
                      .arg(EqFormat.db(Equalizer.maxBoost)).arg(EqFormat.db(Equalizer.preamp))
                      .arg(EqFormat.db(Equalizer.suggestedPreamp))
            font: Theme.small
            color: Theme.signal
            wrapMode: Text.Wrap
        }
        Button {
            id: applySuggested
            objectName: "eqApplySuggested"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("套用建議值")
            enabled: !Equalizer.currentBuiltIn
            onClicked: Equalizer.applySuggestedPreamp()
        }
    }

    EqBandTable {
        width: section.width
        enabled: !Equalizer.currentBuiltIn
    }

    Column {
        id: importSlot
        objectName: "eqImportSlot"
        width: section.width
        visible: children.length > 0
        spacing: Theme.space3

        EqImportBlock {
            width: section.width
        }
    }

    // T-180「外掛處理器」：等化器之後、升頻之前；沒有外掛處理器時整段不顯示
    PluginProcessorBlock {
        width: section.width
    }

    Column {
        id: upsampleSlot
        objectName: "dspUpsampleSlot"
        width: section.width
        visible: children.length > 0
        spacing: Theme.space3

        UpsampleBlock {
            width: section.width
        }
    }
}
