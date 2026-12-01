import QtQuick
import Auralis.Ui

// 「預設組」一列（畫面規格 S-16 第 3a 項，AC-21-3）：Select（第一項一定是內建的「平坦」）＋「新增預設組」
// 「重新命名」「刪除」。重新命名在原地：Select 換成 TextField（已選取全文），Enter 存、Esc 取消、
// 焦點離開時存；空白或重名時欄位下方寫原因、不存（欄位留著讓人改）。「新增預設組」建好後直接進入重新命名，
// 這時 Esc 保留自動取的名稱。「刪除」先用確認對話框（和刪除播放清單同一個做法）。
// 「平坦」不能重新命名或刪除。
Item {
    id: presetRow

    readonly property bool editing: nameField.visible
    /// 刪除的確認對話框（Popup 不在 children 裡，測試從這裡取）
    readonly property alias deleteDialog: confirmDelete

    function startRename() {
        nameField.errorText = ""
        nameField.text = Equalizer.currentName
        nameField.visible = true
        nameField.input.selectAll()
        nameField.input.forceActiveFocus()
    }

    // commit：存（Enter、焦點離開）；false：取消（Esc）。名稱不合格時留在編輯中、顯示原因
    function finishRename(commit) {
        if (!nameField.visible)
            return
        if (commit) {
            const error = Equalizer.renamePreset(nameField.text)
            if (error.length > 0) {
                nameField.errorText = error
                return
            }
        }
        nameField.errorText = ""
        nameField.visible = false
        if (nameField.input.activeFocus)
            presetSelect.forceActiveFocus()
    }

    objectName: "eqPresetRow"
    implicitHeight: Math.max(name.implicitHeight, controls.implicitHeight)

    Text {
        id: name
        anchors.left: parent.left
        anchors.right: controls.left
        anchors.rightMargin: Theme.space4
        anchors.top: parent.top
        topPadding: (Theme.controlHeight - Theme.lineBody) / 2
        text: qsTr("預設組")
        font: Theme.body
        color: Theme.ink
        elide: Text.ElideRight
    }
    Row {
        id: controls
        anchors.right: parent.right
        anchors.top: parent.top
        spacing: Theme.space2

        Select {
            id: presetSelect
            objectName: "eqPresetSelect"
            width: Theme.sidebarWidth
            visible: !presetRow.editing
            model: Equalizer.presets
            textRole: "name"
            Accessible.name: qsTr("預設組")
            Binding on currentIndex {
                value: Equalizer.currentIndex
            }
            onActivated: index => {
                Equalizer.selectPreset(index)
                currentIndex = Equalizer.currentIndex
            }
        }
        TextField {
            id: nameField
            objectName: "eqPresetNameField"
            width: Theme.sidebarWidth
            visible: false
            label: qsTr("預設組名稱")
            onAccepted: presetRow.finishRename(true)
            input.onActiveFocusChanged: {
                if (!input.activeFocus)
                    presetRow.finishRename(true)
            }
            input.onTextEdited: errorText = ""
            Keys.onEscapePressed: event => {
                presetRow.finishRename(false)
                event.accepted = true
            }
        }
        Button {
            objectName: "eqPresetAdd"
            text: qsTr("新增預設組")
            onClicked: {
                presetRow.finishRename(true)
                if (!presetRow.editing && Equalizer.addPreset())
                    presetRow.startRename()
            }
        }
        Button {
            objectName: "eqPresetRename"
            text: qsTr("重新命名")
            enabled: !Equalizer.currentBuiltIn && !presetRow.editing
            onClicked: presetRow.startRename()
        }
        Button {
            objectName: "eqPresetDelete"
            text: qsTr("刪除")
            enabled: !Equalizer.currentBuiltIn && !presetRow.editing
            onClicked: confirmDelete.open()
        }
    }

    Dialog {
        id: confirmDelete
        objectName: "eqPresetDeleteDialog"
        variant: "confirm"
        title: qsTr("刪除預設組 %1").arg(Equalizer.currentName)
        message: qsTr("這個預設組的設定會消失，無法復原。")
        confirmText: qsTr("刪除預設組")
        onAccepted: Equalizer.removePreset()
    }
}
