#pragma once

// 輸出監看的測試掛點：在 restart() 兩步之間插入讀取、直接問覆寫檢查、看讀者計數
// （跨執行緒的交錯在單元測試裡排不出來，改成逐步呼叫）。

#include "audio/output_monitor_impl.h"

namespace auralis::test {

struct OutputMonitorProbe {
    static void restartRange(core::OutputMonitorImpl& monitor, qint64 at) {
        monitor.restartRange(at);
    }
    static void restartGeneration(core::OutputMonitorImpl& monitor) { monitor.restartGeneration(); }
    static bool overwritten(const core::OutputMonitorImpl& monitor, qint64 start) {
        return monitor.overwritten(start);
    }
    static int readers(const core::OutputMonitorImpl& monitor) { return monitor.m_readers.load(); }
};

} // namespace auralis::test
