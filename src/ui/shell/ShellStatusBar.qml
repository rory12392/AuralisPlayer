import QtQuick

// 狀態列（介面規範 §4）：內容區最下面。左邊是頁面的說明與輸出的說明，右邊是頁面的狀態文字、掃描進度與
// 其他背景工作。page 是目前的頁面（PageArea.page），scanHere 決定掃描進度在不在這裡顯示
// （音樂分頁顯示在側欄，同一時間只出現一處）。
Rectangle {
    id: statusBar

    property var page: null
    property bool scanHere: true

    implicitHeight: Theme.statusBarHeight
    color: Theme.bg

    Rectangle {
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: Theme.hairline
        color: Theme.line
    }
    // 左邊：頁面的說明文字（statusTextLeft，例：S-07「已選取 <n> 首…」），是一般文字
    Text {
        id: pageStatusLeft
        objectName: "pageStatusLeft"
        visible: text.length > 0
        anchors.left: parent.left
        anchors.leftMargin: Theme.space6
        anchors.verticalCenter: parent.verticalCenter
        width: Math.min(implicitWidth, Math.max(0, statusRight.x - Theme.space6 - x))
        text: statusBar.page ? statusBar.page.statusTextLeft ?? "" : ""
        font: Theme.small
        color: Theme.inkMuted
        elide: Text.ElideRight
    }
    // 輸出的說明（啟動時記住的輸出裝置不在、改用預設裝置）；是一般文字，不用等寬字
    Text {
        objectName: "outputNotice"
        visible: text.length > 0
        anchors.left: pageStatusLeft.visible ? pageStatusLeft.right : parent.left
        anchors.leftMargin: Theme.space6
        anchors.verticalCenter: parent.verticalCenter
        text: Output.notice
        font: Theme.small
        color: Theme.inkMuted
    }
    // 右邊：頁面的狀態文字（statusText，等寬，例：S-07「<n> 首符合」），再右邊是掃描進度；
    // 兩個都有時並排，掃描進度不被頁面文字蓋掉
    Row {
        id: statusRight
        objectName: "statusRight"
        anchors.right: parent.right
        anchors.rightMargin: Theme.space6
        anchors.verticalCenter: parent.verticalCenter
        spacing: Theme.space6

        Text {
            id: pageStatus
            objectName: "pageStatus"
            visible: text.length > 0
            anchors.verticalCenter: parent.verticalCenter
            text: statusBar.page ? statusBar.page.statusText ?? "" : ""
            font: Theme.monoSmall
            color: Theme.inkMuted
        }
        ScanStatus {
            id: scanStatus
            objectName: "scanStatus"
            visible: Library.scanning && !Library.scanDeferred && statusBar.scanHere
            anchors.verticalCenter: parent.verticalCenter
        }
        // 播放中暫緩的背景工作（S-14 的狀態列，US-32）；暫緩的掃描不另外顯示成執行中
        Text {
            id: deferredStatus
            objectName: "deferredStatus"
            visible: text.length > 0
            anchors.verticalCenter: parent.verticalCenter
            text: LowInterference.deferredText
            font: Theme.small
            color: Theme.inkMuted
        }
        JobStatus {
            objectName: "jobStatus"
            anchors.verticalCenter: parent.verticalCenter
            // 狀態列右邊扣掉頁面狀態與掃描進度後的寬度，整排不超出狀態列
            availableWidth: statusBar.width - Theme.space6 * 2
                            - (pageStatus.visible ? pageStatus.width + statusRight.spacing : 0)
                            - (deferredStatus.visible ? deferredStatus.width + statusRight.spacing : 0)
                            - (scanStatus.visible ? scanStatus.width + statusRight.spacing : 0)
        }
    }
}
