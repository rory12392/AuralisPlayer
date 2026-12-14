#pragma once

#include <auralis/audio_format.h>
#include <auralis/output_monitor.h>

#include <atomic>
#include <cstddef>
#include <limits>
#include <mutex>
#include <vector>

namespace auralis::test {
struct OutputMonitorProbe;
} // namespace auralis::test

namespace auralis::core {

/// 輸出監看的實作（US-23）：播放引擎擁有一個。寫入端是解碼執行緒（PlaybackEngine::writeToRing，
/// 音量之後、寫進環形緩衝的同時），讀取端是 UI 執行緒。即時音訊執行緒不參與。
///
/// 樣本依「這次開裝置以來寫進環形緩衝的第幾框」放進固定大小的環（開裝置時配置，寫入時不配置、
/// 不加鎖）。讀取時以送進裝置的框數（PlaybackEngine 的 renderedFrames，和播放位置同一個來源）為
/// 結尾往前讀：讀到的永遠是已經送進裝置的資料，重做收回、跳轉丟掉的資料都在它之後，不會讀到。
/// 寫入端最多比讀取的結尾超前一個環形緩衝，環的容量是「環形緩衝＋最長的讀取＋餘裕」。
/// 讀寫照 seqlock 的順序：寫入端 memcpy 前公告寫到哪裡（m_reserved＋release fence），讀取端
/// 抄完下 acquire fence 再檢查世代、有效起點與公告，被覆寫或中途換了世代就回報讀不到。
/// 真的被蓋到的那一刻依標準仍是非原子資料的同時讀寫（資料不改成原子，成本不划算），靠這個
/// 檢查把那一格丟掉。
///
/// configure()／stop() 會重新配置，和 read() 用同一把鎖；read() 只 try_lock（不等待），
/// 寫入端的 write()、restart()、rewind() 不碰這把鎖。
class OutputMonitorImpl final : public OutputMonitor {
public:
    /// 送到裝置的是什麼（開裝置時依路徑決定）。
    enum class Kind { Stopped, Pcm, DsdPassthrough, ConverterDsd };

    /// rendered：引擎的「這次開裝置以來送進裝置的框數」（引擎擁有，活得比這裡久）。
    explicit OutputMonitorImpl(const std::atomic<qint64>& rendered) : m_rendered(rendered) {}

    void addReader() noexcept override;
    void removeReader() noexcept override;
    OutputMonitorBlock read(qint64 frames, std::vector<float>& samples) override;

    // ---- 引擎呼叫（非即時執行緒） ----

    /// 開好裝置、環形緩衝配好之後（play() 的呼叫端或換格式的解碼執行緒）：換世代、配置環。
    /// ringFrames 是環形緩衝能放的輸出框數（寫入端最多超前這麼多）。之後寫入從第 0 框算起。
    void configure(Kind kind, const AudioFormat& format, qint64 ringFrames);
    /// 停止播放：換世代、釋放環，之後 read() 回報 Stopped。
    void stop();
    /// 解碼執行緒：at 是這段第一框在環形緩衝的寫入序號（引擎的 m_writtenFrames）。
    /// 沒有讀者或不是 PCM 時不複製；不配置、不加鎖。
    void write(const std::byte* data, qint64 frames, qint64 at) noexcept;
    /// 跳轉後重新對齊（解碼執行緒）：之後從 at 寫起，換世代。
    void restart(qint64 at) noexcept;
    /// 重做收回尾端之後（解碼執行緒）：寫入序號退回 at，之後的資料會重寫。
    void rewind(qint64 at) noexcept;

    /// 測試用：累計複製了幾框（沒有讀者時不增加）。
    qint64 copiedFrames() const noexcept { return m_copied.load(std::memory_order_relaxed); }

private:
    /// 測試在 restart() 兩步之間插入讀取、直接問覆寫檢查、看讀者計數。
    friend struct auralis::test::OutputMonitorProbe;

    static constexpr qint64 kInvalid = std::numeric_limits<qint64>::max();

    /// restart() 的兩步：先改有效範圍，再換世代（release）。讀到新世代的人一定看得到新範圍。
    void restartRange(qint64 at) noexcept;
    void restartGeneration() noexcept;
    /// 抄完 [start, …) 之後：寫入端有沒有開始寫會蓋到 start 那一槽的資料。
    bool overwritten(qint64 start) const noexcept;

    const std::atomic<qint64>& m_rendered;
    std::atomic<int> m_readers{0};
    std::atomic<quint64> m_generation{0};
    /// 這個世代裡從哪一框起有資料（沒有在複製時是 kInvalid）。
    std::atomic<qint64> m_validFrom{kInvalid};
    /// 已經寫好的框到哪裡為止（不含）。
    std::atomic<qint64> m_written{0};
    std::atomic<qint64> m_copied{0};
    /// 寫入端在 memcpy 之前公告：寫到（或正要寫到）哪一框（不含）。configure() 歸零，之後只增不減
    /// （跳轉、重做都不縮）。讀取端用它判斷覆寫。
    std::atomic<qint64> m_reserved{0};

    /// 以下由 configure()／stop() 在 m_configMutex 內改。寫入端只在同一條執行緒的 configure
    /// 之後讀；read() 在鎖內讀。
    std::mutex m_configMutex;
    Kind m_kind = Kind::Stopped;
    AudioFormat m_format;
    int m_frameBytes = 0;
    qint64 m_ringFrames = 0;
    qint64 m_capacity = 0;
    qint64 m_maxRead = 0;
    std::vector<std::byte> m_data;
    /// 只有寫入端碰：目前有沒有在複製（讀者從 0 變多時從下一段起算有效）。
    bool m_copying = false;
    /// 只有 read() 在鎖內用：先把位元組抄出來，檢查沒被覆寫才換成 float。
    std::vector<std::byte> m_scratch;
    std::vector<double> m_scratchDouble;
};

} // namespace auralis::core
