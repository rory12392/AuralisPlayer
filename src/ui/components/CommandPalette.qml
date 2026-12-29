pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Templates as T

// 指令面板（畫面規格 S-23，US-37 AC-37-3）：輸入框、分組的結果與指令、最下面的按鍵說明。
// 內容與執行都在 PaletteModel（PaletteModel.open() 打開）；主視窗殼放一個，尺寸照所在的視窗。
// 鍵盤焦點一直在輸入框：上下鍵移動選取、Enter 三種動作、Tab 到「顯示全部結果」、Esc 回上一層或關閉。
// 關閉後焦點回到開啟前的元件（Popup 本身處理）。
T.Popup {
    id: popup

    // 畫面規格 S-23：寬 680、上緣離視窗頂 120（space24＋space6）
    readonly property int maxWidth: 680
    readonly property int topEdge: Theme.space24 + Theme.space6
    // 組字中的字還沒進 text，但也算有輸入
    readonly property bool composing: field.preeditText.length > 0
    // 面板開著時裝置才列舉完：「輸出裝置…」右邊的名稱跟著更新
    readonly property string outputDevice: Output.deviceName
    onOutputDeviceChanged: PaletteModel.refreshValues()

    modal: true
    focus: true
    padding: Theme.hairline
    closePolicy: T.Popup.CloseOnPressOutside
    width: parent ? Math.min(maxWidth, parent.width - 2 * Theme.space6) : maxWidth
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: topEdge
    height: Math.min(implicitContentHeight + 2 * padding,
                     parent ? parent.height - topEdge - Theme.space6 : implicitContentHeight)

    onOpened: field.forceActiveFocus(Qt.PopupFocusReason)
    // 點面板外面時 Popup 自己關，狀態跟上
    onClosed: PaletteModel.close()

    Connections {
        target: PaletteModel
        function onOpenedChanged() {
            if (PaletteModel.opened) {
                field.text = PaletteModel.text
                field.cursorPosition = field.text.length
                popup.open()
                // 開啟的那一下就接著打字也不能漏：不等下一格畫面才給焦點
                field.forceActiveFocus(Qt.PopupFocusReason)
            } else {
                popup.close()
            }
        }
        // 進第二層與回上一層時換掉輸入框的文字
        function onTextChanged() {
            if (field.text !== PaletteModel.text)
                field.text = PaletteModel.text
        }
        function onCurrentChanged() {
            Qt.callLater(popup.revealCurrent)
        }
    }

    // 選取列捲進看得到的範圍；第一筆時連小標一起露出來
    function revealCurrent() {
        const row = PaletteModel.currentIndex
        const item = row >= 0 ? rows.itemAt(row) : null
        if (item === null || row <= 1) {
            list.contentY = 0
            return
        }
        column.forceLayout()
        if (item.y < list.contentY)
            list.contentY = item.y
        else if (item.y + item.height > list.contentY + list.height)
            list.contentY = item.y + item.height - list.height
    }

    // 主視窗內容變淡
    T.Overlay.modal: Rectangle {
        objectName: "paletteDim"
        color: Theme.bg
        opacity: 0.72
    }

    background: Rectangle {
        color: Theme.bg
        border.width: Theme.hairline
        border.color: Theme.ink
        radius: Theme.radius0
    }

    contentItem: Item {
        implicitHeight: input.height + results.implicitHeight + footer.height

        Item {
            id: input
            anchors { left: parent.left; right: parent.right; top: parent.top }
            height: Theme.headerHeight

            Rectangle {
                id: mark
                anchors.left: parent.left
                anchors.leftMargin: Theme.space6
                anchors.verticalCenter: parent.verticalCenter
                width: Theme.space2
                height: width
                radius: Theme.radius0
                color: Theme.amber
            }
            // 第二層：前面寫是哪個指令
            Text {
                id: level
                objectName: "paletteLevel"
                visible: text.length > 0
                anchors.left: mark.right
                anchors.leftMargin: visible ? Theme.space3 : 0
                anchors.verticalCenter: parent.verticalCenter
                width: visible ? implicitWidth : 0
                text: PaletteModel.levelTitle
                font: Theme.bodyMedium
                color: Theme.inkMuted
            }
            T.TextField {
                id: field
                objectName: "paletteField"
                anchors.left: level.right
                anchors.leftMargin: Theme.space3
                anchors.right: count.left
                anchors.rightMargin: Theme.space3
                anchors.verticalCenter: parent.verticalCenter
                height: Theme.controlHeight
                focus: true
                // 和歌詞目前行同一級的字（20px 內文字體），是面板裡最大的字
                font: Theme.lyricActive
                color: Theme.ink
                selectionColor: Theme.ink
                selectedTextColor: Theme.bg
                verticalAlignment: TextInput.AlignVCenter
                placeholderText: PaletteModel.levelTitle.length > 0 ? qsTr("輸入文字篩選")
                                                                    : qsTr("搜尋曲目、專輯，或輸入指令")
                Accessible.role: Accessible.EditableText
                Accessible.name: placeholderText
                // 焦點不離開輸入框，選到哪一列由說明唸出來
                Accessible.description: PaletteModel.currentTitle

                onTextChanged: PaletteModel.text = text

                Keys.onPressed: event => {
                    // 輸入法組字中：Enter、上下鍵、Esc 都是輸入法的，面板不拿
                    if (popup.composing) {
                        event.accepted = false
                        return
                    }
                    switch (event.key) {
                    case Qt.Key_Down:
                        PaletteModel.move(1)
                        break
                    case Qt.Key_Up:
                        PaletteModel.move(-1)
                        break
                    case Qt.Key_Tab:
                        PaletteModel.moveToShowAll()
                        break
                    case Qt.Key_Backtab:
                        PaletteModel.moveToFirst()
                        break
                    case Qt.Key_Escape:
                        PaletteModel.back()
                        break
                    case Qt.Key_Return:
                    case Qt.Key_Enter:
                        // 按住 Enter 打開面板時不能接著執行第一筆
                        if (!event.isAutoRepeat)
                            PaletteModel.activate(event.modifiers & Qt.ControlModifier ? PaletteModel.Enqueue
                                                  : event.modifiers & Qt.ShiftModifier ? PaletteModel.PlayNext
                                                  : PaletteModel.Activate)
                        break
                    default:
                        event.accepted = false
                        return
                    }
                    event.accepted = true
                }

                Text {
                    objectName: "palettePlaceholder"
                    visible: field.length === 0 && !popup.composing
                    anchors.fill: parent
                    verticalAlignment: Text.AlignVCenter
                    text: field.placeholderText
                    font: field.font
                    color: Theme.inkMuted
                    elide: Text.ElideRight
                }
            }
            Text {
                id: count
                objectName: "paletteCount"
                anchors.right: parent.right
                anchors.rightMargin: Theme.space6
                anchors.verticalCenter: parent.verticalCenter
                text: PaletteModel.countText
                font: Theme.monoSmall
                color: Theme.inkMuted
            }
            Rectangle {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: Theme.hairline
                color: Theme.line
            }
        }

        Item {
            id: results
            anchors { left: parent.left; right: parent.right; top: input.bottom; bottom: footer.top }
            implicitHeight: empty.visible ? 2 * Theme.rowHeight : column.implicitHeight + 2 * Theme.space1

            Flickable {
                id: list
                objectName: "paletteList"
                anchors.fill: parent
                anchors.topMargin: Theme.space1
                anchors.bottomMargin: Theme.space1
                contentHeight: column.implicitHeight
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                ScrollBar.vertical: ScrollBar {}
                WheelScroll { flickable: list }

                Column {
                    id: column
                    width: list.width

                    Repeater {
                        id: rows
                        model: PaletteModel
                        delegate: CommandPaletteRow {
                            objectName: "paletteRow-" + index
                            width: column.width
                            onClicked: PaletteModel.activateRow(index)
                        }
                    }
                }
            }
            Text {
                id: empty
                objectName: "paletteEmpty"
                visible: text.length > 0
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: Theme.space6
                anchors.rightMargin: Theme.space6
                anchors.verticalCenter: parent.verticalCenter
                text: PaletteModel.emptyText
                textFormat: Text.PlainText
                font: Theme.bodyMedium
                color: Theme.inkMuted
                elide: Text.ElideRight
            }
        }

        // 按鍵說明：只寫目前選取的那一列做得到的
        Item {
            id: footer
            objectName: "paletteFooter"
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            height: Theme.rowHeight

            Rectangle {
                anchors { left: parent.left; right: parent.right; top: parent.top }
                height: Theme.hairline
                color: Theme.line
            }
            Row {
                anchors.left: parent.left
                anchors.leftMargin: Theme.space6
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space6

                KeyHint {
                    visible: PaletteModel.currentIndex >= 0
                    keys: "Enter"
                    label: PaletteModel.currentKind === PaletteModel.Result ? qsTr("播放")
                           : PaletteModel.currentKind === PaletteModel.ShowAll ? qsTr("顯示")
                           : PaletteModel.currentKind === PaletteModel.Option ? qsTr("選擇") : qsTr("執行")
                }
                KeyHint {
                    visible: PaletteModel.currentKind === PaletteModel.Result
                    keys: "Shift Enter"
                    label: qsTr("接著播")
                }
                KeyHint {
                    visible: PaletteModel.currentKind === PaletteModel.Result
                    keys: "Ctrl Enter"
                    label: qsTr("加到佇列最後")
                }
            }
            KeyHint {
                anchors.right: parent.right
                anchors.rightMargin: Theme.space6
                anchors.verticalCenter: parent.verticalCenter
                keys: "Esc"
                label: PaletteModel.levelTitle.length > 0 ? qsTr("返回") : qsTr("關閉")
            }
        }
    }

    component KeyHint: Row {
        id: hint
        property string keys
        property string label
        spacing: Theme.space2
        Text {
            text: hint.keys
            font: Theme.monoSmall
            color: Theme.ink
        }
        Text {
            text: hint.label
            font: Theme.small
            color: Theme.inkMuted
        }
    }
}
