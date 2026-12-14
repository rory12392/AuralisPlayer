import QtQuick
import Auralis.Ui
import Auralis.Lib

// 音樂庫分頁列（畫面規格 S-21，T-200，AC-10-7）：工具列之下、篩選列之上，高 filterBarHeight，
// 上下各一條 line（上面那條由工具列的底線充當）；左邊距 space6 的 SegmentedControl「專輯」「藝人」「資料夾」「所有曲目」（不顯示數量）。
// 選取跟著 current（音樂庫頁是 LibraryTabs.tab，專輯詳細頁固定是 albums）；選了之後發出 chosen(分頁)，
// 由頁面決定怎麼切（音樂庫頁換分頁、專輯詳細頁返回或開音樂庫）。
Rectangle {
    id: bar
    objectName: "libraryTabBar"

    property string current: LibraryTabs.tab
    signal chosen(string tab)

    implicitHeight: Theme.filterBarHeight
    color: Theme.bg

    // 上方那條 line 是主視窗工具列的底線（緊貼在分頁列上面），這裡再畫一條會變成兩倍粗，只畫下方的

    SegmentedControl {
        id: segments
        objectName: "libraryTabs"
        anchors.left: parent.left
        anchors.leftMargin: Theme.space6
        anchors.verticalCenter: parent.verticalCenter
        label: qsTr("音樂庫")
        model: [{ text: qsTr("專輯") }, { text: qsTr("藝人") }, { text: qsTr("資料夾") }, { text: qsTr("所有曲目") }]
        onActivated: index => bar.chosen(LibraryTabs.tabs[index])
    }
    // 選了一格時 SegmentedControl 自己改 currentIndex（拿掉原本的繫結），
    // 用 Binding 讓 Ctrl+Tab、搜尋切換分頁之後照樣跟著 current
    Binding {
        target: segments
        property: "currentIndex"
        value: Math.max(0, LibraryTabs.tabs.indexOf(bar.current))
    }

    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: Theme.hairline
        color: Theme.line
    }
}
