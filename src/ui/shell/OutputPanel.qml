pragma ComponentBehavior: Bound
import QtQuick

// 輸出面板（畫面規格 S-14）：從上排的輸出按鈕往下開的浮層（標題「輸出」，右上「Ctrl O」），不是 modal。
// 裝置區：一列一個「輸出路徑＋裝置」，選了立即生效、從目前位置繼續播（AC-02-6）；開著時按 1、2、3…
// 直接選。之後是進階輸出模組登記的區塊（addOutputPanelSection：DSD 輸出、ReplayGain，模組停用時沒有）、
// 訊號路徑（來源 → 處理 → 送到 DAC）、低干擾與說明。區塊之間是 1px 髮絲線；標題列固定，下面的內容放不下時捲動。
// 資料都來自 Output。
Popover {
    id: popover

    width: 2 * Theme.panelWidth

    // 面板從按鈕往下長，最低到視窗底端（留 space2）：小視窗（960×640）加上模組的區塊時放不下，
    // 先由裝置清單讓出高度（至少留 2 列，其餘捲動），還是放不下時整個內容捲動，標題留在上面
    // 面板與清單的高度來自好幾層 Column 的排版；浮層裡的 Column 有時沒跟著內容重排（停在舊高度，例：
    // 裝置列在背景列舉完重建後清單仍是「沒有裝置」的高度），量出的其餘高度就錯、面板底端跑出視窗。
    // 所以量之前與改完清單高度後都先排好，兩邊的高度才對得上
    function fitToWindow() {
        if (!popover.parent)
            return
        devices.forceLayout()
        content.forceLayout()
        const top = popover.parent.mapToItem(null, 0, popover.parent.height).y
        const room = popover.parent.Window.height - top - 2 * Theme.space2
        const others = scope.chromeHeight + view.contentHeight - deviceList.height
        deviceList.maxHeight = Math.max(2 * Theme.space12, room - others)
        content.forceLayout()
        view.maxHeight = Math.max(0, room - scope.chromeHeight)
    }
    onAboutToShow: {
        view.contentY = 0
        fitToWindow()
    }

    // 開著時視窗大小或區塊的高度變了就重新量（量完的高度相同時不會再觸發）
    Connections {
        target: popover.parent ? popover.parent.Window.window : null
        function onHeightChanged() {
            if (popover.visible)
                Qt.callLater(popover.fitToWindow)
        }
    }
    Connections {
        target: content
        function onImplicitHeightChanged() {
            if (popover.visible)
                Qt.callLater(popover.fitToWindow)
        }
    }
    // 裝置列是打開後在背景列舉、整批重建的：清單沒重排時面板高度不會變，上面那條不會觸發
    Connections {
        target: Output
        function onDevicesChanged() {
            if (popover.visible)
                Qt.callLater(popover.fitToWindow)
        }
    }

    component SectionLine: Rectangle {
        width: parent ? parent.width : 0
        height: Theme.hairline
        color: Theme.line
    }

    // 訊號路徑的一格：小標＋等寬數值。maxWidth 有給時數值在這個寬度內換行，沒有給時照內容寬
    component PathValue: Column {
        id: pathValue
        property string label
        property string value
        property string valueName
        property real maxWidth: -1

        spacing: Theme.space1
        Accessible.role: Accessible.StaticText
        Accessible.name: label + " " + value

        Text {
            text: pathValue.label
            font: Theme.label
            color: Theme.inkMuted
        }
        Text {
            objectName: pathValue.valueName
            width: pathValue.maxWidth >= 0 ? pathValue.maxWidth : implicitWidth
            text: pathValue.value
            font: Theme.monoSmall
            color: Theme.ink
            wrapMode: pathValue.maxWidth >= 0 ? Text.Wrap : Text.NoWrap
        }
    }

    contentItem: FocusScope {
        id: scope
        objectName: "outputPanel"

        // 捲動區以外的高度：標題列、和內容的間距、底部的內距
        readonly property real chromeHeight: view.y + Theme.space6 - view.edge

        focus: true
        implicitWidth: popover.width
        implicitHeight: chromeHeight + view.height

        // 數字鍵直接選裝置；焦點在面板裡任何地方都可以。焦點在浮層裡時殼的 Ctrl+O 收不到，這裡自己關
        Keys.onPressed: event => {
            const row = event.key - Qt.Key_1
            if (event.key === Qt.Key_O && event.modifiers === Qt.ControlModifier) {
                popover.close()
                event.accepted = true
            } else if (event.modifiers === Qt.NoModifier && row >= 0 && row < 9) {
                Output.select(row)
                event.accepted = true
            }
        }

        // 鍵盤焦點移到捲出去的控制項時捲到它（等版面排好再捲）
        Window.onActiveFocusItemChanged: Qt.callLater(view.revealFocus)

        Text {
            x: Theme.space6
            y: Theme.space6
            text: qsTr("輸出")
            font: Theme.label
            color: Theme.inkMuted
        }
        Text {
            anchors.right: parent.right
            anchors.rightMargin: Theme.space6
            y: Theme.space6
            text: qsTr("Ctrl O")
            font: Theme.monoSmall
            color: Theme.inkMuted
        }

        Flickable {
            id: view
            objectName: "outputPanelContent"

            // 內容四邊留的空間：焦點外框（向外 4px）不會被裁掉；右邊多的寬度給捲軸
            readonly property int edge: Theme.space1
            // 視窗放得下的高度（fitToWindow 量）；還沒量時不限
            property real maxHeight: Number.POSITIVE_INFINITY

            function revealFocus() {
                let target = popover.visible ? view.Window.activeFocusItem : null
                let inside = false
                for (let p = target; p && !inside; p = p.parent) {
                    // 裝置列由清單自己捲，外層只要露出整個清單
                    if (p === deviceList)
                        target = deviceList
                    inside = p === content
                }
                if (!inside)
                    return
                const top = target.mapToItem(view.contentItem, 0, 0).y - view.edge
                const bottom = top + target.height + 2 * view.edge
                if (top < view.contentY)
                    view.contentY = Math.max(0, top)
                else if (bottom > view.contentY + view.height)
                    view.contentY = Math.min(top, bottom - view.height)
            }

            x: Theme.space6 - edge
            y: Theme.space6 + Theme.lineLabel + Theme.space4 - edge
            width: scope.width - x - Theme.space2
            height: Math.min(contentHeight, maxHeight)
            contentHeight: content.implicitHeight + 2 * edge
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            ScrollBar.vertical: ScrollBar {}
            WheelScroll { flickable: view }
            onHeightChanged: Qt.callLater(view.revealFocus)

            // 標題以下的內容（content）。放得下時和內容一樣高、不捲動
            Column {
                id: content
                x: view.edge
                y: view.edge
                width: scope.width - 2 * Theme.space6
                spacing: Theme.space4

                // 裝置多時（每個輸出路徑都列一次）只顯示 6 列、其餘捲動，面板不超出視窗
                Flickable {
                    id: deviceList
                    objectName: "outputDeviceList"
                    // 視窗放得下的高度（fitToWindow 量）；還沒量時不限
                    property real maxHeight: Number.POSITIVE_INFINITY
                    width: parent.width
                    height: Math.min(devices.implicitHeight, 6 * Theme.space12, maxHeight)
                    contentHeight: devices.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true
                    ScrollBar.vertical: ScrollBar {}
                    WheelScroll { flickable: deviceList; lineHeight: Theme.space12 }

                    // 清單的高度或內容在打開後才排好（裝置列載入、量完視窗高度）時，焦點列可能是在
                    // 還很矮的清單上捲過的：排好後再捲一次，焦點列完整露出
                    onHeightChanged: Qt.callLater(deviceList.revealFocused)
                    onContentHeightChanged: Qt.callLater(deviceList.revealFocused)
                    function revealFocused() {
                        for (let i = 0; i < devices.children.length; ++i) {
                            if (devices.children[i].activeFocus) {
                                deviceList.reveal(devices.children[i])
                                return
                            }
                        }
                    }

                    // 方向鍵移到看不到的列時捲到它
                    function reveal(row) {
                        if (row.y < contentY)
                            contentY = row.y
                        else if (row.y + row.height > contentY + height)
                            contentY = row.y + row.height - height
                    }

                    Column {
                        id: devices
                        width: deviceList.width

                        Repeater {
                            model: Output.devices
                            delegate: RadioRow {
                                required property var modelData
                                required property int index
                                objectName: "outputRow" + index
                                width: devices.width
                                // 面板上第一次出現的「ASIO」加 ®（商標規則第 15 條，T-104）
                                text: modelData.path === "ASIO" ? "ASIO®" : modelData.path
                                detail: modelData.device
                                note: modelData.note
                                noteTone: modelData.noteTone
                                checked: modelData.selected
                                // 打開時焦點在選取的那列（也因此捲到看得到它）
                                focus: modelData.selected
                                onSelected: Output.select(index)
                                // 等版面排好（剛打開時列的位置與清單高度還在變）再捲
                                onActiveFocusChanged: if (activeFocus) Qt.callLater(deviceList.reveal, this)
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

                // 清單裡有 ASIO 時放商標標示（開啟 ASIO 的畫面，商標規則第 1 條 f 款，T-104）
                AsioTrademark {
                    objectName: "outputAsioMark"
                    width: parent.width
                    visible: Output.devices.some(row => row.path === "ASIO")
                }

                // 進階輸出模組的區塊，每一塊上面一條髮絲線；各自載入，壞掉只影響那一塊
                Repeater {
                    model: UiRegistry.outputPanelSections
                    delegate: Item {
                        id: section
                        required property var modelData
                        width: parent ? parent.width : 0
                        height: area.y + area.height

                        SectionLine {}
                        PageArea {
                            id: area
                            y: Theme.hairline + content.spacing
                            width: section.width
                            height: item ? item.implicitHeight : Theme.barHeight
                            // 靠邊的控制項的焦點外框要露出來，由外層的捲動區裁切
                            clip: false
                            source: section.modelData.source
                        }
                    }
                }

                SectionLine {}

                Text {
                    visible: Output.active
                    text: qsTr("訊號路徑")
                    font: Theme.label
                    color: Theme.inkMuted
                }

                // 訊號路徑：來源 → 處理 → 送到 DAC。整列同面板內容寬（T-194，P-115）：「來源」「送到 DAC」
                // 照內容寬、不換行不截斷；「處理」用剩下的寬度，說明長時換行、面板跟著長高
                Row {
                    id: signalPath
                    objectName: "signalPath"
                    visible: Output.active
                    width: parent.width
                    spacing: Theme.space4

                    PathValue {
                        id: sourceValue
                        label: qsTr("來源")
                        value: Output.sourceText
                        valueName: "signalPathSourceText"
                    }
                    Icon {
                        id: firstArrow
                        anchors.verticalCenter: parent.verticalCenter
                        name: "chevron-right"
                        tone: "muted"
                    }
                    PathValue {
                        objectName: "signalPathProcessing"
                        label: qsTr("處理")
                        value: Output.processingText
                        valueName: "signalPathProcessingText"
                        maxWidth: Math.max(0, signalPath.width - sourceValue.width - dacValue.width
                                              - firstArrow.width - secondArrow.width
                                              - 4 * signalPath.spacing)
                    }
                    Icon {
                        id: secondArrow
                        anchors.verticalCenter: parent.verticalCenter
                        name: "chevron-right"
                        tone: "muted"
                    }
                    PathValue {
                        id: dacValue
                        objectName: "signalPathDac"
                        label: qsTr("送到 DAC")
                        value: Output.formatText
                        valueName: "signalPathDacText"
                    }
                }

                SectionLine {
                    visible: Output.active
                }

                OutputPanelLowInterference {
                    width: parent.width
                    onCloseRequested: popover.close()
                }

                SectionLine {}

                Item {
                    width: parent.width
                    height: Math.max(hint.implicitHeight, advanced.implicitHeight)

                    Text {
                        id: hint
                        anchors.left: parent.left
                        anchors.right: advanced.visible ? advanced.left : parent.right
                        anchors.rightMargin: Theme.space4
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("切換會在目前曲目立即生效。按 1、2、3 可直接選裝置。")
                        font: Theme.small
                        color: Theme.inkMuted
                        wrapMode: Text.Wrap
                    }
                    // 設定頁（另一張卡）登記後才出現
                    Button {
                        id: advanced
                        objectName: "outputAdvanced"
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        visible: UiRegistry.pageIds.indexOf("settings") >= 0
                        text: qsTr("輸出進階設定")
                        onClicked: {
                            popover.close()
                            // request：已經在設定頁、自己換到別區之後再按，參數不同才會再切過去
                            Navigator.open("settings", {"section": "output", "request": Date.now()})
                        }
                    }
                }
            }
        }
    }
}
