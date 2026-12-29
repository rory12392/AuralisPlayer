import QtQuick
import Auralis.Ui

// 全螢幕下列右邊的輸出狀態（畫面規格 S-15）：等寬「<格式>　<取樣率> / <位元深度>　<輸出路徑>」＋位元完美或原因。
// 超過 maximumWidth 時先截斷等寬的那一段，狀態標籤一定完整。
Row {
    id: status

    property real maximumWidth: Infinity

    spacing: Theme.space4

    Text {
        objectName: "fsOutputText"
        anchors.verticalCenter: parent.verticalCenter
        width: Math.min(implicitWidth, Math.max(0, status.maximumWidth - tagBox.width - status.spacing))
        text: {
            const codec = Player.readouts.length > 0 ? Player.readouts[0].value : ""
            const parts = Output.active ? [codec, Output.formatText, Output.pathName] : []
            return parts.filter(part => part && part !== "—").join("　")
        }
        font: Theme.monoSmall
        color: Theme.inkMuted
        elide: Text.ElideRight
    }
    Item {
        id: tagBox
        anchors.verticalCenter: parent.verticalCenter
        width: tag.width
        height: tag.height

        // signal 的小字疊在深色封面底色最亮的情形只有 4.37:1：底下墊一塊 bg（DESIGN §2.3）
        Rectangle {
            objectName: "fsStatusBack"
            anchors.fill: parent
            anchors.margins: -Theme.space2
            visible: tag.variant === "signal"
            color: Theme.bg
        }
        StatusTag {
            id: tag
            objectName: "fsStatusTag"
            text: Output.statusText
            variant: Output.statusVariant
        }
    }
}
