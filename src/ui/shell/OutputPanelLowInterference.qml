import QtQuick

// 輸出面板的「低干擾」（畫面規格 S-14，US-32）：總開關、緩衝／裝置／欠載的讀數、實際生效的項目與
// 「播放設定」。和設定頁「播放」分區是同一份設定與狀態（LowInterference）。
Column {
    id: section

    /// 按了「播放設定」：面板關閉自己，再由這裡開設定頁
    signal closeRequested()

    objectName: "outputLowInterference"
    spacing: Theme.space2

    // 讀數跟著 SignalStatus 更新，只在看得到時計入觀看者
    SignalViewer {}

    Text {
        text: qsTr("低干擾")
        font: Theme.label
        color: Theme.inkMuted
    }

    Item {
        width: section.width
        height: Math.max(mode.implicitHeight, settings.implicitHeight)

        Checkbox {
            id: mode
            objectName: "outputLowInterferenceMode"
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("低干擾模式")
            checked: LowInterference.mode
            onToggled: {
                LowInterference.mode = checked
                checked = Qt.binding(() => LowInterference.mode)
            }
        }
        // 設定頁登記後才出現（和「輸出進階設定」相同）
        Button {
            id: settings
            objectName: "outputPlaybackSettings"
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            visible: UiRegistry.pageIds.indexOf("settings") >= 0
            text: qsTr("播放設定")
            onClicked: {
                section.closeRequested()
                // request：已經在設定頁、自己換到別區之後再按，參數不同才會再切過去
                Navigator.open("settings", {"section": "playback", "request": Date.now()})
            }
        }
    }

    Row {
        spacing: Theme.space4

        Text {
            objectName: "outputBufferText"
            text: LowInterference.bufferText
            font: Theme.monoSmall
            color: Theme.inkMuted
        }
        Text {
            objectName: "outputDeviceBufferText"
            text: LowInterference.deviceBufferText
            font: Theme.monoSmall
            color: Theme.inkMuted
        }
        Text {
            objectName: "outputUnderrunsText"
            text: LowInterference.underrunsText
            font: Theme.monoSmall
            color: LowInterference.hasUnderruns ? Theme.ink : Theme.inkMuted
        }
    }
    Text {
        objectName: "outputLowInterferenceActive"
        width: section.width
        visible: text.length > 0
        text: LowInterference.activeText
        font: Theme.small
        color: Theme.inkMuted
        wrapMode: Text.Wrap
    }
    Text {
        objectName: "outputMemoryFallback"
        width: section.width
        visible: text.length > 0
        text: LowInterference.memoryFallbackText
        font: Theme.small
        color: Theme.inkMuted
        wrapMode: Text.Wrap
    }
    Text {
        objectName: "outputBufferFallback"
        width: section.width
        visible: text.length > 0
        text: LowInterference.fallbackText
        font: Theme.small
        color: Theme.ink
        wrapMode: Text.Wrap
    }
}
