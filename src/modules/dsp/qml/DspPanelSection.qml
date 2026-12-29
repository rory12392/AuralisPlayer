import QtQuick
import Auralis.Ui

// 輸出面板的「音訊處理」區塊（畫面規格 S-14，AC-21-2、AC-21-3、AC-21-7；order 30，排在 ReplayGain 之後）：
// 標籤「音訊處理」，每列「名稱＋Checkbox＋右側內容」。
// - 等化器（T-133）：Checkbox「開啟」＋預設組 Select（和設定頁同一份清單，切換立即生效）；DoP／原生 DSD
//   播放中右側註明「DSD 直通時無法使用」，開關與選單照樣能改。
// - 升頻（T-134）：upsampleSlot 放 UpsamplePanelRow（開關與狀態，單例 Upsample）。
// 下方按鈕「音訊處理設定」關面板、開設定頁的這個分區。值都在單例 Equalizer，設定頁改了這裡立即跟著變。
Column {
    id: section

    /// T-134「升頻」那一列的位置（等化器之後、按鈕之前）
    property alias upsampleSlot: upsampleSlot

    objectName: "dspPanelSection"
    spacing: Theme.space2

    Text {
        text: qsTr("音訊處理")
        font: Theme.label
        color: Theme.inkMuted
    }

    Item {
        width: section.width
        height: Math.max(eqName.implicitHeight, eqEnabled.implicitHeight, eqPreset.implicitHeight)

        Text {
            id: eqName
            width: Theme.space24
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("等化器")
            font: Theme.body
            color: Theme.ink
            elide: Text.ElideRight
        }
        Checkbox {
            id: eqEnabled
            objectName: "dspPanelEqEnabled"
            anchors.left: eqName.right
            anchors.leftMargin: Theme.space3
            anchors.verticalCenter: parent.verticalCenter
            // Checkbox 的文字靠上，往下移到和名稱同一條線
            anchors.verticalCenterOffset: (Theme.hitMin - Theme.lineBody) / 2
            text: qsTr("開啟")
            Accessible.name: qsTr("開啟等化器")
            checked: Equalizer.enabled
            onToggled: {
                Equalizer.enabled = checked
                checked = Qt.binding(() => Equalizer.enabled)
            }
        }
        Text {
            objectName: "dspPanelEqDsdNote"
            anchors.left: eqEnabled.right
            anchors.leftMargin: Theme.space3
            anchors.right: eqPreset.left
            anchors.rightMargin: Theme.space3
            anchors.verticalCenter: parent.verticalCenter
            horizontalAlignment: Text.AlignRight
            visible: Equalizer.dsdPassthrough
            text: qsTr("DSD 直通時無法使用")
            font: Theme.small
            color: Theme.inkMuted
            elide: Text.ElideRight
        }
        Select {
            id: eqPreset
            objectName: "dspPanelEqPreset"
            width: Theme.sidebarWidth
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            model: Equalizer.presets
            textRole: "name"
            Accessible.name: qsTr("等化器預設組")
            Binding on currentIndex {
                value: Equalizer.currentIndex
            }
            onActivated: index => {
                Equalizer.selectPreset(index)
                currentIndex = Equalizer.currentIndex
            }
        }
    }

    Column {
        id: upsampleSlot
        objectName: "dspPanelUpsampleSlot"
        width: section.width
        visible: children.length > 0
        spacing: Theme.space2

        UpsamplePanelRow {
            width: section.width
        }
    }

    Button {
        objectName: "dspPanelSettings"
        text: qsTr("音訊處理設定")
        onClicked: {
            Output.panelOpen = false
            Navigator.open("settings", { "section": "dsp", "request": Date.now() })
        }
    }
}
