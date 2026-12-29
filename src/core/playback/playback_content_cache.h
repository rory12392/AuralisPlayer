#pragma once

#include <auralis/file_content.h>
#include <auralis/playback_snapshot.h>
#include <auralis/result.h>

#include <QString>

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace auralis::core {

/// 記憶體播放怎麼讀檔與配置記憶體（US-32）。預設實作用真的檔案系統；測試換成會停住、計數、
/// 記憶體不足的版本。執行緒：同時可能有兩條（開始播放與預讀），都不是 UI 執行緒。
class FileContentReader {
public:
    /// 檔案大小（位元組）與修改時間（FILETIME 的數值）：兩個都相同就當成內容沒變。
    struct Stamp {
        qint64 size = 0;
        qint64 modified = 0;
        friend bool operator==(const Stamp&, const Stamp&) = default;
    };
    /// 開著的檔案，從頭往後讀。
    class File {
    public:
        virtual ~File() = default;
        /// 目前的大小與修改時間；每次呼叫都重新查。
        virtual Result<Stamp> stamp() = 0;
        /// 最多讀 bytes 個位元組，回傳讀到幾個（0 是檔尾）。
        virtual Result<qint64> read(std::byte* dest, qint64 bytes) = 0;
    };

    virtual ~FileContentReader() = default;
    /// 只查大小與修改時間，不讀內容。
    virtual Result<Stamp> stat(const QString& path);
    /// 唯讀開檔；共用讀、寫、刪除，播放中使用者照常可以改名、搬移或刪除檔案。
    virtual Result<std::unique_ptr<File>> open(const QString& path);
    /// 目前可用的實體記憶體（位元組）；查不到時 0。不做 I/O，拿著快取的鎖時呼叫。
    virtual qint64 availableMemory();
    /// 配置不清零的記憶體；配置不到時丟 std::bad_alloc。
    virtual std::unique_ptr<std::byte[]> allocate(qint64 bytes);
};

/// 取得內容的結果：有 content，或沒有的原因。
struct ContentResult {
    std::shared_ptr<const FileContent> content;
    MemoryFallback reason = MemoryFallback::None;
    /// 檔案大小（日誌用）；不知道時 -1。
    qint64 size = -1;
    /// 使用者換首、停止或關程式而放棄：不要再照一般方式開檔。
    bool cancelled = false;
};

/// 要讀一個檔案時的條件。
struct ContentRequest {
    qint64 limitBytes = 0;
    /// 這個副檔名的音源工廠能從記憶體開（ISourceFactory::acceptsContent）。
    bool acceptsContent = false;
    /// 騰出位置時不要放掉的檔案（正在播的那首）；空的是沒有。
    QString keepPath;
    /// 每一塊之前與等別人讀的時候呼叫，在看 cancelled 之前：要做 I/O 才知道還要不要的在這裡查，
    /// 結果由 cancelled 回報。拿著快取的鎖時不呼叫。
    std::function<void()> recheck = [] {
    };
    /// 成立時在下一塊（4 MiB）之前放棄。拿著快取的鎖時也會呼叫：不做 I/O、不拿別的鎖。
    std::function<bool()> cancelled = [] {
        return false;
    };
};

/// 記憶體播放的檔案內容（US-32）：以正規化的路徑、大小與修改時間辨識，同一個整軌檔的 CUE 分軌、
/// 重複單曲、換輸出重開都用同一份。強參考最多 kMaxHeld 份，正在讀的也算在裡面；音源自己另外持有
/// 一份參考，所以放掉的內容要等用它的音源關閉才真的釋放。
///
/// 執行緒：每個方法都能在任何非即時執行緒呼叫，UI 執行緒只呼叫 discard()、close()、heldCount()。
/// 內部一把鎖，拿著時不讀檔、不呼叫音源工廠、不釋放內容，也不再拿別的鎖。
class PlaybackContentCache {
public:
    static constexpr int kMaxHeld = 2;
    static constexpr qint64 kBlockBytes = qint64{4} * 1024 * 1024;
    /// 讀完之後至少要留這麼多實體記憶體給系統。
    static constexpr qint64 kReservedMemory = qint64{1024} * 1024 * 1024;

    PlaybackContentCache();
    ~PlaybackContentCache();
    PlaybackContentCache(const PlaybackContentCache&) = delete;
    PlaybackContentCache& operator=(const PlaybackContentCache&) = delete;

    /// 換掉讀檔器；只能在還沒有任何人使用之前呼叫。
    void setReader(std::shared_ptr<FileContentReader> reader) { m_reader = std::move(reader); }

    /// 同一個檔案的路徑得到同一個鍵。大小寫照 Windows 比較檔名的規則（不分語系轉大寫、不用語言學
    /// 的對應）：轉小寫會把不同的檔名當成同一個（例：U+212A 與 K）。
    static QString keyOf(const QString& path);

    /// 取得整個檔案的內容，沒有就讀（會等）。別的執行緒正在讀同一個檔時等它讀完，不讀第二次；
    /// 有人在等的時候，讀的那一方被取消也會讀完。沒有內容時記下原因給 find()。
    /// 途中換下來的舊內容在回傳之前釋放，不在 UI 執行緒呼叫。
    ContentResult load(const QString& path, const ContentRequest& request);
    /// 只看有沒有，不等、不碰檔案系統：讀到一半的是 NotReady，load() 決定不讀的是當時的原因。
    ContentResult find(const QString& path);

    /// 不再持有大於 largerThan 個位元組的內容（預設是全部；exceptPath 那份除外），也忘掉之前決定
    /// 不讀的原因。真的釋放可能要一點時間，留給 collect()。
    void discard(const QString& exceptPath = {}, qint64 largerThan = -1);
    /// 釋放已經不要的內容。不在 UI 執行緒呼叫。
    void collect();
    /// 關程式：進行中與之後的 load() 都在下一塊之前放棄，不論有沒有人在等。
    void close();
    /// 持有與正在讀的份數（測試用）。
    int heldCount() const;
    /// 正在等別人讀完的有幾個（測試用）。
    int waitingCount() const;

private:
    struct Held {
        QString key;
        FileContentReader::Stamp stamp;
        std::shared_ptr<const FileContent> content;
        quint64 usedAt = 0;
    };
    /// 正在讀的一份。done 由讀的執行緒寫，其他欄位由 m_mutex 保護（waiters 也在鎖外讀）。
    struct Reading {
        QString key;
        qint64 size = 0;
        std::atomic<qint64> done{0};
        std::atomic<int> waiters{0};
        /// 通過了記憶體檢查：還沒讀到的部分要替它留著。
        bool admitted = false;
        bool finished = false;
        std::shared_ptr<const FileContent> content;
    };

    ContentResult refuseLocked(const QString& key, MemoryFallback reason, qint64 size);
    std::vector<Held>::iterator heldLocked(const QString& key);
    std::shared_ptr<Reading> readingLocked(const QString& key) const;
    /// load() 的內容；換下來的還在 m_discarded。
    ContentResult obtain(const QString& path, const ContentRequest& request);
    /// 等 reading 做完；不要了就提早回來。
    void waitLocked(std::unique_lock<std::mutex>& lock, Reading& reading,
                    const ContentRequest& request);
    /// 放掉最久沒用的，直到放得下再一份。
    void makeRoomLocked(const QString& keepKey);
    /// 扣掉別人還沒讀到的部分之後，放不放得下 reading；放得下就標記 admitted。
    bool admitLocked(Reading& reading);
    /// 讀整個檔案（不拿鎖）；失敗時是原因，放棄時是 cancelled。
    ContentResult readAll(const QString& path, const FileContentReader::Stamp& stamp,
                          Reading& reading, const std::function<bool()>& abandoned);

    std::shared_ptr<FileContentReader> m_reader;
    mutable std::mutex m_mutex;
    std::condition_variable m_changed;
    std::vector<Held> m_held;
    std::vector<std::shared_ptr<Reading>> m_reading;
    /// 不要了、等 collect() 釋放的。
    std::vector<std::shared_ptr<const FileContent>> m_discarded;
    quint64 m_clock = 0;
    /// 最近幾次決定不讀的檔案與原因（給 find() 說明為什麼沒有），舊的在前。
    struct Refusal {
        QString key;
        MemoryFallback reason = MemoryFallback::None;
        qint64 size = -1;
    };
    static constexpr size_t kMaxRefusals = 4;
    std::vector<Refusal> m_refusals;
    std::atomic<bool> m_closing{false};
};

} // namespace auralis::core
