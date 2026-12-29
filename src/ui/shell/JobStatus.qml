import QtQuick

// 其他背景工作（介面規範 §6：R128、歌詞查詢）：執行超過約 300 ms 的才出現，顯示最早的一個
// 加「＋n 個」。名稱在寬度不夠時省略，整塊不超過 availableWidth
Row {
    id: jobStatus

    property real availableWidth: Number.POSITIVE_INFINITY
    // 扣掉這一塊的其他部分後，名稱還能用的寬度
    readonly property real nameRoom: availableWidth - jobLine.width - jobCancel.width - spacing * 2
                                     - (jobMore.visible ? jobMore.width + spacing : 0)

    visible: Jobs.active
    spacing: Theme.space3

    ProgressLine {
        id: jobLine
        anchors.verticalCenter: parent.verticalCenter
        width: Theme.space24
        value: Jobs.progress
        indeterminate: Jobs.indeterminate
        label: Jobs.name
    }
    Text {
        objectName: "jobName"
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(0, Math.min(implicitWidth, jobStatus.nameRoom))
        text: Jobs.name
        font: Theme.small
        color: Theme.inkMuted
        elide: Text.ElideRight
    }
    Text {
        id: jobMore
        objectName: "jobMore"
        visible: Jobs.moreCount > 0
        anchors.verticalCenter: parent.verticalCenter
        text: qsTr("＋%1 個").arg(Jobs.moreCount)
        font: Theme.small
        color: Theme.inkMuted
    }
    Button {
        id: jobCancel
        objectName: "jobCancel"
        anchors.verticalCenter: parent.verticalCenter
        height: Theme.chipHeight
        text: qsTr("取消")
        Accessible.name: qsTr("取消%1").arg(Jobs.name)
        onClicked: Jobs.cancel()
    }
}
