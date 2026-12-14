#pragma once

#include <QtGlobal>

#include <vector>

namespace auralis {

/// OutputMonitor::read() 讀到的一段的說明（樣本本身放在呼叫端給的向量裡）。
struct OutputMonitorBlock {
    enum class State {
        /// 讀到了：samples 是剛送進裝置、正在聽到的那一段 PCM。
        Ok,
        /// 沒有在播（停止；暫停也會關裝置，所以暫停時也是這個，畫面依播放狀態停住）。
        Stopped,
        /// 在播 PCM，但這一格讀不到（剛開始播、剛跳轉、換格式中、剛登記讀者、讀太慢被覆寫）：
        /// 只少一格畫面，下一格再讀。
        Unavailable,
        /// DoP、原生 DSD 直通：送到裝置的是 DSD 位元流，沒有 PCM 可以給（AC-23-4）。
        DsdPassthrough,
        /// 取樣率轉換器把 PCM 調變成 DSD 後送出：同樣沒有 PCM 可以給。
        ConverterDsd,
    };
    State state = State::Stopped;
    /// 播放世代：開始播放、跳轉、換格式、停止時改變；改變時之前讀到的資料和位置都不再接續
    /// （分析的歷史要清掉）。同格式無縫接續的下一首不改變（位置繼續往前）。
    quint64 generation = 0;
    /// samples 第一框的位置：這次開裝置以來送進裝置的輸出框計數（和播放位置同一個來源；
    /// 經取樣率轉換器時是轉換後的框，轉換器的延遲已經在送出的資料裡）。最後一框之後就是現在。
    qint64 frame = 0;
    /// 讀到的框數（state 是 Ok 時大於 0）。
    qint64 frames = 0;
    /// 這段的取樣率與聲道數（送到裝置的格式；升頻時是升頻後的取樣率）。state 是 Ok 時才有。
    quint32 sampleRate = 0;
    quint16 channels = 0;
};

/// 輸出監看（US-23）：讀「目前聽到的位置」之前的一段 PCM，給視覺化用。資料是音量之後、
/// 送進輸出緩衝的副本（處理器、升頻、DSD 轉 PCM 都已作用），讀取不影響輸出（位元完美不變）。
/// 由 ModuleHost::outputMonitor() 取得：每個模組一份入口（轉給核心擁有的監看），活到這個模組的
/// 物件解構之後；模組 stop() 之後不要再呼叫。
/// 執行緒：都在 UI 執行緒（或任何一條非即時執行緒）呼叫；read() 不等待，讀不到就回報讀不到。
class OutputMonitor {
public:
    virtual ~OutputMonitor() = default;

    /// 開始讀之前登記、不讀時取消（例：視覺化關閉、模組 stop()），每次 addReader() 對一次
    /// removeReader()。沒有任何讀者時核心不複製資料；登記後從下一個解碼區塊起複製，要等它送進
    /// 裝置才讀得到（解碼超前約 0.5 秒，這段時間 read() 回報 Unavailable）。
    /// 模組 stop() 之後或 start() 丟例外時，核心收回這個模組還沒取消的讀者；removeReader()
    /// 只取消這個模組自己登記過的。
    virtual void addReader() noexcept = 0;
    virtual void removeReader() noexcept = 0;

    /// 讀最近送進裝置的最多 frames 框（交錯 float，-1.0–1.0）到 samples（大小改成
    /// frames × channels）。最多讀 0.5 秒，多的不讀。state 不是 Ok 時 samples 是空的。
    virtual OutputMonitorBlock read(qint64 frames, std::vector<float>& samples) = 0;
};

} // namespace auralis
