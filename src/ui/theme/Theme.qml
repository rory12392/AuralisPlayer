pragma Singleton
import QtQuick

// 設計 token（介面規範 §2.1）。只有這個資料夾可以寫色碼與數值，其他 QML 一律用這裡的 token。
QtObject {
    // ThemeController 由 C++ 在引擎建立前決定深淺色
    readonly property bool dark: ThemeController.dark

    // 色彩（Void 深色 : Paper 淺色）
    readonly property color bg:            dark ? "#060607" : "#f2f2f0"
    // 不用底色分層：面板、播放列、對話框靠 1px 線分區，所以 surface 等於 bg
    readonly property color surface:       bg
    readonly property color surfaceRaised: dark ? "#181819" : "#e2e2e0"
    readonly property color line:          dark ? "#474747" : "#aeaead"
    readonly property color lineFaint:     dark ? "#1d1d1e" : "#dbdbda"
    readonly property color lineStrong:    dark ? "#6e6e70" : "#707074"
    readonly property color ink:           dark ? "#ededeb" : "#101012"
    readonly property color inkMuted:      dark ? "#8c8c90" : "#5a5a60"
    readonly property color inkFaint:      dark ? "#5e5e62" : "#8a8a8e"
    readonly property color amber:         dark ? "#e0a34a" : "#8f5810"
    // token 名稱照介面規範；Qt 6.12 的 qmllint 把 on 開頭當成 amber 的訊號處理器名稱，這個屬性不是
    readonly property color onAmber:       dark ? "#060607" : "#ffffff" // qmllint disable signal-handler-name-clash
    readonly property color signal:        dark ? "#e5584b" : "#b3261e"
    readonly property color focus:         ink
    readonly property color transparent:   "transparent"
    readonly property color coverMark:     dark ? "#73ffffff" : "#73000000"

    // 字級（pixelSize）與行高
    readonly property int textDisplay: 44;  readonly property int lineDisplay: 56
    readonly property int textTitle:   32;  readonly property int lineTitle:   40
    readonly property int textLyric:   22;  readonly property int lineLyric:   32
    readonly property int textHeading: 20;  readonly property int lineHeading: 28
    readonly property int textReadout: 15;  readonly property int lineReadout: 20
    readonly property int textBody:    14;  readonly property int lineBody:    20
    readonly property int textSmall:   12;  readonly property int lineSmall:   16
    readonly property int textLabel:   11;  readonly property int lineLabel:   16
    // label 的字距是 0.12em
    readonly property real labelTracking: 0.12 * textLabel
    readonly property real brandTracking: 4.0
    readonly property int weightLight: 300; readonly property int weightRegular: 400; readonly property int weightMedium: 500

    // 字體：基本字族（退回順序在 ThemeController）
    readonly property font sans: ThemeController.sansFont
    readonly property font mono: ThemeController.monoFont
    // 字型 token：QML 不能在 font: 之後再設 font.pixelSize，所以每個用途一個完整的字型（§2.4）。
    // 標題寬體（Michroma，只有一個字重；字重只影響退回的中日文字）
    readonly property font title:   ThemeController.makeFont(ThemeController.HeadingFont, textTitle, weightLight)
    readonly property font heading: ThemeController.makeFont(ThemeController.HeadingFont, textHeading, weightRegular)
    readonly property font brand:   ThemeController.makeFont(ThemeController.HeadingFont, textLabel, weightRegular, brandTracking, true)
    readonly property font monoReadout: ThemeController.makeFont(ThemeController.HeadingFont, textReadout, weightRegular)
    // 內文（系統字）：主要文字用細體；小字與灰色（inkMuted）的次要文字用一般字重，細體會看起來偏淡（§2.4）
    readonly property font body:    ThemeController.makeFont(ThemeController.SansFont, textBody, weightLight)
    readonly property font bodyMedium: ThemeController.makeFont(ThemeController.SansFont, textBody, weightRegular)
    readonly property font small:   ThemeController.makeFont(ThemeController.SansFont, textSmall, weightRegular)
    readonly property font lyricActive: ThemeController.makeFont(ThemeController.SansFont, textHeading, weightRegular)
    readonly property font lyric:   ThemeController.makeFont(ThemeController.SansFont, textLyric, weightLight)
    readonly property font display: ThemeController.makeFont(ThemeController.SansFont, textDisplay, weightLight)
    // 小標與數值（JetBrains Mono，等寬）
    readonly property font label:   ThemeController.makeFont(ThemeController.MonoFont, textLabel, weightMedium, labelTracking, true)
    readonly property font monoSmall:   ThemeController.makeFont(ThemeController.MonoFont, textSmall, weightRegular)

    // 間距（4px 為單位）
    readonly property int space1: 4;  readonly property int space2: 8;  readonly property int space3: 12
    readonly property int space4: 16; readonly property int space6: 24; readonly property int space8: 32
    readonly property int space12: 48; readonly property int space24: 96

    // 尺寸
    readonly property int controlHeight: 32;  readonly property int chipHeight: 26
    readonly property int rowHeight: 44;      readonly property int rowHeightCompact: 36
    readonly property int headerHeight: 56;   readonly property int barHeight: 96
    readonly property int sidebarWidth: 220;  readonly property int panelWidth: 336
    readonly property int hitMin: 24;         readonly property int hairline: 1
    readonly property int coverThumb: 32;     readonly property int coverBar: 48
    readonly property int focusWidth: 2;      readonly property int statusBarHeight: 36
    readonly property int filterBarHeight: 44
    readonly property int windowMinWidth: 960; readonly property int windowMinHeight: 640

    // 圓角：只有直角
    readonly property int radius0: 0

    // 動畫（毫秒）；系統關掉「顯示動畫」時全部是 0。全螢幕中換主題的那一刻 motionState 也是 0
    // （ThemeController.instantThemeSwitch）：共用元件的顏色不淡入，不會有一格深字配深底（T-121）
    readonly property int motionState: ThemeController.reduceMotion || ThemeController.instantThemeSwitch ? 0 : 150
    readonly property int motionPanel: ThemeController.reduceMotion ? 0 : 250
    // 頁面第一次出現時內容進場，只跑一次
    readonly property int motionEnter: ThemeController.reduceMotion ? 0 : 800
    // 全螢幕底色在換深淺色時直接換成另一版，不走過渡（DESIGN §2.3），換歌時才過渡
    readonly property int motionTint:  ThemeController.reduceMotion || ThemeController.instantThemeSwitch ? 0 : 600
    // 轉場共用的緩動曲線 cubic-bezier(.2, .7, .2, 1)；用法 easing.bezierCurve: Theme.easeStandard
    // （設了 bezierCurve，easing.type 就是 BezierSpline，不用另外寫）
    readonly property list<real> easeStandard: [0.2, 0.7, 0.2, 1, 1, 1]
    readonly property int noticeTimeout: 6000
}
