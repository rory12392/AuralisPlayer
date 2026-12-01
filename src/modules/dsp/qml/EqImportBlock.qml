pragma ComponentBehavior: Bound
import QtQuick
import Auralis.Ui
import "EqFormat.js" as EqFormat

// 「匯入預設組…」（畫面規格 S-16 第 3a 項，AC-21-4）：按鈕與說明，結果在按鈕下方。
// 解讀與建立預設組在單例 EqImport；這裡只顯示它的結果。結果留到下一次匯入，離開設定頁時清掉。
// 略過的行全部列出（等寬），超過 10 列時這一塊固定 10 列高、內部捲動。
Column {
    id: block

    readonly property bool succeeded: EqImport.status === "success"
    readonly property int maxVisibleRows: 10

    spacing: Theme.space2
    // 關閉程式時單例可能比畫面先被拆掉（是 null），要防呆
    Component.onDestruction: {
        if (EqImport)
            EqImport.clear()
    }

    FontMetrics {
        id: rowMetrics
        font: Theme.monoSmall
    }

    Item {
        width: block.width
        height: Math.max(description.implicitHeight, importButton.implicitHeight)

        Text {
            id: description
            anchors.left: parent.left
            anchors.right: importButton.left
            anchors.rightMargin: Theme.space4
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("讀取 AutoEQ 或 Equalizer APO 的參數文字檔（.txt），不修改原檔。")
            font: Theme.small
            color: Theme.inkMuted
            wrapMode: Text.Wrap
        }
        Button {
            id: importButton
            objectName: "eqImportButton"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("匯入預設組…")
            onClicked: EqImport.choose()
        }
    }

    Text {
        objectName: "eqImportSuccess"
        width: block.width
        visible: block.succeeded
        text: qsTr("已匯入「%1」：%2 段，前級增益 %3。").arg(EqImport.presetName)
                  .arg(EqImport.bandCount).arg(EqFormat.db(EqImport.preamp))
        font: Theme.small
        color: Theme.ink
        wrapMode: Text.Wrap
    }

    Text {
        objectName: "eqImportPreampNote"
        width: block.width
        visible: block.succeeded && EqImport.preampClamped
        text: qsTr("前級增益 %1 超出範圍，改用 0 dB。").arg(EqFormat.db(EqImport.originalPreamp))
        font: Theme.small
        color: Theme.ink
        wrapMode: Text.Wrap
    }

    ListView {
        id: skippedList
        objectName: "eqImportSkipped"
        width: block.width
        visible: block.succeeded && count > 0
        height: Math.min(count, block.maxVisibleRows) * rowMetrics.height
        model: EqImport.skippedLines
        clip: true
        interactive: count > block.maxVisibleRows
        boundsBehavior: Flickable.StopAtBounds
        Accessible.role: Accessible.List
        Accessible.name: qsTr("略過的行")
        ScrollBar.vertical: ScrollBar {}
        WheelScroll {
            objectName: "eqImportSkippedWheel"
            flickable: skippedList
            lineHeight: rowMetrics.height
        }

        delegate: Text {
            required property var modelData

            width: skippedList.width - Theme.space2
            height: rowMetrics.height
            text: qsTr("第 %1 行　%2　%3").arg(modelData.line).arg(modelData.text).arg(modelData.reason)
            font: Theme.monoSmall
            color: Theme.inkMuted
            elide: Text.ElideRight
        }
    }

    Text {
        objectName: "eqImportFailure"
        width: block.width
        visible: EqImport.status === "failure"
        text: qsTr("無法匯入「%1」：%2。").arg(EqImport.fileName).arg(EqImport.failure)
        font: Theme.small
        color: Theme.signal
        wrapMode: Text.Wrap
    }
}
