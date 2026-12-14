import QtQuick
import QtTest
import Auralis.Ui
import Auralis.Lyr

// 全螢幕視覺化開著時的版面（US-23，S-15「視覺化」，M-10 里程碑審查的修正）：中段被橫帶吃掉 64～160 後，
// 封面、曲名、「<藝人>　<專輯>」、橫帶的矩形互不重疊、都在頁面內（1080p 螢幕 150% 縮放＝邏輯 1280×720、
// 曲名兩行時也一樣）；視覺化關閉時封面大小和 v1.3 相同（視窗高的 54%，最大 720），1080p 開著時也不變。
Item {
    id: root
    width: 1600
    height: 900

    function find(item, name) {
        if (!item)
            return null
        if (item.objectName === name)
            return item
        const kids = item.children
        for (let i = 0; i < kids.length; ++i) {
            const found = find(kids[i], name)
            if (found)
                return found
        }
        return null
    }

    Binding {
        target: ThemeController
        property: "fullscreen"
        value: true
    }
    Binding {
        target: ThemeController
        property: "fullscreenTheme"
        value: page.fullscreenTheme
    }

    FullscreenPage {
        id: page
        anchors.fill: parent
    }

    TestCase {
        name: "FullscreenLayout"
        when: windowShown

        // v1.3 的封面邊長
        function v13Cover(height) {
            return Math.min(720, Math.round(height * 0.54))
        }
        function rect(name) {
            const item = root.find(page, name)
            verify(item, name)
            return item.mapToItem(page, 0, 0, item.width, item.height)
        }
        // 由上到下：上列、封面、曲名、藝人列、橫帶，彼此不重疊、都在頁面內
        function verifyStacked(label) {
            // 曲名換行後 Column 要到下一次 polish 才重排（Release 比 Debug 快，wait(0) 時常還沒排）
            verify(waitForPolish(root.find(page, "fsInfo")), label + "：中段還沒排好")
            const top = rect("fsTopBar")
            const cover = rect("fsCover")
            const title = rect("fsTitle")
            const artist = rect("fsArtistAlbum")
            const band = rect("fsVisualizer")
            verify(root.find(page, "fsArtistAlbum").visible, label + "：藝人列要顯示")
            verify(cover.y >= top.y + top.height, label + "：封面上緣 " + cover.y + " 頂到上列")
            verify(cover.y + cover.height <= title.y, label + "：封面和曲名重疊")
            verify(title.y + title.height <= artist.y, label + "：曲名和藝人列重疊")
            verify(artist.y + artist.height <= band.y,
                   label + "：藝人列下緣 " + (artist.y + artist.height) + " 壓到橫帶上緣 " + band.y)
            verify(band.y + band.height <= page.height, label + "：橫帶超出頁面")
            for (const r of [cover, title, artist]) {
                verify(r.x >= 0 && r.x + r.width <= page.width, label + "：超出頁面左右")
            }
        }
        function resize(width, height) {
            root.width = width
            root.height = height
            wait(0)
        }
        function grab(name) {
            let saved = false
            page.grabToImage(result => { saved = result.saveToFile(shotDir + "/" + name + ".png") })
            tryVerify(() => saved, 3000)
        }

        function init() {
            fakePlayback.reset(3, 0)
            fakePlayback.setOutput("WASAPI 獨占", [], "")
            Lyrics.setFullscreenTheme("dark")
            Visualizer.setMode("off")
            visualizerProbe.setSignal("ok")
            tryCompare(root.find(page, "fsArtistAlbum"), "text", "全螢幕藝人　全螢幕專輯", 5000)
            page.wake()
        }
        function cleanupTestCase() {
            Visualizer.setMode("off")
            visualizerProbe.setSignal("stopped")
            resize(1600, 900)
        }

        function test_a_off_keeps_v13_cover() {
            const cover = root.find(page, "fsCover")
            for (const size of [[1280, 720], [1600, 900], [1920, 1080], [3840, 2160]]) {
                resize(size[0], size[1])
                compare(cover.size, v13Cover(size[1]), "關閉 " + size[0] + "×" + size[1])
            }
            // 1080p 開著視覺化時封面也和 v1.3 相同（中段放得下就不縮）
            resize(1920, 1080)
            Visualizer.setMode("spectrum")
            compare(cover.size, v13Cover(1080))
            verifyStacked("1920×1080")
        }

        function test_b_visualizer_on_no_overlap() {
            Visualizer.setMode("spectrum")
            for (const size of [[1280, 720], [1600, 900], [1920, 1080], [3840, 2160], [1024, 640]]) {
                resize(size[0], size[1])
                verifyStacked(size[0] + "×" + size[1])
                if (size[0] >= 1280 && size[0] <= 1920) {
                    wait(500) // 等假監看的頻譜條升起
                    grab("fullscreen-layout-spectrum-dark-" + size[0])
                }
            }
            Visualizer.setMode("waveform")
            resize(1280, 720)
            verifyStacked("波形 1280×720")
            // 關掉後回到 v1.3
            Visualizer.setMode("off")
            compare(root.find(page, "fsCover").size, v13Cover(720))
        }

        // 最後一項：直接改曲名文字（斷開繫結），模擬兩行的長曲名
        function test_c_two_line_title() {
            const title = root.find(page, "fsTitle")
            // 長到任何字型都超過兩行（截斷後 lineCount 仍是 2）：CI 的中文後備字型較窄，原本的長度在 1920 寬只排一行
            title.text = "很長很長的曲名，長到要換行才放得下，而且還要再長一點才會變成兩行".repeat(3)
            Visualizer.setMode("spectrum")
            for (const size of [[1280, 720], [1600, 900], [1920, 1080]]) {
                resize(size[0], size[1])
                compare(title.lineCount, 2, size[0] + "×" + size[1] + " 曲名要是兩行")
                verifyStacked("兩行曲名 " + size[0] + "×" + size[1])
            }
            resize(1280, 720)
            grab("fullscreen-layout-spectrum-dark-twoline-1280")
        }
    }
}
