pragma ComponentBehavior: Bound
import QtQuick

// 設定頁的「播放」分區（畫面規格 S-16 第 2b 項，US-32）：低干擾模式、它開啟的各項、記憶體播放的
// 檔案上限、解碼超前與裝置緩衝。
// 每項一列：左邊名稱與說明，右邊控制項；改了立即生效。值都在單例 LowInterference（輸出面板同一份）。
// 分區比視窗高：鍵盤焦點移到看不到的列時，把那一列捲進設定頁的可見範圍。
SettingsSection {
    id: section

    readonly property list<int> memoryLimitValues: [512, 1024, 2048, 4096, 8192]
    readonly property list<int> decodeAheadValues: [500, 1000, 2000]
    readonly property list<int> deviceBufferValues: [0, 20, 50, 100]
    readonly property bool asio: Output.pathName === "ASIO"
    // 裝置緩衝只對 WASAPI 獨占有作用；還沒有任何輸出裝置時也能先設定
    readonly property bool deviceBufferUsed: Output.pathName === "WASAPI 獨占" || Output.pathName === ""

    function deviceBufferNote() {
        if (section.deviceBufferUsed)
            return qsTr("WASAPI 獨占時裝置一次取多少聲音。裝置不接受時改用裝置預設。")
        if (section.asio)
            return qsTr("緩衝大小由 ASIO® 驅動決定，請在驅動的控制面板調整。")
        if (Output.pathName === "WASAPI 共享")
            return qsTr("WASAPI 共享的緩衝大小固定。")
        return qsTr("緩衝大小由輸出外掛決定。")
    }

    // 焦點元件所在的那一列；不在這個分區裡時是 null
    function rowOf(item) {
        for (let p = item; p; p = p.parent) {
            if (p instanceof SettingRow)
                return p
        }
        return null
    }

    function revealFocus() {
        const row = section.visible ? section.rowOf(Window.activeFocusItem) : null
        if (!row)
            return
        let p = section.parent
        while (p && !(p instanceof Flickable))
            p = p.parent
        const flick = p as Flickable
        if (!flick)
            return
        const top = row.mapToItem(flick.contentItem, 0, 0).y - Theme.space6
        const bottom = top + row.height + 2 * Theme.space6
        if (top < flick.contentY)
            flick.contentY = Math.max(0, top)
        else if (bottom > flick.contentY + flick.height)
            flick.contentY = Math.max(0, Math.min(flick.contentHeight, bottom) - flick.height)
    }

    objectName: "settingsPlayback"
    title: qsTr("播放")
    sectionId: "playback"
    statusContent: Component {
        SettingsPlaybackStatus {}
    }

    Window.onActiveFocusItemChanged: section.revealFocus()

    // 一列設定：左邊名稱與說明，右邊放控制項
    component SettingRow: Item {
        id: row

        property string name
        property string note
        default property alias control: slot.data

        width: parent ? parent.width : 0
        height: Math.max(label.implicitHeight, slot.childrenRect.height)

        Column {
            id: label
            anchors.left: parent.left
            anchors.right: slot.left
            anchors.rightMargin: Theme.space4
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.space1

            Text {
                text: row.name
                font: Theme.body
                color: Theme.ink
            }
            Text {
                objectName: "settingNote"
                width: parent.width
                text: row.note
                font: Theme.small
                color: Theme.inkMuted
                wrapMode: Text.Wrap
            }
        }
        Item {
            id: slot
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            width: childrenRect.width
            height: childrenRect.height
        }
    }

    // 低干擾模式涵蓋的一項：總開關開著時顯示為勾選而且停用，各項自己的設定不變
    component SwitchRow: SettingRow {
        id: switchRow

        property string description
        property bool on
        property string controlName
        signal switched(bool on)

        note: LowInterference.mode ? switchRow.description + qsTr("由低干擾模式開啟。") : switchRow.description

        Checkbox {
            objectName: switchRow.controlName
            text: qsTr("開啟")
            Accessible.name: qsTr("開啟%1").arg(switchRow.name)
            Accessible.description: switchRow.note
            enabled: !LowInterference.mode
            checked: LowInterference.mode || switchRow.on
            onToggled: {
                switchRow.switched(checked)
                checked = Qt.binding(() => LowInterference.mode || switchRow.on)
            }
        }
    }

    // 幾個固定的毫秒數選一個
    component ChoiceRow: SettingRow {
        id: choiceRow

        property list<int> values
        property int value
        property string controlName
        property alias available: segments.enabled
        signal chosen(int value)

        SegmentedControl {
            id: segments
            objectName: choiceRow.controlName
            label: choiceRow.name
            Accessible.description: choiceRow.note
            model: choiceRow.values.map(ms => ({
                text: ms === 0 ? qsTr("裝置預設") : qsTr("%1 毫秒").arg(ms)
            }))
            // 選中項一律由設定算出。控制項點選時會自己寫 currentIndex，用 Binding 才不會被覆寫斷開
            Binding on currentIndex {
                value: choiceRow.values.indexOf(choiceRow.value)
            }
            onActivated: index => choiceRow.chosen(choiceRow.values[index])
        }
    }

    SettingRow {
        name: qsTr("低干擾模式")
        note: qsTr("播放時減少系統和程式自己的其他工作。開啟下面的記憶體播放、暫緩背景工作、退出省電節流、防止睡眠與提高優先權。")

        Checkbox {
            objectName: "lowInterferenceMode"
            text: qsTr("開啟")
            Accessible.name: qsTr("開啟低干擾模式")
            checked: LowInterference.mode
            onToggled: {
                LowInterference.mode = checked
                checked = Qt.binding(() => LowInterference.mode)
            }
        }
    }
    SwitchRow {
        name: qsTr("記憶體播放")
        description: qsTr("先把整首的檔案讀進記憶體再播放，播放中不再讀這個檔案。大檔案開始播放前要等一下，也會多用記憶體。")
        controlName: "memoryPlayback"
        on: LowInterference.memoryPlayback
        onSwitched: on => LowInterference.memoryPlayback = on
    }
    SettingRow {
        id: memoryLimitRow
        name: qsTr("記憶體播放的檔案上限")
        note: qsTr("超過這個大小的檔案照一般方式讀取。")

        Select {
            objectName: "memoryPlaybackLimit"
            Accessible.name: memoryLimitRow.name
            Accessible.description: memoryLimitRow.note
            enabled: LowInterference.mode || LowInterference.memoryPlayback
            model: section.memoryLimitValues.map(mib => mib < 1024 ? mib + " MiB" : mib / 1024 + " GiB")
            // 選中項一律由設定算出；控制項換值時會自己寫 currentIndex，用 Binding 才不會被覆寫斷開
            Binding on currentIndex {
                value: section.memoryLimitValues.indexOf(LowInterference.memoryPlaybackLimitMiB)
            }
            onActivated: index => LowInterference.memoryPlaybackLimitMiB = section.memoryLimitValues[index]
        }
    }
    SwitchRow {
        name: qsTr("播放中暫緩背景工作")
        description: qsTr("播放時先不做自動的音樂庫掃描與分析，暫停或停止 10 秒後繼續。你自己啟動的工作照常執行。視覺化與全螢幕動畫每秒最多更新 30 次。")
        controlName: "deferBackground"
        on: LowInterference.deferBackground
        onSwitched: on => LowInterference.deferBackground = on
    }
    SwitchRow {
        name: qsTr("退出省電節流")
        description: qsTr("播放時不讓 Windows 為了省電降低這個程式的速度。")
        controlName: "powerThrottlingOff"
        on: LowInterference.powerThrottlingOff
        onSwitched: on => LowInterference.powerThrottlingOff = on
    }
    SwitchRow {
        name: qsTr("防止睡眠")
        description: qsTr("播放時電腦不會自動睡眠，螢幕仍會照常關閉。你自己讓電腦睡眠時不會阻止。")
        controlName: "preventSleep"
        on: LowInterference.preventSleep
        onSwitched: on => LowInterference.preventSleep = on
    }
    SwitchRow {
        name: qsTr("提高優先權")
        description: qsTr("播放時把程式的優先權調成高於標準。其他程式可能變慢。")
        controlName: "raisePriority"
        on: LowInterference.raisePriority
        onSwitched: on => LowInterference.raisePriority = on
    }
    ChoiceRow {
        name: qsTr("解碼超前")
        note: qsTr("預先解碼多少聲音，愈長愈不容易斷音。升頻或 DSD 轉 PCM 時，調整音量會晚這麼久才聽到。每首的最後一段（最久約 3 秒）改音量或等化器，對這首沒有作用。")
        controlName: "decodeAhead"
        values: section.decodeAheadValues
        value: LowInterference.decodeAheadMs
        onChosen: value => LowInterference.decodeAheadMs = value
    }
    ChoiceRow {
        name: qsTr("裝置緩衝")
        note: section.deviceBufferNote()
        controlName: "deviceBuffer"
        values: section.deviceBufferValues
        value: LowInterference.deviceBufferMs
        available: section.deviceBufferUsed
        onChosen: value => LowInterference.deviceBufferMs = value
    }
    // 說明裡出現 ASIO 時放商標標示（商標規則第 1 條 f 款）
    AsioTrademark {
        objectName: "settingsPlaybackAsioMark"
        width: section.width
        visible: section.asio
    }
}
