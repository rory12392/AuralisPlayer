import QtQuick
import QtTest
import Auralis.Ui

// 設計 token（AC-37-2，T-230）：對比度直接從 Theme 讀值計算（WCAG 2 相對亮度），深淺色各一輪；
// 緩動曲線與動畫 token；選取列的琥珀線；沒有封面時的全螢幕底色和 bg 相同。
Item {
    id: root
    width: 600
    height: 400

    SidebarItem { id: currentItem; width: 220; text: "目前頁"; current: true }
    SidebarItem { id: otherItem; y: 40; width: 220; text: "其他頁" }
    TrackRow { id: selectedRow; y: 80; width: 600; title: "選取"; highlighted: true }
    TrackRow { id: plainRow; y: 130; width: 600; title: "一般" }
    StatusTag { id: amberTag; y: 180; text: "位元完美"; variant: "amber" }
    NumberAnimation { id: animation; easing.bezierCurve: Theme.easeStandard }

    TestCase {
        name: "ThemeTokens"
        when: windowShown

        property string originalMode

        function initTestCase() {
            originalMode = ThemeController.mode
        }
        function cleanupTestCase() {
            ThemeController.overrideMode(originalMode)
        }

        function luminance(c) {
            const f = v => v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4)
            return 0.2126 * f(c.r) + 0.7152 * f(c.g) + 0.0722 * f(c.b)
        }
        function contrast(a, b) {
            const la = luminance(a)
            const lb = luminance(b)
            return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05)
        }

        function test_ac37_2_contrast_data() {
            const rows = []
            for (const mode of ["void", "paper"]) {
                for (const fg of ["ink", "inkMuted", "amber", "signal"])
                    for (const bg of ["bg", "surface", "surfaceRaised"])
                        rows.push({ tag: mode + " " + fg + "/" + bg, mode: mode, fg: fg, bg: bg, min: 4.5 })
                for (const fg of ["inkFaint", "lineStrong"])
                    rows.push({ tag: mode + " " + fg + "/bg", mode: mode, fg: fg, bg: "bg", min: 3 })
            }
            return rows
        }
        function test_ac37_2_contrast(data) {
            ThemeController.overrideMode(data.mode)
            compare(Theme.dark, data.mode === "void")
            const ratio = contrast(Theme[data.fg], Theme[data.bg])
            verify(ratio >= data.min, "對比 " + ratio.toFixed(2) + "，應 ≥ " + data.min)
        }

        // C++ 裡沒有封面時的底色要和 bg 一起改
        function test_ac37_2_no_cover_backdrop_is_bg() {
            ThemeController.overrideMode("paper")
            verify(Qt.colorEqual(ThemeController.lightBackdrop(""), Theme.bg))
        }

        function test_ac37_2_ease_and_motion() {
            compare(animation.easing.type, Easing.BezierSpline)
            const curve = animation.easing.bezierCurve
            compare(curve.length, 6)
            for (let i = 0; i < 6; ++i)
                fuzzyCompare(curve[i], [0.2, 0.7, 0.2, 1, 1, 1][i], 0.0001)
            compare(Theme.motionPanel, ThemeController.reduceMotion ? 0 : 250)
            compare(Theme.motionEnter, ThemeController.reduceMotion ? 0 : 800)
        }

        // 內文字重：主要文字 300，小字與灰色的次要文字 400；歌詞目前行用內文字族，不用寬體字
        function test_ac37_2_text_weights() {
            compare(Theme.body.weight, 300)
            compare(Theme.bodyMedium.weight, 400)
            compare(Theme.small.weight, 400)
            compare(Theme.lyricActive.weight, 400)
            compare(Theme.lyricActive.family, Theme.body.family)
            compare(Theme.lyricActive.pixelSize, Theme.textHeading)
            compare(findChild(plainRow, "trackCell_title").font.weight, 300)
            compare(findChild(plainRow, "trackCell_artist").font.weight, 400)
        }

        function test_ac37_2_selected_rows_have_amber_line() {
            for (const [item, name, shown] of [[currentItem, "currentMark", true], [otherItem, "currentMark", false],
                                               [selectedRow, "selectedMark", true], [plainRow, "selectedMark", false]]) {
                const mark = findChild(item, name)
                verify(mark !== null, name)
                compare(mark.visible, shown)
                compare(mark.width, 3)
                compare(mark.height, item.height)
                verify(Qt.colorEqual(mark.color, Theme.amber))
            }
            verify(Qt.colorEqual(amberTag.dotColor, Theme.amber))
        }
    }
}
