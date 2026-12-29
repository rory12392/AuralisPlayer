import QtQuick

// 「輸出」分區的「現在的狀態」（畫面規格 S-16）：目前的輸出、送到裝置的格式、位元完美或原因、
// 解碼超前與裝置緩衝的實際長度。SignalStatus 只在看得到時更新：換分區或離開時這個元件被卸載，
// 視窗隱藏（例：切到迷你播放器）或最小化時也停止。
StatusList {
    id: status

    readonly property bool seen: visible && Window.window !== null && Window.window.visible
                                 && Window.visibility !== Window.Minimized
    property bool watching: false

    function watch(on) {
        if (on === status.watching)
            return
        status.watching = on
        if (on)
            SignalStatus.addViewer()
        else
            SignalStatus.removeViewer()
    }

    // 解碼超前實際填得到的長度；停止或不知道時「—」
    function decodeAheadText(ms) {
        return ms < 0 ? "—" : qsTr("實際 %1 毫秒").arg(Math.round(ms))
    }

    // 一個裝置緩衝的實際長度（不到 10 毫秒寫一位小數）；裝置不接受設定的長度時說明
    function deviceBufferText(ms, fellBack) {
        if (ms < 0)
            return "—"
        const text = qsTr("實際 %1 毫秒").arg(ms < 9.95 ? ms.toFixed(1) : Math.round(ms))
        return fellBack ? qsTr("裝置不接受，改用裝置預設（%1）").arg(text) : text
    }

    onSeenChanged: watch(seen)
    Component.onCompleted: watch(seen)
    Component.onDestruction: watch(false)

    rows: [
        // 分區裡的「ASIO」和裝置清單一樣加 ®（商標規則第 15 條）
        { name: qsTr("輸出路徑"),
          value: Output.pathName === "ASIO" ? "ASIO®" : Output.pathName || "—" },
        { name: qsTr("裝置"), value: Output.deviceName || "—" },
        { name: qsTr("送到裝置的格式"), value: Output.formatText || "—" },
        { name: qsTr("訊號"), value: Output.statusText,
          tone: Output.statusVariant === "neutral" ? "ink"
                : Output.statusVariant === "idle" ? "muted" : Output.statusVariant },
        { name: qsTr("解碼超前"), value: status.decodeAheadText(SignalStatus.bufferFullMs) },
        { name: qsTr("裝置緩衝"),
          value: status.deviceBufferText(SignalStatus.deviceBufferMs, SignalStatus.deviceBufferFellBack),
          tone: SignalStatus.deviceBufferMs >= 0 && SignalStatus.deviceBufferFellBack ? "ink" : "muted" }
    ]
}
