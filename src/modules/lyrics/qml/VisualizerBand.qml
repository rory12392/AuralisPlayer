pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Shapes
import Auralis.Ui

// 全螢幕視覺化的橫帶（畫面規格 S-15「視覺化」，US-23，T-164）：放在中段與下列之間，高＝頁面高的 12%
// （64～160）；底部一條 1px fsLine 基線，模式不是關閉時一直在。資料來自單例 Visualizer（T-163）。
// - 頻譜條：64 條、條寬平分、條間 2，高度＝0–1 的值（−72～0 dBFS）；上升即時、300 ms 回落都在 C++ 算好，
//   這裡每格照資料畫，不加動畫（減少動態開著時照樣畫：是資料，不是裝飾動畫）。
// - 波形：256 點、1px 線，零點在橫帶高度 50%；整段都是 0（剛登記還沒資料、停止）時不畫零線，只剩基線。
// - DSD 直通（DoP、原生 DSD，或轉換器輸出 DSD）：中央一行「DSD 直通時無法顯示」（AC-23-4）。
// 顏色一律 fsInkMuted（跟著全螢幕的深淺色），不用琥珀、漸層、光暈、峰值殘影。只用 QML（Repeater＋
// Rectangle、Shape），不用自訂 shader（AC-17-5 的規則）。
// active（頁面看得到而且模式不是關閉）時每格畫面呼叫一次 Visualizer.update()，更新率跟著畫面。
Item {
    id: band

    // 橫帶高的範圍與比例（S-15：頁面裡的常數）
    readonly property int minHeight: 64
    readonly property int maxHeight: 160
    readonly property real heightRatio: 0.12
    // 頁面高（決定橫帶高）
    property real pageHeight: 0
    // 頁面看得到而且模式不是關閉：每格更新
    property bool active: false
    readonly property bool dsd: Visualizer.state === "dsd"
    // 這一格的頻譜（64 個 0–1）；每格只從 C++ 取一次，各條讀這一份
    property var levels: []
    // 波形這一格有沒有不是 0 的點
    property bool hasWave: false

    function refresh() {
        if (Visualizer.mode === "spectrum") {
            band.levels = Visualizer.spectrumLevels
            return
        }
        band.levels = []
        if (Visualizer.mode !== "waveform") {
            band.hasWave = false
            return
        }
        const values = Visualizer.waveformPoints
        const mid = band.height / 2
        const amplitude = mid - Theme.hairline
        const step = values.length > 1 ? band.width / (values.length - 1) : 0
        const points = []
        let any = false
        for (let i = 0; i < values.length; ++i) {
            if (values[i] !== 0)
                any = true
            points.push(Qt.point(i * step, mid - values[i] * amplitude))
        }
        line.path = points
        band.hasWave = any
    }

    objectName: "fsVisualizer"
    visible: Visualizer.mode !== "off"
    height: visible ? Math.max(band.minHeight, Math.min(band.maxHeight, Math.round(band.pageHeight * band.heightRatio)))
                    : 0
    onWidthChanged: band.refresh()
    onHeightChanged: band.refresh()

    FrameAnimation {
        running: band.active
        onTriggered: Visualizer.update()
    }
    Connections {
        target: Visualizer
        function onFrameChanged() {
            band.refresh()
        }
        function onModeChanged() {
            band.refresh()
        }
    }

    Item {
        id: bars
        objectName: "fsVisualizerBars"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: baseLine.top
        visible: Visualizer.mode === "spectrum" && !band.dsd

        readonly property int count: 64
        readonly property real gap: 2 * Theme.hairline
        readonly property real barWidth: (width - (count - 1) * gap) / count

        Repeater {
            model: bars.count
            delegate: Rectangle {
                required property int index

                objectName: "fsVisualizerBar"
                x: index * (bars.barWidth + bars.gap)
                width: bars.barWidth
                height: Math.round((band.levels[index] || 0) * bars.height)
                y: bars.height - height
                color: Theme.fsInkMuted
            }
        }
    }

    Shape {
        objectName: "fsVisualizerWave"
        anchors.fill: parent
        visible: Visualizer.mode === "waveform" && !band.dsd && band.hasWave

        property alias points: line.path

        ShapePath {
            strokeColor: Theme.fsInkMuted
            strokeWidth: Theme.hairline
            fillColor: Theme.transparent

            PathPolyline {
                id: line
            }
        }
    }

    Text {
        objectName: "fsVisualizerDsd"
        anchors.centerIn: parent
        visible: band.dsd
        text: qsTr("DSD 直通時無法顯示")
        font: Theme.small
        color: Theme.fsInkMuted
    }

    Rectangle {
        id: baseLine
        objectName: "fsVisualizerBaseline"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Theme.hairline
        color: Theme.fsLine
    }
}
