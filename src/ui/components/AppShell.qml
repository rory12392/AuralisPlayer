pragma ComponentBehavior: Bound
import QtQuick

// 主視窗骨架（介面規範 §4）：上排、側欄、內容區（頁面工具列、頁面、狀態列）、右側面板、播放列、通知列。
// 側欄與右側面板只在音樂分頁；其他上排分頁（例：設定）的內容用整個寬度。
// 頁面、側欄區塊與面板頁籤由 UiRegistry 登記、以 Loader 載入：載入失敗只讓那一塊顯示錯誤區塊。
// 子項目的宣告順序就是 Tab 順序：上排 → 側欄 → 頁面工具列 → 內容 → 面板 → 播放列。
Item {
    id: shell

    // 播放列的內容（主視窗放 shell/Playbar.qml）
    property url playbarSource
    readonly property bool fullscreen: Navigator.fullscreen
    // 目前頁不是登記的上排分頁時都屬於「音樂」
    readonly property bool musicTab: Navigator.currentTopTab.length === 0
    // 離開音樂分頁前最後開的音樂頁（id、params），按「音樂」時回到這裡
    property var lastMusicPage: null

    function rememberMusicPage() {
        // 目前分頁的登記被收回時 currentTopTab 也是空的，那一頁已經不在，不能記成音樂頁
        // 參數要複製：直接存 Navigator.params 的話，換頁後可能跟著變成新頁的參數
        if (shell.musicTab && !shell.fullscreen && UiRegistry.pageIds.indexOf(Navigator.currentPage) >= 0)
            shell.lastMusicPage = { id: Navigator.currentPage, params: Object.assign({}, Navigator.params) }
    }
    // 切到音樂分頁；已經在音樂頁時不做事。沒有記住的頁面時照啟動的規則：還沒有音樂資料夾開歡迎頁，
    // 否則開側欄第一頁
    function showMusic() {
        const pages = UiRegistry.pageIds
        if (shell.musicTab && pages.indexOf(Navigator.currentPage) >= 0)
            return
        const last = shell.lastMusicPage
        if (last !== null && pages.indexOf(last.id) >= 0)
            Navigator.open(last.id, last.params)
        else if (!Library.hasFolders && pages.indexOf("welcome") >= 0)
            Navigator.open("welcome")
        else if (UiRegistry.sidebarPages.length > 0)
            Navigator.open(UiRegistry.sidebarPages[0].id)
    }
    // 面板開關（Ctrl+I、播放列的按鈕）：面板只在音樂分頁，其他分頁按下時切回音樂並展開
    function togglePanel() {
        if (shell.musicTab) {
            ShellState.panelOpen = !ShellState.panelOpen
        } else {
            shell.showMusic()
            ShellState.panelOpen = true
        }
    }
    // 收起側欄或面板時，焦點在裡面的話交回殼：看不見的元件還留著焦點會吃掉空白鍵與 Enter
    function releaseFocus(area) {
        if (shell.fullscreen || !shell.Window.window)
            return
        for (let at = shell.Window.activeFocusItem; at; at = at.parent) {
            if (at === area) {
                shell.forceActiveFocus()
                return
            }
        }
    }

    Component.onCompleted: shell.rememberMusicPage()

    // 空白鍵＝播放／暫停（介面規範 §7）：不用 Shortcut，焦點所在的按鈕、文字框、清單列沒有用掉空白鍵時
    // 才傳到這裡，所以按鈕的空白鍵觸發與文字輸入照常
    Keys.onSpacePressed: event => {
        if (event.isAutoRepeat)
            return
        Player.togglePause()
    }
    // 直接打字＝打開指令面板並帶入那個字（S-23）。和空白鍵一樣，焦點所在的元件沒有用掉的鍵才會傳到這裡：
    // 封面牆的字母跳轉、輸入框的文字、清單的 Enter 都先拿走；對話框、選單與浮層開著時按鍵不經過殼
    Keys.onPressed: event => {
        event.accepted = false
        if (shell.fullscreen || event.isAutoRepeat || !shell.isTyping(event))
            return
        PaletteModel.open(event.text)
        event.accepted = true
    }
    // 打得出來的字：不含空白、控制字元（Enter、Esc、Delete）與帶 Ctrl、Alt、Win 的組合
    function isTyping(event) {
        const at = shell.Window.activeFocusItem
        return event.text.trim().length > 0 && event.text.charCodeAt(0) > 0x20 && event.text.charCodeAt(0) !== 0x7f
            && !(event.modifiers & (Qt.ControlModifier | Qt.AltModifier | Qt.MetaModifier))
            && !(at instanceof TextInput) && !(at instanceof TextEdit)
    }
    // 指令面板執行的指令換了頁時，開啟前的元件可能已經不在或看不見：焦點交回殼，空白鍵與打字才有人接
    function keepFocus() {
        const at = shell.Window.activeFocusItem
        if (!shell.fullscreen && (at === null || !at.visible || at === shell.Window.contentItem))
            shell.forceActiveFocus()
    }
    Shortcut {
        sequences: ["Ctrl+K", StandardKey.Find]
        enabled: !shell.fullscreen
        onActivated: PaletteModel.open()
    }
    Shortcut {
        sequence: "Ctrl+Right"
        onActivated: Player.next()
    }
    Shortcut {
        sequence: "Ctrl+Left"
        onActivated: Player.previous()
    }
    // 輸出面板（畫面規格 S-14）在上排的輸出按鈕上
    Shortcut {
        sequence: "Ctrl+O"
        enabled: !shell.fullscreen
        onActivated: Output.panelOpen = !Output.panelOpen
    }
    Shortcut {
        sequence: "Ctrl+I"
        onActivated: shell.togglePanel()
    }
    Shortcut {
        sequence: "Ctrl+,"
        onActivated: Navigator.open("settings")
    }
    Shortcut {
        sequences: [StandardKey.Back]
        onActivated: Navigator.back()
    }
    // 面板切到歌詞（收合時先展開）；沒有登記歌詞面板（LYR 停用）時 showPanel 不做事
    Shortcut {
        sequence: "Ctrl+L"
        enabled: !shell.fullscreen
        onActivated: Navigator.showPanel("panel/lyrics")
    }
    // 切到迷你播放器（AC-24-1）：主視窗 → 替代視窗；全螢幕中、沒有登記時不作用。
    // 從替代視窗回來的 Ctrl+M 由替代視窗自己處理（呼叫 WindowMode.showMain()）
    Shortcut {
        sequence: "Ctrl+M"
        enabled: !shell.fullscreen && WindowMode.available
        onActivated: WindowMode.showAlternate()
    }
    // 進入／離開全螢幕；沒有登記全螢幕頁時不做事
    Shortcut {
        sequence: "F11"
        enabled: Navigator.fullscreenPage.length > 0
        onActivated: Navigator.toggleFullscreen()
    }
    // Esc 離開全螢幕：和空白鍵一樣不用 Shortcut，全螢幕頁自己用掉的 Esc（例：關掉頁面裡的浮層）
    // 不會傳到這裡；空白鍵、左右鍵也是全螢幕頁先拿到
    Keys.onEscapePressed: event => {
        if (shell.fullscreen)
            Navigator.leaveFullscreen()
        else
            event.accepted = false
    }
    // 全螢幕頁的主題（DESIGN §2.3、T-94、T-121）：全螢幕期間有效主題照全螢幕頁的
    // property string fullscreenTheme（dark／light／follow，沒有提供時 dark），
    // 和切頁在同一個訊號裡換好，不會畫出一幀主題不對的畫面；不改使用者的 ui/theme 設定
    Binding {
        target: ThemeController
        property: "fullscreen"
        value: shell.fullscreen
    }
    Binding {
        target: ThemeController
        property: "fullscreenTheme"
        value: fullscreenArea.page && typeof fullscreenArea.page.fullscreenTheme === "string"
               ? fullscreenArea.page.fullscreenTheme : "dark"
    }
    onFullscreenChanged: {
        // 離開全螢幕後按鍵回到殼（空白鍵＝播放／暫停）
        if (!shell.fullscreen)
            shell.forceActiveFocus()
    }
    Connections {
        target: Navigator
        function onCurrentChanged() {
            shell.rememberMusicPage()
        }
        // Navigator.showPanel：展開面板並切到那個頁籤；面板只在音樂分頁，不在時先切回去
        function onPanelRequested(panelId) {
            if (!shell.musicTab)
                shell.showMusic()
            ShellState.panelOpen = true
            panel.select(panelId)
        }
    }
    // 播放列的「正在播放面板」按鈕
    Connections {
        target: ShellState
        function onPanelToggleRequested() {
            shell.togglePanel()
        }
    }

    TopBar {
        id: topBar
        objectName: "topBar"
        visible: !shell.fullscreen
        anchors { left: parent.left; right: parent.right; top: parent.top }
        onTabActivated: id => {
            if (id.length === 0)
                shell.showMusic()
            else if (id !== Navigator.currentTopTab)
                Navigator.open(id)
        }
    }

    Sidebar {
        id: sidebar
        objectName: "sidebar"
        visible: !shell.fullscreen && shell.musicTab
        anchors { left: parent.left; top: topBar.bottom; bottom: notice.top }
        onVisibleChanged: {
            if (!visible)
                shell.releaseFocus(sidebar)
        }
    }

    Item {
        id: content
        visible: !shell.fullscreen
        anchors {
            left: shell.musicTab ? sidebar.right : parent.left
            right: panel.left
            top: topBar.bottom
            bottom: notice.top
        }

        // 頁面自己的工具列（頁面的 toolbar）；沒有的頁面不留空列
        Item {
            id: pageToolbarRow
            objectName: "pageToolbarRow"
            visible: toolbarLoader.sourceComponent !== null
            anchors { left: parent.left; right: parent.right; top: parent.top }
            height: visible ? Theme.controlHeight + 2 * Theme.space2 : 0

            Loader {
                id: toolbarLoader
                objectName: "pageToolbar"
                anchors.fill: parent
                anchors.leftMargin: Theme.space6
                anchors.rightMargin: Theme.space6
                sourceComponent: pageLoader.page ? pageLoader.page.toolbar ?? null : null
            }
            Rectangle {
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: Theme.hairline
                color: Theme.line
            }
        }

        PageArea {
            id: pageLoader
            objectName: "pageArea"
            anchors { left: parent.left; right: parent.right; top: pageToolbarRow.bottom; bottom: statusBar.top }
            source: shell.fullscreen ? "" : Navigator.currentSource
        }

        ShellStatusBar {
            id: statusBar
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
            page: pageLoader.page
            scanHere: !shell.musicTab
        }
    }

    SidePanel {
        id: panel
        // 截圖時主程式用這個名稱找到它切頁籤
        objectName: "sidePanel"
        visible: !shell.fullscreen && shell.musicTab && ShellState.panelOpen
        width: visible ? Theme.panelWidth : 0
        anchors { right: parent.right; top: topBar.bottom; bottom: notice.top }
        onVisibleChanged: {
            if (!visible)
                shell.releaseFocus(panel)
        }
    }

    NoticeBar {
        id: notice
        anchors { left: parent.left; right: parent.right; bottom: playbar.top }
    }

    Rectangle {
        id: playbar
        objectName: "playbar"
        visible: !shell.fullscreen
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: visible ? Theme.barHeight : 0
        color: Theme.surface
        Rectangle {
            anchors { left: parent.left; right: parent.right; top: parent.top }
            height: Theme.hairline
            color: Theme.line
        }
        Loader {
            id: playbarLoader
            anchors.fill: parent
            source: shell.playbarSource
        }
        Text {
            visible: playbarLoader.status !== Loader.Ready
            anchors.centerIn: parent
            text: qsTr("尚未播放")
            font: Theme.bodyMedium
            color: Theme.inkMuted
        }
    }

    // 全螢幕頁蓋住整個視窗（例：全螢幕正在播放）；載入後鍵盤焦點給頁面，按鍵頁面先處理
    PageArea {
        id: fullscreenArea
        objectName: "fullscreenArea"
        anchors.fill: parent
        visible: shell.fullscreen
        source: shell.fullscreen ? Navigator.currentSource : ""
        onItemChanged: {
            if (item)
                item.forceActiveFocus()
        }
    }

    CommandPalette {
        objectName: "commandPalette"
        onClosed: shell.keepFocus()
    }

    DialogHost {}
}
