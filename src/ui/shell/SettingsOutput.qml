pragma ComponentBehavior: Bound
import QtQuick

// 設定頁的「輸出」分區（畫面規格 S-16，US-02）：和輸出面板（S-14）相同的「輸出路徑＋裝置」清單，
// 模式（WASAPI 獨占／共享）就是選哪一列。選了立即生效、播放中從目前位置繼續（AC-02-6），並記進 settings.ini
SettingsSection {
    id: section

    objectName: "settingsOutput"
    title: qsTr("輸出")
    sectionId: "output"
    statusContent: Component {
        SettingsOutputStatus {}
    }

    Text {
        width: section.width
        text: qsTr("輸出裝置與模式。切換立即生效，重新啟動後沿用；記住的裝置不在時改用預設裝置。")
        font: Theme.small
        color: Theme.inkMuted
        wrapMode: Text.Wrap
    }
    // 選了之後清單整個重建：焦點留在這個範圍裡、交給新的選取列，方向鍵才能接著按
    FocusScope {
        width: section.width
        height: outputRows.implicitHeight

        Column {
            id: outputRows
            width: parent.width

            Repeater {
                model: Output.devices
                delegate: RadioRow {
                    required property var modelData
                    required property int index
                    objectName: "settingsOutputRow" + index
                    width: outputRows.width
                    // 分區裡第一次出現的「ASIO」加 ®（商標規則第 15 條，T-104）
                    text: modelData.path === "ASIO" ? "ASIO®" : modelData.path
                    detail: modelData.device
                    note: modelData.note
                    noteTone: modelData.noteTone
                    checked: modelData.selected
                    focus: modelData.selected
                    onSelected: Output.select(index)
                }
            }
            Text {
                visible: Output.devices.length === 0
                text: qsTr("沒有可用的輸出裝置")
                font: Theme.bodyMedium
                color: Theme.inkMuted
            }
        }
    }
    // 清單裡有 ASIO 時：這裡也能選（設定）ASIO，放商標標示（商標規則第 1 條 f 款，T-104）
    AsioTrademark {
        objectName: "settingsOutputAsioMark"
        width: section.width
        visible: Output.devices.some(row => row.path === "ASIO")
    }
}
