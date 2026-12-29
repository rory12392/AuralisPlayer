import QtQuick

// 設定頁的一個分區（畫面規格 S-16）：上方標題與 1px ink 線，內容由上往下排。
// sectionId 是開頁參數 section 用的名稱（例：Navigator.open("settings", {section: "library"})）。
Column {
    id: section

    property string title
    property string sectionId
    // 右欄「現在的狀態」的內容；沒有給的分區不顯示右欄（目前只用在核心的分區）
    property Component statusContent: null
    default property alias content: body.data

    spacing: Theme.space3

    Text {
        text: section.title
        font: Theme.heading
        color: Theme.ink
    }
    Rectangle {
        width: section.width
        height: Theme.hairline
        color: Theme.ink
    }
    Column {
        id: body
        width: section.width
        spacing: Theme.space3
    }
}
