import QtQuick

// 上排的指令面板入口（畫面規格 S-02 上排、S-23）：看起來是底線樣式的搜尋框，按下打開面板，
// 右邊標 Ctrl K。寬度和 v1.4 的搜尋框相同，上排放不下時由 TopBar 縮窄。
Item {
    id: entry

    implicitWidth: Theme.panelWidth - Theme.space12
    implicitHeight: Theme.controlHeight
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: qsTr("搜尋或輸入指令（Ctrl+K）")
    Accessible.onPressAction: PaletteModel.open()

    // 滑鼠按下不拿焦點：關閉面板後焦點回到原本的元件
    readonly property bool visualFocus: activeFocus
    readonly property bool hot: hover.hovered || tap.pressed

    Keys.onReturnPressed: PaletteModel.open()
    Keys.onEnterPressed: PaletteModel.open()
    Keys.onSpacePressed: PaletteModel.open()

    HoverHandler { id: hover }
    TapHandler {
        id: tap
        onTapped: PaletteModel.open()
    }

    Icon {
        id: icon
        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        name: "search"
        tone: "muted"
    }
    Text {
        objectName: "paletteButtonHint"
        anchors.left: icon.right
        anchors.leftMargin: Theme.space2
        anchors.right: keys.left
        anchors.rightMargin: Theme.space2
        anchors.verticalCenter: parent.verticalCenter
        text: qsTr("直接打字找曲目、專輯，或輸入指令")
        font: Theme.small
        color: entry.hot ? Theme.ink : Theme.inkMuted
        elide: Text.ElideRight
    }
    Text {
        id: keys
        objectName: "paletteButtonKeys"
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        text: "Ctrl K"
        font: Theme.monoSmall
        color: Theme.inkMuted
    }
    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: Theme.hairline
        color: entry.hot ? Theme.ink : Theme.lineStrong
    }
    FocusFrame {
        visible: entry.visualFocus
    }
}
