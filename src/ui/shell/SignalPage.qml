pragma ComponentBehavior: Bound
import QtQuick

// 訊號頁（畫面規格 S-22，US-37 AC-37-4、AC-37-7）：上面是訊號路徑的節點圖，下面三欄是升頻、
// 低干擾、這次播放。數值全部來自播放引擎的快照（SignalStatus）與目前的輸出設定（Output）；
// -1 是不知道，寫「—」，不寫 0。頁面看得到時才更新。
Item {
    id: page

    readonly property bool stopped: SignalStatus.state === SignalStatus.Stopped
    readonly property string unknown: "—"
    // 緩衝水位 0–1；-1 是不知道
    readonly property double level: page.ratio(SignalStatus.bufferMs)

    function ratio(ms) {
        return ms < 0 || SignalStatus.bufferFullMs <= 0 ? -1 : Math.min(1, ms / SignalStatus.bufferFullMs)
    }
    function percentText(ms) {
        const value = page.ratio(ms)
        return value < 0 ? page.unknown : qsTr("%1%").arg(Math.round(value * 100))
    }
    function levelText(ms) {
        if (ms < 0)
            return page.unknown
        const text = qsTr("%1 毫秒").arg(Math.round(ms))
        return page.ratio(ms) < 0 ? text : qsTr("%1（%2）").arg(text).arg(page.percentText(ms))
    }
    function countText(count) {
        return count < 0 ? page.unknown : qsTr("%1 次").arg(count)
    }
    // m:ss，超過一小時 h:mm:ss
    function timeText(ms) {
        if (ms < 0)
            return page.unknown
        const total = Math.floor(ms / 1000)
        const hours = Math.floor(total / 3600)
        const minutes = Math.floor(total / 60) % 60
        const seconds = String(total % 60).padStart(2, "0")
        return hours > 0 ? hours + ":" + String(minutes).padStart(2, "0") + ":" + seconds
                         : minutes + ":" + seconds
    }
    // 升頻的狀態行：升頻中寫轉換，開著但這首不升頻時寫原因；關閉與停止時不顯示（同 S-16 第 3a 項）
    function upsampleText() {
        const path = SignalStatus.path
        if (page.stopped || SignalStatus.upsampler.length === 0)
            return ""
        if (!path[SignalStatus.RateConversion].bypassed)
            return qsTr("目前這首 %1").arg(path[SignalStatus.RateConversion].detail)
        // DSD 重新調變（AC-31-2）：和設定頁升頻段的狀態行同一句
        if (!path[SignalStatus.Modulation].bypassed && !path[SignalStatus.Decode].bypassed)
            return qsTr("目前這首 %1 → PCM %2 → %3（重新調變）")
                .arg(signalStages.rateText(path[SignalStatus.Source]))
                .arg(signalStages.rateText(path[SignalStatus.Decode])).arg(path[SignalStatus.Modulation].detail)
        if (!path[SignalStatus.Modulation].bypassed)
            return qsTr("目前這首 %1 → %2（調變）")
                .arg(signalStages.rateText(path[SignalStatus.Dsp])).arg(path[SignalStatus.Modulation].detail)
        switch (SignalStatus.upsampleSkipped) {
        case "dsd":
            return qsTr("目前這首不升頻：DSD 曲目不升頻")
        case "notHigher":
            return qsTr("目前這首不升頻：裝置與上限允許的最高取樣率不高於來源")
        case "unsupported":
            // 外掛不處理這個格式，或使用者設的上限不夠高：核心分不出來，完整原因在設定頁
            return qsTr("目前這首不升頻")
        }
        return ""
    }
    // 焦點移到看不到的地方時捲過去
    function reveal(item) {
        const top = item.mapToItem(column, 0, 0).y + column.y
        if (top - Theme.space8 < flick.contentY)
            flick.contentY = Math.max(0, top - Theme.space8)
        else if (top + item.height + Theme.space8 > flick.contentY + flick.height)
            flick.contentY = Math.min(flick.contentHeight - flick.height, top + item.height + Theme.space8 - flick.height)
    }
    // 矮視窗放不下整頁時上下鍵捲動：下面兩欄沒有可以停焦點的東西，只用鍵盤也要看得到
    function scroll(step) {
        flick.contentY = Math.max(0, Math.min(Math.max(0, flick.contentHeight - flick.height), flick.contentY + step))
    }

    Keys.onUpPressed: page.scroll(-Theme.rowHeight)
    Keys.onDownPressed: page.scroll(Theme.rowHeight)

    SignalViewer {}
    SignalStages {
        id: signalStages
    }

    component ColumnTitle: Text {
        font: Theme.label
        color: Theme.ink
    }

    Flickable {
        id: flick
        objectName: "signalFlick"
        anchors.fill: parent
        contentHeight: column.implicitHeight + 2 * Theme.space8
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        ScrollBar.vertical: ScrollBar {}
        WheelScroll { flickable: flick }

        Column {
            id: column
            x: Theme.space8
            y: Theme.space8
            width: flick.width - 2 * Theme.space8
            spacing: Theme.space4

            Text {
                text: qsTr("訊號")
                font: Theme.heading
                color: Theme.ink
            }
            Rectangle {
                width: parent.width
                height: Theme.hairline
                color: Theme.ink
            }

            ColumnTitle {
                text: qsTr("訊號路徑")
            }
            SignalPath {
                id: path
                objectName: "signalPagePath"
                width: parent.width
                stages: signalStages.stages
                playing: SignalStatus.state === SignalStatus.Playing
                onActivated: index => signalStages.openSection(signalStages.sections[index])

                Window.onActiveFocusItemChanged: {
                    const item = Window.activeFocusItem
                    for (let at = item; at; at = at.parent) {
                        if (at === column) {
                            page.reveal(item)
                            return
                        }
                    }
                }
            }

            // 路徑下方一行：沒有播放、位元完美，或不是位元完美的原因（文字同輸出面板）
            Item {
                width: parent.width
                height: Math.max(Theme.lineBody, reasons.visible ? reasons.implicitHeight : 0)

                Text {
                    objectName: "signalStopped"
                    visible: page.stopped
                    text: qsTr("沒有正在播放的曲目")
                    font: Theme.bodyMedium
                    color: Theme.inkMuted
                }
                StatusTag {
                    id: verdict
                    objectName: "signalVerdict"
                    visible: !page.stopped
                    anchors.right: SignalStatus.bitPerfect ? parent.right : reasons.left
                    anchors.rightMargin: SignalStatus.bitPerfect ? 0 : Theme.space3
                    height: Theme.lineBody
                    text: SignalStatus.bitPerfect ? qsTr("位元完美") : qsTr("非位元完美")
                    variant: SignalStatus.bitPerfect ? "amber" : "neutral"
                }
                Text {
                    id: reasons
                    objectName: "signalReasons"
                    visible: !page.stopped && !SignalStatus.bitPerfect
                    anchors.right: parent.right
                    width: Math.min(implicitWidth, parent.width - verdict.implicitWidth - Theme.space3)
                    text: SignalStatus.reasons.join(qsTr("、"))
                    font: Theme.bodyMedium
                    color: Theme.ink
                    wrapMode: Text.Wrap
                }
            }

            Item { width: 1; height: Theme.space2 }

            Row {
                id: columns
                readonly property real columnWidth: (width - 2 * spacing) / 3
                width: parent.width
                spacing: page.width >= 1200 ? Theme.space12 : Theme.space6

                // 升頻：濾波器的切換在升頻濾波器（US-33）完成後才放進來
                Column {
                    width: columns.columnWidth
                    spacing: Theme.space3

                    ColumnTitle { text: qsTr("升頻") }
                    Column {
                        width: parent.width
                        SignalRow {
                            objectName: "signalUpsampleOn"
                            width: parent.width
                            label: qsTr("狀態")
                            value: SignalStatus.upsampler.length > 0 ? qsTr("開") : qsTr("關")
                        }
                        SignalRow {
                            objectName: "signalUpsampler"
                            width: parent.width
                            label: qsTr("升頻外掛")
                            value: SignalStatus.upsampler || page.unknown
                        }
                    }
                    Text {
                        objectName: "signalUpsampleText"
                        width: parent.width
                        visible: text.length > 0
                        text: page.upsampleText()
                        font: Theme.small
                        color: Theme.inkMuted
                        wrapMode: Text.Wrap
                    }
                    Button {
                        objectName: "signalDspSettings"
                        visible: signalStages.hasSection("dsp")
                        text: qsTr("開啟音訊處理設定")
                        onClicked: signalStages.openSection("dsp")
                    }
                }

                // 低干擾：讀數之後是低干擾模式涵蓋的五項，文字和設定頁「現在的狀態」同一份
                Column {
                    width: columns.columnWidth
                    spacing: Theme.space3

                    ColumnTitle { text: qsTr("低干擾") }
                    MeterCells {
                        objectName: "signalBuffer"
                        width: parent.width
                        label: qsTr("緩衝水位")
                        value: page.level
                        text: page.percentText(SignalStatus.bufferMs)
                    }
                    Column {
                        width: parent.width
                        SignalRow {
                            objectName: "signalLowUnderruns"
                            width: parent.width
                            label: qsTr("欠載")
                            value: page.countText(SignalStatus.underruns)
                        }
                        Repeater {
                            // 固定列數再用索引取值：狀態更新時只換文字，不重建各列
                            model: 5
                            delegate: SignalRow {
                                required property int index
                                // 第 0 列是低干擾模式本身
                                readonly property var entry: LowInterference.statusRows[index + 1]
                                objectName: "signalLowItem" + index
                                width: parent.width
                                label: entry.name
                                value: entry.value
                            }
                        }
                    }
                }

                Column {
                    width: columns.columnWidth
                    spacing: Theme.space3

                    ColumnTitle { text: qsTr("這次播放") }
                    Column {
                        width: parent.width
                        SignalRow {
                            objectName: "signalUnderruns"
                            width: parent.width
                            label: qsTr("欠載")
                            value: page.countText(SignalStatus.underruns)
                        }
                        SignalRow {
                            objectName: "signalLowest"
                            width: parent.width
                            label: qsTr("緩衝最低")
                            value: page.levelText(SignalStatus.bufferLowestMs)
                        }
                        SignalRow {
                            objectName: "signalPlayed"
                            width: parent.width
                            label: qsTr("連續播放")
                            value: page.timeText(SignalStatus.playedMs)
                        }
                    }
                    SignalHistory {
                        objectName: "signalHistory"
                        width: parent.width
                        values: SignalStatus.bufferHistoryMs
                        fullMs: SignalStatus.bufferFullMs
                    }
                }
            }
        }
    }
}
