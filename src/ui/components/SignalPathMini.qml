pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Templates as T

// 訊號路徑的精簡版（介面規範 §3，正在播放面板 S-11）：一列六個小節點，實心是有作用、空心是旁通或
// 沒有播放，右上是最後的格式。整塊是一個按鈕，點擊、Enter、空白鍵發出 clicked；停用時只顯示。
// stages 和 SignalPath 同一份（這裡只用 state 與 title）。不做動畫。
T.AbstractButton {
    id: control

    property var stages: []
    property string label
    // 最後的格式（送到 DAC）；沒有時由使用處寫「—」
    property string format

    readonly property int stageCount: 6
    readonly property int nodeSize: 10 * Theme.hairline
    // 有作用的中間各段，報讀用
    readonly property string activeNames: stages.slice(1, stageCount - 1)
                                                .filter(stage => stage.state === "active")
                                                .map(stage => stage.title).join(qsTr("、"))

    implicitHeight: Theme.lineLabel + Theme.space2 + nodeSize + 2 * Theme.space2
    focusPolicy: Qt.StrongFocus
    activeFocusOnTab: true
    topPadding: Theme.space2
    bottomPadding: Theme.space2
    Accessible.role: enabled ? Accessible.Button : Accessible.StaticText
    Accessible.name: label + " " + format
                     + (activeNames.length > 0 ? qsTr("，有作用：%1").arg(activeNames) : "")
    Accessible.description: enabled ? qsTr("開啟訊號頁") : ""

    Keys.onReturnPressed: control.clicked()
    Keys.onEnterPressed: control.clicked()

    contentItem: Item {
        Text {
            id: labelText
            anchors.left: parent.left
            anchors.top: parent.top
            text: control.label
            font: Theme.label
            color: Theme.inkMuted
        }
        Text {
            objectName: "signalMiniFormat"
            anchors.left: labelText.right
            anchors.leftMargin: Theme.space3
            anchors.right: parent.right
            anchors.top: parent.top
            text: control.format
            font: Theme.monoSmall
            color: Theme.ink
            horizontalAlignment: Text.AlignRight
            elide: Text.ElideRight
        }
        Item {
            id: row
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: control.nodeSize
            readonly property real pitch: (width - control.nodeSize) / (control.stageCount - 1)

            Repeater {
                model: control.stageCount
                delegate: Item {
                    id: node
                    required property int index
                    readonly property bool active: (control.stages[index] ?? {}).state === "active"
                    x: Math.round(index * row.pitch)
                    width: control.nodeSize
                    height: control.nodeSize

                    Rectangle {
                        objectName: "signalMiniNode" + node.index
                        anchors.fill: parent
                        color: node.active ? Theme.ink : Theme.transparent
                        border.width: Theme.hairline
                        border.color: node.active ? Theme.ink : Theme.inkMuted
                        radius: Theme.radius0
                    }
                    Rectangle {
                        visible: node.index < control.stageCount - 1
                        anchors.left: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.round((node.index + 1) * row.pitch) - node.x - control.nodeSize
                        height: Theme.hairline
                        color: Theme.lineStrong
                    }
                }
            }
        }
    }

    background: Rectangle {
        anchors.fill: parent
        anchors.leftMargin: -Theme.space2
        anchors.rightMargin: -Theme.space2
        color: control.hovered || control.down ? Theme.surfaceRaised : Theme.transparent
        radius: Theme.radius0
        FocusFrame {
            visible: control.visualFocus
        }
    }
    HoverHandler {
        cursorShape: control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
    }
}
