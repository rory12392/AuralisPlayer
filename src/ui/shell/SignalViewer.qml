import QtQuick

// 放進要顯示 SignalStatus 的畫面：看得到時 addViewer()，看不到（切頁、收合、全螢幕、視窗縮小或
// 隱藏）或拆掉時 removeViewer()，每次加的都會還回去。
Item {
    id: viewer

    readonly property bool watching: visible && Window.visibility !== Window.Hidden
                                     && Window.visibility !== Window.Minimized
    // 已經加了還沒還
    property bool added: false

    function sync(on) {
        if (on === viewer.added)
            return
        viewer.added = on
        if (on)
            SignalStatus.addViewer()
        else
            SignalStatus.removeViewer()
    }

    onWatchingChanged: viewer.sync(viewer.watching)
    Component.onCompleted: viewer.sync(viewer.watching)
    Component.onDestruction: viewer.sync(false)
}
