pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes
import QtQuick.Templates as T

// 訊號路徑節點圖（介面規範 §3，畫面規格 S-22）：固定六個節點，節點之間的線上寫那一段之後的
// 取樣率（線上方）與格式（線下方）。
// stages 是六個物件 { title, value, detail, rate, bits, state, link, name }：state 是 active（ink 實線框）、
// bypassed（inkMuted 虛線框）、idle（沒有播放，inkMuted 實線框）；link 為 true 時可以點、進 Tab 順序，
// 點擊、Enter、空白鍵發出 activated(index)；name 是報讀的整段名稱。
// 節點用固定數量的模型，stages 每秒換幾次也不會重建節點、不掉焦點。
// playing 時線上有流動的小點；暫停、減少動態、看不見時都停，動畫不跑就不會一直重畫。
Item {
    id: control

    property var stages: []
    property bool playing: false
    signal activated(int index)

    readonly property int stageCount: 6
    // 窄視窗時線縮短，仍放得下「352.8 kHz」與「32 bit 浮點」
    readonly property int gap: width >= 1200 ? Theme.space24 : 80
    readonly property real nodeWidth: (width - (stageCount - 1) * gap) / stageCount
    readonly property int nodeHeight: Theme.space24 + Theme.space2

    readonly property bool shown: visible && Window.visibility !== Window.Hidden
                                  && Window.visibility !== Window.Minimized
    // 減少動態時 motionPanel 是 0
    readonly property bool flowing: playing && shown && Theme.motionPanel > 0
    readonly property int flowPeriod: 2 * Theme.motionEnter
    // 小點在線上的位置（0–1），五段一起走
    property real phase: 0

    function advance(ms) {
        control.phase = (control.phase + ms / control.flowPeriod) % 1
    }

    implicitHeight: nodeHeight

    FrameAnimation {
        objectName: "signalFlowFrames"
        running: control.flowing && LowInterference.frameRateLimit === 0
        onTriggered: control.advance(frameTime * 1000)
    }
    // 播放中暫緩背景工作時每秒最多 30 次：FrameAnimation 只要在跑就照螢幕更新率重畫，所以換成計時器
    Timer {
        objectName: "signalFlowLimitTimer"
        interval: 34
        repeat: true
        running: control.flowing && LowInterference.frameRateLimit > 0
        onTriggered: control.advance(interval)
    }

    Repeater {
        id: nodes
        model: control.stageCount
        delegate: T.AbstractButton {
            id: node

            required property int index
            readonly property var stage: control.stages[index] ?? {}
            readonly property bool active: stage.state === "active"
            readonly property color inkColor: active ? Theme.ink : Theme.inkMuted

            objectName: "signalNode" + index
            x: Math.round(index * (control.nodeWidth + control.gap))
            width: Math.round(control.nodeWidth)
            height: control.nodeHeight
            enabled: stage.link ?? false
            focusPolicy: Qt.StrongFocus
            activeFocusOnTab: true
            leftPadding: control.gap >= Theme.space24 ? Theme.space3 : Theme.space2
            rightPadding: leftPadding
            topPadding: Theme.space3
            Accessible.role: enabled ? Accessible.Button : Accessible.StaticText
            Accessible.name: stage.name ?? ""

            onClicked: control.activated(index)
            Keys.onReturnPressed: control.activated(index)
            Keys.onEnterPressed: control.activated(index)

            contentItem: Item {
                Column {
                    width: parent.width
                    spacing: Theme.space1

                    Text {
                        width: parent.width
                        text: node.stage.title ?? ""
                        font: Theme.label
                        color: Theme.inkMuted
                        elide: Text.ElideRight
                    }
                    // 窄視窗時折成兩行，說明就只留一行，節點的高度不變
                    Text {
                        id: valueText
                        objectName: "signalNodeValue" + node.index
                        width: parent.width
                        text: node.stage.value ?? ""
                        // 「352.8 kHz」要放得進一行
                        font: control.nodeWidth < Theme.space24 ? Theme.small : Theme.bodyMedium
                        color: node.inkColor
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                    }
                    Text {
                        objectName: "signalNodeDetail" + node.index
                        width: parent.width
                        text: node.stage.detail ?? ""
                        font: Theme.small
                        color: Theme.inkMuted
                        wrapMode: Text.Wrap
                        maximumLineCount: valueText.lineCount > 1 ? 1 : 2
                        elide: Text.ElideRight
                    }
                }
            }

            background: Item {
                Rectangle {
                    anchors.fill: parent
                    color: node.hovered || node.down ? Theme.surfaceRaised : Theme.transparent
                    border.width: node.stage.state === "bypassed" ? 0 : Theme.hairline
                    border.color: node.active ? Theme.lineStrong : Theme.line
                    radius: Theme.radius0
                }
                Shape {
                    objectName: "signalNodeDashed" + node.index
                    anchors.fill: parent
                    visible: node.stage.state === "bypassed"
                    ShapePath {
                        strokeColor: Theme.lineStrong
                        strokeWidth: Theme.hairline
                        strokeStyle: ShapePath.DashLine
                        dashPattern: [4, 4]
                        fillColor: Theme.transparent
                        PathRectangle {
                            x: Theme.hairline / 2
                            y: Theme.hairline / 2
                            width: node.width - Theme.hairline
                            height: node.height - Theme.hairline
                        }
                    }
                }
                FocusFrame {
                    visible: node.visualFocus
                }
            }
            HoverHandler {
                cursorShape: node.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            }
        }
    }

    Repeater {
        model: control.stageCount - 1
        delegate: Item {
            id: link

            required property int index
            readonly property var stage: control.stages[index] ?? {}

            x: Math.round((index + 1) * control.nodeWidth + index * control.gap)
            width: control.gap
            height: control.nodeHeight

            Text {
                objectName: "signalRate" + link.index
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: line.top
                anchors.bottomMargin: Theme.space2
                text: link.stage.rate ?? ""
                font: Theme.monoSmall
                color: Theme.ink
            }
            Rectangle {
                id: line
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width
                height: Theme.hairline
                color: link.stage.state === "idle" ? Theme.line : Theme.lineStrong
            }
            Rectangle {
                objectName: "signalFlowDot" + link.index
                visible: control.flowing
                anchors.verticalCenter: line.verticalCenter
                x: control.phase * (link.width - width)
                width: 5 * Theme.hairline
                height: width
                radius: Theme.radius0
                color: Theme.amber
            }
            Text {
                objectName: "signalBits" + link.index
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: line.bottom
                anchors.topMargin: Theme.space2
                text: link.stage.bits ?? ""
                font: Theme.monoSmall
                color: Theme.inkMuted
            }
        }
    }
}
