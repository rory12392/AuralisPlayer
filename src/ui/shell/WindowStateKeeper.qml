import QtQuick

// 主視窗的大小、位置與最大化（介面規範 §7）：啟動時 restore() 套用 ShellState 記住的狀態一次，之後
// 不用繫結覆寫使用者在標題列、Win+↑ 這類系統操作做的最大化或還原（原本 visibility 繫結在 ShellState 與
// Navigator 上，開關面板、切頁都會重算成一般視窗，T-92）。全螢幕進出後回到進入前的最大化或一般視窗；
// 關閉時 save() 記下最大化狀態，一般視窗時另外記位置與大小。
// 視窗模式（迷你播放器，WindowMode）也在這裡：建立替代視窗、隱藏與還原主視窗（檔案最後一段）。
QtObject {
    id: keeper

    required property Window target
    // 全螢幕頁（Navigator.fullscreen）
    property bool fullscreen: false
    // 全螢幕以外最後一次的狀態：最大化或一般視窗（最小化不算）
    property bool maximized: false

    function stateVisibility() {
        return keeper.fullscreen ? Window.FullScreen : keeper.maximized ? Window.Maximized : Window.Windowed
    }

    function restore() {
        keeper.target.width = ShellState.windowWidth
        keeper.target.height = ShellState.windowHeight
        if (ShellState.hasPosition) {
            keeper.target.x = ShellState.windowX
            keeper.target.y = ShellState.windowY
        }
        keeper.maximized = ShellState.maximized
        keeper.target.visibility = keeper.stateVisibility()
    }

    function save() {
        ShellState.maximized = keeper.maximized
        if (keeper.hiddenForAlternate) {
            // 在替代視窗時結束：記主視窗隱藏前的狀態，下次啟動照舊開主視窗
            if (keeper.hiddenWindowed) {
                ShellState.windowX = keeper.hiddenGeometry.x
                ShellState.windowY = keeper.hiddenGeometry.y
                ShellState.windowWidth = keeper.hiddenGeometry.width
                ShellState.windowHeight = keeper.hiddenGeometry.height
            }
        } else if (keeper.target.visibility === Window.Windowed) {
            ShellState.windowX = keeper.target.x
            ShellState.windowY = keeper.target.y
            ShellState.windowWidth = keeper.target.width
            ShellState.windowHeight = keeper.target.height
        }
        ShellState.save()
    }

    // 包含 (x, y) 的螢幕（screens 是 Application.screens 這類有 virtualX、virtualY、width、height 的
    // 物件），都不包含時 null
    function screenAt(screens, x, y) {
        for (let i = 0; i < screens.length; ++i) {
            const s = screens[i]
            if (x >= s.virtualX && x < s.virtualX + s.width && y >= s.virtualY && y < s.virtualY + s.height)
                return s
        }
        return null
    }

    function applyState() {
        // 全螢幕開在主視窗目前所在的螢幕（視窗中心所在的那個），不是上次全螢幕或啟動時的螢幕
        if (keeper.fullscreen) {
            const t = keeper.target
            const here = keeper.screenAt(Application.screens,t.x + t.width / 2, t.y + t.height / 2)
            if (here !== null && here.name !== t.screen.name)
                t.screen = here
        }
        keeper.target.visibility = keeper.stateVisibility()
    }

    // 進出全螢幕不畫出跑版的一格（P-LYR-11）：原生視窗改大小時，系統在新的一格畫出來之前沿用上一格
    // 畫面（進入時是一般頁擠在全螢幕的角落，離開時是全螢幕頁被裁成視窗大小）。所以換頁後先用整片
    // 底色（新狀態的 Theme.bg）蓋住視窗、等這一格交換出去，再改視窗狀態；視窗狀態到位後再畫一格
    // （新頁面在遮罩底下排好新尺寸）才拿掉遮罩。全靠 frameSwapped 數格子，不用計時器猜時間
    // 0：沒有在換；1：等遮罩那一格交換出去；2：等視窗狀態到位；3：到位後再等一格
    property int phase: 0
    // 第 1 段要等兩格：換頁時可能已經有一格（沒有遮罩的）在畫，先交換出去的是它
    property int coverFrames: 0
    // 視窗狀態一直沒到位時（例：系統不讓改）最多等這麼多格就拿掉遮罩，不會一直蓋著
    readonly property int settleFrameLimit: 10
    property int settleFrames: 0

    onFullscreenChanged: {
        const t = keeper.target
        if (!t.visible || t.visibility === Window.Minimized) {
            keeper.phase = 0
            keeper.applyState()
            return
        }
        keeper.phase = 1
        keeper.coverFrames = 0
        t.update()
    }

    readonly property Rectangle cover: Rectangle {
        objectName: "windowStateCover"
        parent: keeper.target ? keeper.target.contentItem : null
        anchors.fill: parent
        z: 1000000
        visible: keeper.phase !== 0
        color: Theme.bg
    }

    readonly property Connections frames: Connections {
        target: keeper.target
        enabled: keeper.phase !== 0
        function onFrameSwapped() {
            const t = keeper.target
            if (keeper.phase === 1) {
                keeper.coverFrames += 1
                if (keeper.coverFrames < 2) {
                    t.update()
                    return
                }
                keeper.phase = 2
                keeper.settleFrames = 0
                keeper.applyState()
            } else if (keeper.phase === 2) {
                keeper.settleFrames += 1
                if (t.visibility === keeper.stateVisibility() || keeper.settleFrames >= keeper.settleFrameLimit)
                    keeper.phase = 3
            } else {
                keeper.phase = 0
            }
            t.update()
        }
    }

    // 保險：視窗被別的視窗整個蓋住時 Qt 不畫新的格子、收不到 frameSwapped（例：從背景行程開的
    // --soak --fullscreen），這時跑版也看不到，直接改視窗狀態、拿掉遮罩，不會卡在遮罩。正常換狀態
    // 只要幾格，不會等到它
    readonly property Timer watchdog: Timer {
        interval: 500
        running: keeper.phase !== 0
        onTriggered: {
            if (keeper.phase === 1)
                keeper.applyState()
            keeper.phase = 0
        }
    }

    readonly property Connections watcher: Connections {
        target: keeper.target
        function onVisibilityChanged(visibility) {
            if (keeper.fullscreen)
                return
            if (visibility === Window.Maximized)
                keeper.maximized = true
            else if (visibility === Window.Windowed)
                keeper.maximized = false
        }
    }

    // ---- 視窗模式（迷你播放器，AC-24-1）----
    // 模組登記的替代視窗由這裡建立（第一次切過去時），切回主視窗時只隱藏、取消登記時銷毀。
    // 載不到或根物件不是 Window 時回報核心，核心切回主視窗並顯示通知（主視窗一定回得來）
    property Window alternateWindow: null
    property string alternateWindowSource: ""
    // 主視窗隱藏中（在替代視窗）；隱藏前是一般視窗時記下位置與大小，切回與 save() 用
    property bool hiddenForAlternate: false
    property bool hiddenWindowed: false
    property rect hiddenGeometry: Qt.rect(0, 0, 0, 0)
    // 程式結束中：之後核心切回主視窗（收回模組的登記）時不再把主視窗顯示出來
    property bool quitting: false

    function createAlternateWindow() {
        const source = String(WindowMode.source)
        const component = Qt.createComponent(source)
        if (component.status !== Component.Ready) {
            WindowMode.reportFailure(component.errorString())
            return false
        }
        const created = component.createObject(keeper, { transientParent: null })
        // 只認 Window：根物件要是頂層視窗
        if (created === null || !(created instanceof Window)) {
            if (created !== null)
                created.destroy()
            WindowMode.reportFailure("根物件不是 Window")
            return false
        }
        keeper.alternateWindow = created
        keeper.alternateWindowSource = source
        return true
    }

    function dropAlternateWindow() {
        if (keeper.alternateWindow === null)
            return
        const old = keeper.alternateWindow
        keeper.alternateWindow = null
        keeper.alternateWindowSource = ""
        old.hide()
        old.destroy()
    }

    function showAlternateWindow() {
        if (keeper.hiddenForAlternate)
            return
        if (keeper.alternateWindow !== null && keeper.alternateWindowSource !== String(WindowMode.source))
            keeper.dropAlternateWindow()
        if (keeper.alternateWindow === null && !keeper.createAlternateWindow())
            return
        const t = keeper.target
        keeper.hiddenWindowed = t.visibility === Window.Windowed
        if (keeper.hiddenWindowed)
            keeper.hiddenGeometry = Qt.rect(t.x, t.y, t.width, t.height)
        keeper.hiddenForAlternate = true
        keeper.alternateWindow.show()
        keeper.alternateWindow.requestActivate()
        t.visible = false
    }

    function showMainWindow() {
        if (!keeper.hiddenForAlternate || keeper.quitting)
            return
        keeper.hiddenForAlternate = false
        const t = keeper.target
        if (keeper.hiddenWindowed) {
            t.x = keeper.hiddenGeometry.x
            t.y = keeper.hiddenGeometry.y
            t.width = keeper.hiddenGeometry.width
            t.height = keeper.hiddenGeometry.height
        }
        // 先顯示主視窗再隱藏替代視窗，中間不會沒有任何視窗
        t.visibility = keeper.stateVisibility()
        t.requestActivate()
        if (keeper.alternateWindow !== null)
            keeper.alternateWindow.hide()
    }

    readonly property Connections windowModeWatcher: Connections {
        target: WindowMode
        function onModeChanged() {
            if (WindowMode.alternate)
                keeper.showAlternateWindow()
            else
                keeper.showMainWindow()
        }
        function onAvailableChanged() {
            if (!WindowMode.available || String(WindowMode.source) !== keeper.alternateWindowSource)
                keeper.dropAlternateWindow()
        }
    }

    // 替代視窗被系統關閉（Alt+F4、工作列「關閉視窗」）：回主視窗。不拒絕關閉，程式結束不會被擋
    readonly property Connections alternateWatcher: Connections {
        target: keeper.alternateWindow
        function onClosing() {
            WindowMode.showMain()
        }
    }

    readonly property Connections quitWatcher: Connections {
        target: Qt.application
        function onAboutToQuit() {
            if (keeper.hiddenForAlternate)
                keeper.save()
            keeper.quitting = true
        }
    }
}
