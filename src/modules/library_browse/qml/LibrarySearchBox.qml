import QtQuick
import Auralis.Ui
import Auralis.Lib

// 工具列的搜尋框（畫面規格 S-02 工具列、S-07「搜尋」，AC-09-1）：以 UiRegistry 的工具列常駐項目登記，
// 每一頁都看得到。Ctrl+F 聚焦（SearchField）；輸入就切到音樂庫頁的「所有曲目」分頁並套用（LibrarySearch.text，
// 去抖在服務裡）；有字時底線 amber、右側等寬顯示查詢耗時（「12 ms」）。
// Esc（或清除鈕）清掉字串時，如果還在所有曲目分頁：從音樂庫別的分頁搜尋進來的回到那個分頁（T-200，S-21），
// 從音樂庫以外的頁面進來的回到那一頁（Navigator.back）。
Item {
    id: box

    // 開始搜尋前所在的分頁（在音樂庫頁時）或頁面（在音樂庫以外時）；從所有曲目分頁本身開始搜尋時都是空字串
    property string returnTab
    property string returnPage

    // 核心可能把寬度縮到工具列的一半（T-28 定稿），搜尋框跟著變窄
    readonly property int fieldWidth: Theme.panelWidth - Theme.space12
    implicitWidth: fieldWidth + Theme.space3 + elapsed.implicitWidth
    implicitHeight: Theme.headerHeight

    function onTracksTab() {
        return LibraryTabs.isLibraryPage(Navigator.currentPage) && LibraryTabs.tab === "tracks"
    }

    function apply(text) {
        // 清掉字串時 LibrarySearch 的通知會先把 returnTab、returnPage 清掉，所以先記下來
        const tab = box.returnTab
        const page = box.returnPage
        if (text.length > 0 && !box.onTracksTab()) {
            if (LibraryTabs.isLibraryPage(Navigator.currentPage)) {
                box.returnTab = LibraryTabs.tab
                LibraryTabs.tab = "tracks"
            } else {
                box.returnPage = Navigator.currentPage
                LibraryTabs.tab = "tracks"
                Navigator.open("library", { tab: "tracks" })
            }
        }
        LibrarySearch.text = text
        if (text.length === 0) {
            box.returnTab = ""
            box.returnPage = ""
            if (box.onTracksTab()) {
                if (tab.length > 0)
                    LibraryTabs.tab = tab
                else if (page.length > 0)
                    Navigator.back()
            }
        }
    }

    SearchField {
        id: field
        objectName: "librarySearchField"
        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(0, Math.min(box.fieldWidth, box.width - Theme.space3 - elapsed.implicitWidth))
        placeholderText: qsTr("搜尋曲名、藝人、專輯")
        onTextChanged: {
            if (text !== LibrarySearch.text)
                box.apply(text)
        }
    }

    // 從別處改了搜尋字串（例：「清除搜尋與篩選」、搜尋中切到別的分頁）時同步回搜尋框；
    // 被清掉時這次搜尋結束，不再回到搜尋前的分頁或頁面
    Connections {
        target: LibrarySearch
        function onCriteriaChanged() {
            if (LibrarySearch.text.length === 0) {
                box.returnTab = ""
                box.returnPage = ""
            }
            if (field.text !== LibrarySearch.text)
                field.text = LibrarySearch.text
        }
    }

    Text {
        id: elapsed
        objectName: "librarySearchElapsed"
        visible: field.text.length > 0 && LibrarySearch.elapsedMs >= 0
        anchors.left: field.right
        anchors.leftMargin: Theme.space3
        anchors.verticalCenter: parent.verticalCenter
        text: qsTr("%1 ms").arg(LibrarySearch.elapsedMs)
        font: Theme.monoSmall
        color: Theme.inkMuted
    }
}
