import QtQuick

// 安裝第三方外掛的警告（畫面規格 S-20，US-25 AC-25-2，T-178）：匯入選到不是官方 id 的外掛時，
// 或「檔案已變更」那一列按「重新確認…」時。欄位表（類型、版本、介面版本、資料夾）＋警告內文＋小字。
// 預設焦點在「取消」、Esc 關閉，關閉後焦點回到觸發的按鈕（returnFocus）。
// 安裝可以再移除，不是破壞性操作，所以確認鈕是 solid（default 變體），不是 signal。
Dialog {
    id: dialog

    /// Plugins.thirdPartyConfirmRequested 給的那份：{mode, id, name, typeText, version, abi, folder}
    property var request: ({})
    /// 關閉後焦點回到這個按鈕（「匯入外掛…」或那一列的「重新確認…」）；被銷毀時是 null。
    property Item returnFocus: null
    readonly property bool reconfirm: request.mode === "reconfirm"

    variant: "default"
    title: reconfirm ? qsTr("重新確認第三方外掛「%1」").arg(request.name ?? "")
                     : qsTr("安裝第三方外掛「%1」").arg(request.name ?? "")
    confirmText: reconfirm ? qsTr("確認並載入") : qsTr("安裝第三方外掛")
    onAccepted: Plugins.confirmThirdParty(dialog.request)
    onClosed: {
        if (dialog.returnFocus) {
            dialog.returnFocus.forceActiveFocus(Qt.OtherFocusReason)
        }
    }

    contentItem: Column {
        spacing: Theme.space4

        Grid {
            id: fields
            width: parent.width
            columns: 2
            columnSpacing: Theme.space4
            rowSpacing: Theme.space2
            verticalItemAlignment: Grid.AlignVCenter

            Text {
                text: qsTr("類型")
                font: Theme.label
                color: Theme.inkMuted
            }
            Text {
                objectName: "thirdPartyType"
                text: dialog.request.typeText ?? ""
                font: Theme.body
                color: Theme.ink
            }
            Text {
                text: qsTr("版本")
                font: Theme.label
                color: Theme.inkMuted
            }
            Text {
                objectName: "thirdPartyVersion"
                text: dialog.request.version ?? ""
                font: Theme.monoSmall
                color: Theme.ink
            }
            Text {
                id: abiLabel
                text: qsTr("介面版本")
                font: Theme.label
                color: Theme.inkMuted
            }
            Text {
                objectName: "thirdPartyAbi"
                text: String(dialog.request.abi ?? "")
                font: Theme.monoSmall
                color: Theme.ink
            }
            Text {
                text: qsTr("資料夾")
                font: Theme.label
                color: Theme.inkMuted
            }
            // 過長時中間省略，完整路徑在 ToolTip
            Text {
                id: folderText
                objectName: "thirdPartyFolder"
                width: fields.width - abiLabel.implicitWidth - fields.columnSpacing
                text: dialog.request.folder ?? ""
                font: Theme.monoSmall
                color: Theme.ink
                elide: Text.ElideMiddle
                Accessible.name: text

                HoverHandler {
                    id: folderHover
                }
                ToolTip {
                    visible: folderHover.hovered && folderText.truncated
                    text: folderText.text
                }
            }
        }

        Text {
            objectName: "thirdPartyWarning"
            width: parent.width
            text: qsTr("這個外掛不是 AuralisPlayer 官方的，來源沒有經過驗證。外掛和主程式有相同的權限，"
                       + "可以讀寫你的檔案、連上網路，不受本程式「只連線到 LRCLIB」的保證約束。")
            font: Theme.bodyMedium
            color: Theme.inkMuted
            wrapMode: Text.Wrap
        }
        Text {
            objectName: "thirdPartyNote"
            width: parent.width
            text: qsTr("只安裝你信任的作者提供的外掛。安裝後重新啟動才會載入，之後可以在外掛分區停用或移除。")
            font: Theme.small
            color: Theme.inkMuted
            wrapMode: Text.Wrap
        }
    }
}
