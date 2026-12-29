import QtQuick

// 把 SignalStatus 的六段與 Output 的輸出設定寫成 SignalPath、SignalPathMini 用的 stages
// （畫面規格 S-22）。訊號頁與正在播放面板共用，文字只在這裡寫一次。
QtObject {
    id: source

    readonly property bool stopped: SignalStatus.state === SignalStatus.Stopped
    readonly property list<string> titles: [qsTr("來源"), qsTr("解碼"), "DSP", qsTr("升頻"), qsTr("調變"), qsTr("輸出")]
    // 按節點開的設定分區；調變是升頻外掛做的，和升頻同一個分區
    readonly property list<string> sections: ["output", "output", "dsp", "dsp", "dsp", "output"]

    // 分區在不在：輸出是核心的，其他由模組登記（停用時沒有）
    function hasSection(id) {
        return UiRegistry.pageIds.indexOf("settings") >= 0
                && (id === "output" || UiRegistry.settingsSections.some(section => section.id === id))
    }
    function openSection(id) {
        Navigator.open("settings", { section: id })
    }

    function rateText(stage) {
        if (!stage.valid)
            return ""
        // DSD 的倍率是 2 的次方；48 kHz 系的位元率也寫最近的那一個
        if (stage.dsdRate > 0)
            return "DSD" + Math.pow(2, Math.round(Math.log2(stage.dsdRate / 44100)))
        return qsTr("%1 kHz").arg(stage.rate / 1000)
    }
    function bitsText(stage) {
        if (!stage.valid)
            return ""
        if (stage.dsdRate > 0)
            return qsTr("1 bit")
        return stage.isFloat ? qsTr("%1 bit 浮點").arg(stage.bits) : qsTr("%1 bit").arg(stage.bits)
    }

    readonly property var stages: {
        const path = SignalStatus.path
        const processors = SignalStatus.processors
        const list = []
        for (let i = 0; i < 6; ++i) {
            const stage = path[i]
            const isOutput = i === SignalStatus.Output
            const bypassed = !source.stopped && stage.bypassed
            let value = "—"
            let detail = ""
            if (isOutput) {
                // 停止時也有：目前的輸出設定。頁面上的「ASIO」加 ®（商標規則第 15 條）
                value = Output.deviceName || Output.pathName || "—"
                detail = Output.deviceName.length > 0
                         ? (Output.pathName === "ASIO" ? "ASIO®" : Output.pathName) : ""
            } else if (source.stopped) {
                value = "—"
            } else if (i === SignalStatus.Source) {
                value = Output.sourceText || "—"
            } else if (bypassed) {
                value = qsTr("旁通")
            } else if (i === SignalStatus.Dsp) {
                value = qsTr("%1 項處理").arg(processors.length)
                detail = processors.join(qsTr("、"))
            } else {
                value = stage.detail
            }
            const rate = source.stopped ? "" : source.rateText(stage)
            const bits = source.stopped ? "" : source.bitsText(stage)
            list.push({
                title: source.titles[i],
                value: value,
                detail: detail,
                rate: rate,
                bits: bits,
                state: isOutput ? "active" : source.stopped ? "idle" : bypassed ? "bypassed" : "active",
                link: source.hasSection(source.sections[i]),
                name: [source.titles[i], value, detail, rate, bits].filter(text => text.length > 0).join(" ")
            })
        }
        return list
    }
}
