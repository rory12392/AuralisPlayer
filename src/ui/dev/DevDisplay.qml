pragma ComponentBehavior: Bound
import QtQuick

// 元件展示頁「顯示與狀態」：Panel、Readout、StatusList、StatusTag、MeterCells、SignalPath、RingGauge、
// ProgressLine、EmptyState、ErrorBlock、Skeleton、Cover（介面規範 §3 的順序）。
Flow {
    id: section

    readonly property int columnWidth: width >= 2 * Theme.panelWidth + Theme.space6
                                       ? Math.floor((width - Theme.space6) / 2) : width

    spacing: Theme.space6

    Panel {
        width: section.columnWidth
        title: "Panel"
        index: "Ctrl O"
        Text {
            width: parent.width
            text: qsTr("1px 線框；右上角只放有資訊的東西（快捷鍵、數量）。")
            font: Theme.bodyMedium
            color: Theme.inkMuted
            wrapMode: Text.Wrap
        }
    }

    Panel {
        width: section.columnWidth
        title: "Readout"
        Row {
            spacing: Theme.space6
            Readout { label: qsTr("來源"); value: "FLAC 96 / 24" }
            Readout { label: qsTr("處理"); value: qsTr("無") }
            Readout { label: qsTr("送到 DAC"); value: "96"; unit: "kHz / 24 bit"; tone: "amber" }
        }
    }

    Panel {
        width: section.columnWidth
        title: "StatusTag"
        Column {
            spacing: Theme.space3
            Row {
                spacing: Theme.space6
                StatusTag { text: qsTr("位元完美"); variant: "amber" }
                StatusTag { text: qsTr("音量 85%"); variant: "neutral" }
            }
            Row {
                spacing: Theme.space6
                StatusTag { text: qsTr("裝置被其他程式使用中"); variant: "signal" }
                StatusTag { text: qsTr("未連線"); variant: "idle" }
            }
        }
    }

    Panel {
        width: section.columnWidth
        title: "StatusList"
        StatusList {
            width: parent.width
            rows: [
                { name: qsTr("輸出路徑"), value: qsTr("WASAPI 獨占"), tone: "ink" },
                { name: qsTr("訊號"), value: qsTr("位元完美"), tone: "amber" },
                { name: qsTr("裝置緩衝"), value: qsTr("裝置不接受，改用裝置預設（實際 10 毫秒）"), tone: "signal" },
                { name: qsTr("解碼超前"), value: "—" }
            ]
        }
    }

    Panel {
        width: section.columnWidth
        title: "MeterCells"
        Column {
            width: parent.width
            spacing: Theme.space4
            MeterCells { width: parent.width; label: qsTr("緩衝水位"); value: 0.72; text: "72%" }
            MeterCells { width: parent.width; label: qsTr("緩衝水位"); value: -1; text: "—" }
        }
    }

    Panel {
        width: section.width
        title: "SignalPath"
        Column {
            width: parent.width
            spacing: Theme.space6
            SignalPath {
                id: demoPath
                width: parent.width
                stages: [
                    { title: qsTr("來源"), value: "FLAC 44.1 / 16", rate: "44.1 kHz", bits: "16 bit", state: "active", link: true },
                    { title: qsTr("解碼"), value: qsTr("旁通"), rate: "44.1 kHz", bits: "16 bit", state: "bypassed", link: true },
                    { title: "DSP", value: qsTr("1 項處理"), detail: qsTr("等化器"), rate: "44.1 kHz", bits: qsTr("32 bit 浮點"), state: "active", link: true },
                    { title: qsTr("升頻"), value: "44.1 → 352.8 kHz", rate: "352.8 kHz", bits: qsTr("32 bit 浮點"), state: "active", link: true },
                    { title: qsTr("調變"), value: qsTr("旁通"), rate: "352.8 kHz", bits: qsTr("32 bit 浮點"), state: "bypassed" },
                    { title: qsTr("輸出"), value: "DAC", detail: qsTr("WASAPI 獨占"), state: "active", link: true }
                ]
            }
            SignalPathMini {
                width: Theme.panelWidth - 2 * Theme.space6
                label: qsTr("訊號路徑")
                format: "352.8 kHz / 24 bit"
                stages: demoPath.stages
            }
        }
    }

    Panel {
        width: section.columnWidth
        title: "RingGauge"
        Row {
            spacing: Theme.space6
            RingGauge { label: qsTr("首次掃描"); value: 0.31; size: Theme.space24 + Theme.space6 }
            RingGauge { label: qsTr("首次掃描"); value: 1; size: Theme.space24 + Theme.space6 }
        }
    }

    Panel {
        width: section.columnWidth
        title: "ProgressLine"
        Column {
            width: parent.width
            spacing: Theme.space4
            Text { text: qsTr("已掃描 12,480 / 40,112"); font: Theme.monoSmall; color: Theme.inkMuted }
            ProgressLine { width: parent.width; label: qsTr("掃描"); value: 12480 / 40112 }
            Text { text: qsTr("計算 ReplayGain"); font: Theme.monoSmall; color: Theme.inkMuted }
            ProgressLine { width: parent.width; label: qsTr("計算 ReplayGain"); indeterminate: true }
        }
    }

    Panel {
        width: section.columnWidth
        title: "EmptyState"
        EmptyState {
            width: parent.width
            title: qsTr("佇列是空的")
            description: qsTr("在曲目上按右鍵選「加到佇列最後」。")
            actionText: qsTr("加入音樂資料夾")
        }
    }

    Panel {
        width: section.columnWidth
        title: "ErrorBlock"
        ErrorBlock {
            width: parent.width
            message: qsTr("歌詞面板無法載入。")
        }
    }

    Panel {
        width: section.columnWidth
        title: "Skeleton"
        Column {
            width: parent.width
            spacing: Theme.space2
            Skeleton { width: parent.width; variant: "row"; delayed: false }
            Skeleton { width: parent.width; variant: "row"; delayed: false }
            Skeleton { variant: "cover"; size: Theme.space24; delayed: false }
        }
    }

    Panel {
        width: section.columnWidth
        title: "Cover"
        Row {
            spacing: Theme.space4
            Cover { size: Theme.space24; albumName: qsTr("沒有封面的專輯") }
            Cover { size: Theme.coverBar; albumName: qsTr("沒有封面的專輯") }
            Cover { size: Theme.coverThumb; albumName: qsTr("沒有封面的專輯") }
        }
    }
}
