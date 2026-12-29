import QtQuick

// 掃描中（介面規範 §6、AC-08-1）：不擋畫面，顯示進度與已掃描數／總數。
// 音樂分頁放在側欄最下面，其他分頁放在狀態列；由使用處決定哪一處顯示。
// availableWidth 放不下一行時分兩行（進度在上、數字在下），數字不截斷。
Grid {
    id: status

    property real availableWidth: Number.POSITIVE_INFINITY
    readonly property bool oneLine: Theme.space24 + columnSpacing + count.implicitWidth <= availableWidth

    columns: oneLine ? 2 : 1
    columnSpacing: Theme.space3
    rowSpacing: Theme.space2
    verticalItemAlignment: Grid.AlignVCenter

    ProgressLine {
        width: status.oneLine ? Theme.space24 : status.availableWidth
        value: Library.progress
        indeterminate: Library.totalCount === 0
        label: qsTr("掃描進度")
    }
    Text {
        id: count
        text: Library.progressText.length > 0 ? qsTr("已掃描 %1").arg(Library.progressText)
                                              : qsTr("正在列出檔案")
        font: Theme.monoSmall
        color: Theme.inkMuted
    }
}
