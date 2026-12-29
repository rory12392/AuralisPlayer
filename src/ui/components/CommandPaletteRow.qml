import QtQuick
import QtQuick.Templates as T

// 指令面板的一列（畫面規格 S-23）：小標、結果、「顯示全部結果」、指令或第二層選項。
// 選取列是 surfaceRaised 底＋左側 3px 琥珀線。鍵盤焦點一直在輸入框，這裡只接滑鼠。
T.ItemDelegate {
    id: row

    required property int index
    required property int kind
    required property string title
    required property string subtitle
    required property string detail
    // 第二層：目前用的那一項
    required property bool marked
    // 停用的指令是 false：淡色、不能選
    required property bool usable

    readonly property bool header: kind === PaletteModel.Header
    readonly property bool selected: !header && index === PaletteModel.currentIndex
    readonly property color ink: usable ? Theme.ink : Theme.inkFaint
    readonly property color muted: usable ? Theme.inkMuted : Theme.inkFaint

    implicitHeight: header ? Theme.rowHeightCompact : Theme.rowHeight
    leftPadding: Theme.space6
    rightPadding: Theme.space6
    enabled: !header && usable
    focusPolicy: Qt.NoFocus
    text: title
    Accessible.role: header ? Accessible.Heading : Accessible.ListItem
    Accessible.name: [title, subtitle, marked ? qsTr("目前") : "", detail].filter(part => part.length > 0).join(" ")
    Accessible.selected: selected

    contentItem: Item {
        Text {
            visible: row.header
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Theme.space1
            text: row.title
            font: Theme.label
            color: Theme.inkMuted
        }

        // 標題 · 次要：放不下時先縮標題以外的，標題最多佔到右欄前面
        Text {
            id: titleText
            objectName: "paletteTitle"
            visible: !row.header
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(implicitWidth, detailText.x - Theme.space4)
            text: row.title
            textFormat: Text.PlainText
            font: Theme.bodyMedium
            color: row.ink
            elide: Text.ElideRight
        }
        Text {
            visible: !row.header && row.subtitle.length > 0 && width > Theme.space6
            anchors.left: titleText.right
            anchors.leftMargin: Theme.space3
            anchors.right: detailText.left
            anchors.rightMargin: Theme.space4
            anchors.baseline: titleText.baseline
            text: row.subtitle
            textFormat: Text.PlainText
            font: Theme.small
            color: row.muted
            elide: Text.ElideRight
        }
        Text {
            id: detailText
            visible: !row.header
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(implicitWidth, parent.width / 2)
            text: row.marked ? qsTr("目前") : row.detail
            textFormat: Text.PlainText
            // 結果右邊是格式與長度；指令右邊是目前的值（文字）
            font: row.kind === PaletteModel.Result ? Theme.monoSmall : Theme.small
            color: row.muted
            elide: Text.ElideRight
        }
    }

    background: Rectangle {
        radius: Theme.radius0
        color: row.selected || row.hovered || row.down ? Theme.surfaceRaised : Theme.transparent

        // 組與組之間的線
        Rectangle {
            visible: row.header && row.index > 0
            anchors { left: parent.left; right: parent.right; top: parent.top }
            height: Theme.hairline
            color: Theme.lineFaint
        }
        Rectangle {
            objectName: "paletteMark"
            visible: row.selected
            anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
            width: 3 * Theme.hairline
            color: Theme.amber
        }
    }
}
