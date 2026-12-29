import QtQuick

// 波形進度條（介面規範 §3）：就是 Slider 的 progress 變體，有輪廓（peaks）時把軌道換成整首的波形，
// 已播放的部分是 amber、還沒播放的是 lineStrong；沒有輪廓時和 progress 完全一樣。
// 滑鼠、鍵盤、焦點、停用與無障礙都是 Slider 的，兩種樣子的行為相同。
// 播放位置改變只移動遮罩（playedMask）的寬度，長條不重畫。例：
// WaveformSeek { label: qsTr("播放進度"); peaks: Waveform.peaks; from: 0; to: 1000; keyStep: 5000 }
Slider {
    id: control

    // 每點一個位元組的 ArrayBuffer（0–255），空的表示沒有輪廓
    property var peaks: new ArrayBuffer(0)
    readonly property bool hasWaveform: peaks.byteLength > 0

    variant: "progress"
    trackVisible: !hasWaveform

    Item {
        id: waveform
        objectName: "waveform"
        visible: control.hasWaveform
        // 在軌道的位置：把手的下面
        z: -0.5
        x: control.leftPadding
        y: control.topPadding
        width: control.availableWidth
        height: control.availableHeight

        WaveformBars {
            objectName: "unplayedBars"
            anchors.fill: parent
            peaks: control.peaks
            color: control.enabled ? Theme.lineStrong : Theme.line
        }
        Item {
            objectName: "playedMask"
            width: control.visualPosition * parent.width
            height: parent.height
            clip: true

            // 和底下那份的長條位置完全相同、顏色不透明，所以直接蓋住
            WaveformBars {
                objectName: "playedBars"
                width: waveform.width
                height: waveform.height
                peaks: control.peaks
                color: control.enabled ? Theme.amber : Theme.inkFaint
            }
        }
    }
}
