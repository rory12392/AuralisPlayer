pragma ComponentBehavior: Bound
import QtQuick
import Auralis.Ui

// 迷你播放器（畫面規格 S-19，US-24）：400×128 無框視窗，左邊封面，右邊曲名與「置頂」「回到主視窗」、
// 藝人、目前歌詞一行、上一首／播放／下一首；沒有進度條與音量（AC-24-2）。
// 核心的視窗模式（WindowMode）建立並顯示本視窗、隱藏主視窗；回主視窗一律呼叫 WindowMode.showMain()
// （「回到主視窗」、Ctrl+M、Alt+F4），不結束程式。工作列「關閉視窗」由核心當成回主視窗。
// 位置與置頂存在 LYR/mini/*（MiniPlayerSettings），主題跟主程式（Theme，AC-24-4）。
Window {
    id: mini

    // 沒有曲目或已停止：曲名寫「尚未播放」，藝人與歌詞空白
    readonly property bool idle: !Player.hasTrack || Player.stopped
    // 目前歌詞一行：只有同步歌詞才有，第一行之前與沒有同步歌詞時空白（列的位置不動）
    readonly property string lyricLine: !mini.idle && Lyrics.state === "synced" && Lyrics.currentLine >= 0
                                        && Lyrics.currentLine < Lyrics.lines.length
                                        ? Lyrics.lines[Lyrics.currentLine] : ""
    // 封面邊長＝視窗高扣掉上下內距（128 − 2×12）
    readonly property int coverSide: Theme.space24 + Theme.space2

    width: 400
    height: 128
    minimumWidth: 400
    maximumWidth: 400
    minimumHeight: 128
    maximumHeight: 128
    flags: Qt.Window | Qt.FramelessWindowHint | (MiniPlayerSettings.topmost ? Qt.WindowStaysOnTopHint : 0)
    color: Theme.surface
    // 同主視窗：播放中「<曲名> - <藝人> — AuralisPlayer」，沒有藝人時省略「 - <藝人>」
    title: !Player.playing ? qsTr("AuralisPlayer")
           : Player.artist.length > 0 ? qsTr("%1 - %2 — AuralisPlayer").arg(Player.title).arg(Player.artist)
           : qsTr("%1 — AuralisPlayer").arg(Player.title)

    // 記住的位置還在某個螢幕裡就照用，否則（第一次、螢幕拔掉了）放主螢幕工作區右下角（AC-24-3）
    function placeOnScreen() {
        const p = MiniPlayerSettings.initialPosition(mini.width, mini.height, Theme.space6)
        mini.x = p.x
        mini.y = p.y
        saveTimer.stop()
    }

    function savePosition() {
        saveTimer.stop()
        MiniPlayerSettings.savePosition(mini.x, mini.y)
    }

    Component.onCompleted: mini.placeOnScreen()
    // 再次切過來時重新檢查（隱藏期間螢幕可能換了）；隱藏前把還沒寫的位置寫掉
    onVisibleChanged: {
        if (mini.visible)
            mini.placeOnScreen()
        else if (saveTimer.running)
            mini.savePosition()
    }
    // 拖曳移動時位置一直變，停下來一會兒才寫設定
    onXChanged: if (mini.visible) saveTimer.restart()
    onYChanged: if (mini.visible) saveTimer.restart()

    Timer {
        id: saveTimer
        interval: 500
        onTriggered: mini.savePosition()
    }

    Connections {
        target: Qt.application
        function onAboutToQuit() {
            if (saveTimer.running)
                mini.savePosition()
        }
    }

    Item {
        id: content
        objectName: "miniContent"
        anchors.fill: parent
        focus: true

        // 空白鍵＝播放／暫停：同主視窗，按鈕沒有用掉空白鍵時才傳到這裡
        Keys.onSpacePressed: event => {
            if (event.isAutoRepeat)
                return
            Player.togglePause()
        }
        Shortcut {
            sequence: "Ctrl+Right"
            onActivated: Player.next()
        }
        Shortcut {
            sequence: "Ctrl+Left"
            onActivated: Player.previous()
        }
        // Ctrl+M 與 Alt+F4 都是回主視窗（DESIGN §7、S-19），不結束程式
        Shortcut {
            sequences: ["Ctrl+M", "Alt+F4"]
            onActivated: WindowMode.showMain()
        }

        // 拖曳不是按鈕的地方＝系統移動視窗；不從按鈕手上搶走拖曳
        DragHandler {
            target: null
            grabPermissions: PointerHandler.TakeOverForbidden
            onActiveChanged: {
                if (active)
                    mini.startSystemMove()
            }
        }

        Rectangle {
            anchors.fill: parent
            color: Theme.surface
            border.width: Theme.hairline
            border.color: Theme.ink
        }

        Cover {
            objectName: "miniCover"
            x: Theme.space3
            y: Theme.space3
            size: mini.coverSide
            source: mini.idle ? "" : Player.coverUrl
            albumName: mini.idle ? "" : Player.album
        }

        Column {
            id: info
            x: Theme.space3 + mini.coverSide + Theme.space3
            y: Theme.space3
            width: mini.width - info.x - Theme.space3

            // ① 曲名＋置頂、回到主視窗
            Item {
                width: info.width
                height: Theme.hitMin

                Text {
                    id: titleText
                    objectName: "miniTitle"
                    anchors.left: parent.left
                    anchors.right: buttons.left
                    anchors.rightMargin: Theme.space2
                    anchors.verticalCenter: parent.verticalCenter
                    text: mini.idle ? qsTr("尚未播放") : Player.title
                    font: Theme.bodyMedium
                    color: mini.idle ? Theme.inkMuted : Theme.ink
                    elide: Text.ElideRight
                    maximumLineCount: 1

                    HoverHandler {
                        id: titleHover
                    }
                    ToolTip {
                        visible: titleHover.hovered && titleText.truncated
                        text: titleText.text
                    }
                }

                Row {
                    id: buttons
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.space1

                    // 置頂時是選取外觀，文字是要做的事
                    IconButton {
                        objectName: "miniPin"
                        iconName: "pin"
                        text: MiniPlayerSettings.topmost ? qsTr("取消置頂") : qsTr("置頂")
                        checked: MiniPlayerSettings.topmost
                        onClicked: MiniPlayerSettings.setTopmost(!MiniPlayerSettings.topmost)
                    }
                    IconButton {
                        objectName: "miniMainWindow"
                        iconName: "main-window"
                        text: qsTr("回到主視窗")
                        onClicked: WindowMode.showMain()
                    }
                }
            }

            // ② 藝人
            Text {
                objectName: "miniArtist"
                width: info.width
                height: Theme.lineSmall
                text: mini.idle ? "" : Player.artist
                font: Theme.small
                color: Theme.inkMuted
                elide: Text.ElideRight
                maximumLineCount: 1
            }

            // ③ 目前歌詞一行：截斷不捲動
            Text {
                objectName: "miniLyric"
                width: info.width
                height: Theme.lineSmall
                text: mini.lyricLine
                font: Theme.small
                color: Theme.ink
                elide: Text.ElideRight
                maximumLineCount: 1
            }

            // ④ 上一首、播放／暫停、下一首
            Row {
                height: Theme.space12
                spacing: Theme.space2

                IconButton {
                    objectName: "miniPrevious"
                    anchors.verticalCenter: parent.verticalCenter
                    iconName: "previous"
                    text: qsTr("上一首")
                    enabled: Player.canPlay
                    onClicked: Player.previous()
                }
                IconButton {
                    objectName: "miniPlay"
                    anchors.verticalCenter: parent.verticalCenter
                    variant: "round"
                    iconName: Player.playing ? "pause" : "play"
                    text: Player.playing ? qsTr("暫停") : qsTr("播放")
                    enabled: Player.canPlay
                    onClicked: Player.togglePause()
                }
                IconButton {
                    objectName: "miniNext"
                    anchors.verticalCenter: parent.verticalCenter
                    iconName: "next"
                    text: qsTr("下一首")
                    enabled: Player.canPlay
                    onClicked: Player.next()
                }
            }
        }
    }
}
