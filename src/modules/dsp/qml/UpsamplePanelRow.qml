import QtQuick
import Auralis.Ui

// 輸出面板「音訊處理」區塊的升頻列（畫面規格 S-14；放在區塊的 upsampleSlot）：
// 名稱「升頻」＋Checkbox「開啟」＋右側狀態（和設定頁的狀態行同一份，升頻中只寫「44.1 → 352.8 kHz」）。
// 外掛不可用時開關停用、右側寫原因。設定頁改了這裡立即跟著變，出錯被自動關閉時兩邊一起取消勾選。
Item {
    id: row

    readonly property string reasonKind: Upsample.reasonKind

    objectName: "upsamplePanelRow"
    // 和上面等化器那一列（右側是 Select）同高
    height: Math.max(Theme.controlHeight, upsampleName.implicitHeight, upsampleEnabled.implicitHeight)

    Text {
        id: upsampleName
        width: Theme.space24
        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        text: qsTr("升頻")
        font: Theme.body
        color: Theme.ink
        elide: Text.ElideRight
    }
    Checkbox {
        id: upsampleEnabled
        objectName: "dspPanelUpsampleEnabled"
        anchors.left: upsampleName.right
        anchors.leftMargin: Theme.space3
        anchors.verticalCenter: parent.verticalCenter
        // Checkbox 的文字靠上，往下移到和名稱同一條線
        anchors.verticalCenterOffset: (Theme.hitMin - Theme.lineBody) / 2
        text: qsTr("開啟")
        Accessible.name: qsTr("開啟升頻")
        enabled: Upsample.available
        checked: Upsample.enabled
        onToggled: {
            Upsample.enabled = checked
            checked = Qt.binding(() => Upsample.enabled)
        }
    }
    Text {
        objectName: "dspPanelUpsampleStatus"
        anchors.left: upsampleEnabled.right
        anchors.leftMargin: Theme.space3
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        horizontalAlignment: Text.AlignRight
        visible: text.length > 0
        text: row.reasonKind === "disabled"
              ? qsTr("升頻外掛已停用")
              : row.reasonKind === "version"
                ? qsTr("升頻外掛版本不符")
                : row.reasonKind === "initFailed"
                  ? qsTr("升頻外掛初始化失敗")
                  : row.reasonKind === "suspectedCrash"
                    ? qsTr("升頻外掛疑似造成當掉")
                    : row.reasonKind === "fileChanged"
                      ? qsTr("升頻外掛檔案已變更")
                      : row.reasonKind === "damaged"
                        ? qsTr("升頻外掛檔案不符或損毀")
                        : Upsample.missingPluginId.length > 0
                          ? qsTr("上次選的升頻外掛這次沒有載入")
                          : Upsample.panelStatusText
        font: Theme.monoSmall
        color: Theme.inkMuted
        elide: Text.ElideRight
    }
}
