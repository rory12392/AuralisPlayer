import QtQuick
import QtTest
import Auralis.Ui

// 播放引擎狀態的單例 SignalStatus（T-211，AC-37-4）：QML 取得到、列舉與欄位名稱可用；
// 沒有播放時數值是 -1（不知道）、六段都沒有格式。
TestCase {
    name: "SignalStatus"

    function test_stopped() {
        SignalStatus.addViewer()
        compare(SignalStatus.state, SignalStatus.Stopped)
        compare(SignalStatus.path.length, 6)
        compare(SignalStatus.path[SignalStatus.Output].valid, false)
        compare(SignalStatus.path[SignalStatus.Modulation].bypassed, true)
        compare(SignalStatus.bufferMs, -1)
        compare(SignalStatus.bufferHistoryMs.length, 0)
        compare(SignalStatus.underruns, -1)
        compare(SignalStatus.playedMs, -1)
        compare(SignalStatus.lowInterference.deferredJobs, -1)
        SignalStatus.removeViewer()
    }
}
