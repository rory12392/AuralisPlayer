import QtQuick

// 狀態標籤（介面規範 §3）：6px 方形指示點＋文字（文字一定要有，不只靠顏色）。
// variant：neutral（ink 點）、amber（琥珀點，例：位元完美）、signal（錯誤）、idle（空心點）。
Row {
    id: tag

    property string text
    property string variant: "neutral"

    readonly property int dotSize: 6
    readonly property color dotColor: variant === "amber" ? Theme.amber
                                      : variant === "signal" ? Theme.signal
                                      : Theme.ink

    spacing: Theme.space2
    Accessible.role: Accessible.StaticText
    Accessible.name: text

    Item {
        anchors.verticalCenter: parent.verticalCenter
        width: tag.dotSize
        height: tag.dotSize

        Rectangle {
            anchors.fill: parent
            radius: Theme.radius0
            color: tag.variant === "idle" ? Theme.transparent : tag.dotColor
            border.width: tag.variant === "idle" ? Theme.hairline : 0
            border.color: Theme.inkMuted
        }
    }

    Text {
        anchors.verticalCenter: parent.verticalCenter
        text: tag.text
        font: Theme.label
        color: tag.variant === "amber" ? Theme.amber
               : tag.variant === "signal" ? Theme.signal
               : tag.variant === "idle" ? Theme.inkMuted
               : Theme.ink
    }
}
