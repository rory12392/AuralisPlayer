import QtQuick
import Auralis.Ui
import "UpsampleReason.js" as UpsampleReason

// 設定頁「音訊處理」分區的升頻段（畫面規格 S-16 第 3a 項，US-20、AC-22-1；放在分區的 upsampleSlot）：
// 髮絲線、小標「升頻」、「開啟升頻」與說明、外掛不可用時的原因＋「外掛設定」、上限取樣率、
// 兩個以上外掛時的「升頻外掛」擇一、外掛做得到時的「DSD 重新調變」（US-31）、狀態行。值都在單例 Upsample（輸出面板的升頻列讀同一份），
// 改了立即生效，沒有「儲存」鈕。
Column {
    id: block

    /// 外掛不可用時的原因種類（依核心的外掛狀態，見 Upsample.reasonKind；可用時空字串）
    readonly property string reasonKind: Upsample.reasonKind

    objectName: "upsampleBlock"
    spacing: Theme.space3
    // 每次開設定頁重新問外掛能不能重新調變（外掛的設定檔可能改過）
    Component.onCompleted: Upsample.refreshRemodulation()

    Rectangle {
        width: block.width
        height: Theme.hairline
        color: Theme.line
    }

    Text {
        text: qsTr("升頻")
        font: Theme.label
        color: Theme.inkMuted
    }

    Checkbox {
        objectName: "upsampleEnabled"
        width: block.width
        text: qsTr("開啟升頻")
        description: qsTr("把 PCM 曲目升到輸出裝置支援的最高同族取樣率。開啟後不再是位元完美。"
                          + "DSD 曲目不升頻。")
        enabled: Upsample.available
        checked: Upsample.enabled
        onToggled: {
            Upsample.enabled = checked
            checked = Qt.binding(() => Upsample.enabled)
        }
    }

    // 外掛不可用（AC-20-0）：原因＋「外掛設定」（捲到「外掛」分區），播放照常
    Item {
        objectName: "upsampleUnavailable"
        width: block.width
        visible: !Upsample.available
        height: visible ? Math.max(reasonText.implicitHeight, pluginSettings.implicitHeight) : 0

        Text {
            id: reasonText
            objectName: "upsampleReason"
            anchors.left: parent.left
            anchors.right: pluginSettings.left
            anchors.rightMargin: Theme.space4
            anchors.verticalCenter: parent.verticalCenter
            text: block.reasonKind === "disabled"
                  ? qsTr("升頻外掛已停用，可以在「外掛」分區啟用。")
                  : block.reasonKind === "version"
                    ? qsTr("升頻外掛版本不符，請重新安裝主程式。")
                    : block.reasonKind === "initFailed"
                      ? qsTr("升頻外掛初始化失敗，已停用。")
                      : block.reasonKind === "suspectedCrash"
                        ? qsTr("升頻外掛疑似造成當掉，已停用。")
                        : block.reasonKind === "fileChanged"
                          ? qsTr("升頻外掛檔案已變更，未載入。")
                          : qsTr("升頻外掛檔案不符或損毀。")
            font: Theme.small
            color: block.reasonKind === "disabled" ? Theme.inkMuted : Theme.signal
            wrapMode: Text.Wrap
        }
        Button {
            id: pluginSettings
            objectName: "upsamplePluginSettings"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("外掛設定")
            onClicked: Navigator.open("settings", { "section": "plugins", "request": Date.now() })
        }
    }

    Item {
        width: block.width
        height: Math.max(maxRateName.implicitHeight, maxRates.implicitHeight)

        Text {
            id: maxRateName
            anchors.left: parent.left
            anchors.right: maxRates.left
            anchors.rightMargin: Theme.space4
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("上限取樣率")
            font: Theme.body
            color: Theme.ink
            elide: Text.ElideRight
        }
        SegmentedControl {
            id: maxRates
            objectName: "upsampleMaxRate"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            label: qsTr("上限取樣率")
            model: Upsample.maxRateOptions
            // 選中項一律由設定算出；控制項點選時會自己寫 currentIndex，用 Binding 才不會斷開
            Binding on currentIndex {
                value: Upsample.maxRateIndex
            }
            onActivated: index => {
                Upsample.selectMaxRate(index)
                currentIndex = Upsample.maxRateIndex
            }
        }
    }

    // 兩個以上升頻外掛時才出現（AC-22-1 的擇一）
    Item {
        objectName: "upsamplePluginRow"
        width: block.width
        visible: Upsample.pluginOptions.length > 1
        height: visible ? Math.max(pluginName.implicitHeight, plugins.implicitHeight) : 0

        Text {
            id: pluginName
            anchors.left: parent.left
            anchors.right: plugins.left
            anchors.rightMargin: Theme.space4
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("升頻外掛")
            font: Theme.body
            color: Theme.ink
            elide: Text.ElideRight
        }
        SegmentedControl {
            id: plugins
            objectName: "upsamplePlugin"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            label: qsTr("升頻外掛")
            model: Upsample.pluginOptions
            Binding on currentIndex {
                value: Upsample.pluginIndex
            }
            onActivated: index => {
                Upsample.selectPlugin(index)
                currentIndex = Upsample.pluginIndex
            }
        }
    }

    // 作用中的外掛能把 DSD 再調變成更高的 DSD 時才出現（US-31，AC-31-4）；說明較長，放在可以換行的文字
    Item {
        objectName: "upsampleRemodulateRow"
        width: block.width
        visible: Upsample.remodulateAvailable
        height: visible ? Math.max(remodulateNames.implicitHeight, remodulate.implicitHeight) : 0

        Column {
            id: remodulateNames
            anchors.left: parent.left
            anchors.right: remodulate.left
            anchors.rightMargin: Theme.space4
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.space1

            Text {
                width: remodulateNames.width
                text: qsTr("DSD 重新調變")
                font: Theme.body
                color: Theme.ink
                elide: Text.ElideRight
            }
            Text {
                id: remodulateNote
                objectName: "upsampleRemodulateNote"
                width: remodulateNames.width
                text: qsTr("把 DSD 曲目轉成高取樣率 PCM，再調變成更高的 DSD 速率。開啟後 DSD 不再是位元完美。")
                      + (Upsample.enabled ? "" : qsTr("開啟升頻後才能使用。"))
                font: Theme.small
                color: Theme.inkMuted
                wrapMode: Text.Wrap
            }
        }
        Checkbox {
            id: remodulate
            objectName: "upsampleRemodulate"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("開啟")
            Accessible.name: qsTr("開啟 DSD 重新調變")
            Accessible.description: remodulateNote.text
            enabled: Upsample.enabled
            checked: Upsample.remodulateDsd
            onToggled: {
                Upsample.remodulateDsd = checked
                checked = Qt.binding(() => Upsample.remodulateDsd)
            }
        }
    }

    // 狀態行：上次選的外掛沒載入時寫這件事，否則寫目前這首（升頻關閉、停止時不顯示）
    Text {
        objectName: "upsampleStatus"
        width: block.width
        visible: text.length > 0
        text: Upsample.missingPluginId.length > 0
              ? qsTr("上次選的升頻外掛「%1」這次沒有載入，升頻已關閉。")
                    .arg(UpsampleReason.name(Plugins.rows, Upsample.missingPluginId))
              : Upsample.statusText
        font: Theme.monoSmall
        color: Theme.inkMuted
        wrapMode: Text.Wrap
    }
}
