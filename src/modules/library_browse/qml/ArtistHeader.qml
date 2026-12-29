import QtQuick
import Auralis.Ui
import Auralis.Lib

// 選了某位藝人時藝人頁右邊的頁首（畫面規格 S-05，T-236）：名稱（textHeading）、
// 等寬「<n> 張專輯　<n> 首　<總長>」、「播放」（solid）與「加到佇列最後」，下面一條 1px ink 線接專輯。
// 「全部藝人」是整個列表，沒有頁首。
Item {
    id: header
    objectName: "artistHeader"

    implicitHeight: info.implicitHeight + 2 * Theme.space4 + Theme.hairline

    Column {
        id: info
        anchors { left: parent.left; leftMargin: Theme.space6; right: actions.left; rightMargin: Theme.space4
                  top: parent.top; topMargin: Theme.space4 }
        spacing: Theme.space2

        Text {
            objectName: "artistTitle"
            width: parent.width
            text: LibraryArtists.selectedArtist.length > 0 ? LibraryArtists.selectedArtist : qsTr("未知藝人")
            font: Theme.heading
            color: Theme.ink
            elide: Text.ElideRight
            Accessible.role: Accessible.Heading
            Accessible.name: text
        }
        Text {
            objectName: "artistSummary"
            width: parent.width
            text: LibraryArtists.summaryText
            font: Theme.monoSmall
            color: Theme.inkMuted
            elide: Text.ElideRight
        }
    }

    Row {
        id: actions
        anchors { right: parent.right; rightMargin: Theme.space6; verticalCenter: info.verticalCenter }
        spacing: Theme.space2

        Button {
            objectName: "artistPlay"
            variant: "solid"
            text: qsTr("播放")
            enabled: LibraryArtists.trackCount > 0
            onClicked: LibraryArtists.playAll()
        }
        Button {
            objectName: "artistEnqueue"
            text: qsTr("加到佇列最後")
            enabled: LibraryArtists.trackCount > 0
            onClicked: LibraryArtists.enqueueAll()
        }
    }

    Rectangle {
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: Theme.hairline
        color: Theme.ink
    }
}
