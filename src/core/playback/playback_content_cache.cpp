#include "playback/playback_content_cache.h"

#include "platform/content_path_check.h"

#include <algorithm>
#include <chrono>
#include <new>
#include <utility>

#include <windows.h>

namespace auralis::core {

namespace {

/// 等別人讀完時，多久看一次自己還要不要。
constexpr auto kCancelCheck = std::chrono::milliseconds(5);

/// 給 CreateFileW 的路徑，超過 260 字元也開得了。
std::wstring nativeLongPath(const QString& path) {
    if (path.startsWith(QStringLiteral(R"(\\?\)")) || path.startsWith(QStringLiteral(R"(\\.\)"))) {
        return path.toStdWString();
    }
    const QString full = fullPathName(path);
    if (full.startsWith(QStringLiteral(R"(\\)"))) {
        return (QStringLiteral(R"(\\?\UNC\)") + full.mid(2)).toStdWString();
    }
    return (QStringLiteral(R"(\\?\)") + full).toStdWString();
}

Error lastError(const char* call) {
    return hresultError(HRESULT_FROM_WIN32(GetLastError()), call);
}

class WindowsFile final : public FileContentReader::File {
public:
    /// access 是 0 時只查屬性。
    static Result<std::unique_ptr<WindowsFile>> open(const QString& path, DWORD access) {
        const HANDLE handle =
            CreateFileW(nativeLongPath(path).c_str(), access,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            return lastError("CreateFileW");
        }
        return std::unique_ptr<WindowsFile>(new WindowsFile(handle));
    }
    ~WindowsFile() override { CloseHandle(m_handle); }

    Result<FileContentReader::Stamp> stamp() override {
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(m_handle, &info)) {
            return lastError("GetFileInformationByHandle");
        }
        const auto join = [](DWORD high, DWORD low) {
            return static_cast<qint64>((static_cast<quint64>(high) << 32) | low);
        };
        return FileContentReader::Stamp{
            join(info.nFileSizeHigh, info.nFileSizeLow),
            join(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime)};
    }
    Result<qint64> read(std::byte* dest, qint64 bytes) override {
        DWORD got = 0;
        if (!ReadFile(m_handle, dest, static_cast<DWORD>(bytes), &got, nullptr)) {
            return lastError("ReadFile");
        }
        return static_cast<qint64>(got);
    }

private:
    explicit WindowsFile(HANDLE handle) : m_handle(handle) {}
    HANDLE m_handle;
};

} // namespace

// ---- 讀檔 ----

Result<FileContentReader::Stamp> FileContentReader::stat(const QString& path) {
    auto file = WindowsFile::open(path, FILE_READ_ATTRIBUTES);
    if (!file) {
        return file.error();
    }
    return file.value()->stamp();
}

Result<std::unique_ptr<FileContentReader::File>> FileContentReader::open(const QString& path) {
    auto file = WindowsFile::open(path, GENERIC_READ);
    if (!file) {
        return file.error();
    }
    return std::unique_ptr<File>(std::move(file).value());
}

qint64 FileContentReader::availableMemory() {
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    return GlobalMemoryStatusEx(&status) ? static_cast<qint64>(status.ullAvailPhys) : 0;
}

std::unique_ptr<std::byte[]> FileContentReader::allocate(qint64 bytes) {
    return std::make_unique_for_overwrite<std::byte[]>(static_cast<size_t>(bytes));
}

// ---- 快取 ----

PlaybackContentCache::PlaybackContentCache() : m_reader(std::make_shared<FileContentReader>()) {}

PlaybackContentCache::~PlaybackContentCache() = default;

QString PlaybackContentCache::keyOf(const QString& path) {
    const QString full = fullPathName(path);
    const QString& name = full.isEmpty() ? path : full;
    const int length = static_cast<int>(name.size());
    QString key(name.size(), Qt::Uninitialized);
    const int mapped = LCMapStringEx(
        LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, reinterpret_cast<const wchar_t*>(name.utf16()),
        length, reinterpret_cast<wchar_t*>(key.data()), length, nullptr, nullptr, 0);
    // 轉不了（空字串）時照原樣：頂多同一個檔多讀一次，不會拿錯內容
    return mapped == length ? key : name;
}

std::vector<PlaybackContentCache::Held>::iterator
PlaybackContentCache::heldLocked(const QString& key) {
    return std::find_if(m_held.begin(), m_held.end(),
                        [&](const Held& held) { return held.key == key; });
}

std::shared_ptr<PlaybackContentCache::Reading>
PlaybackContentCache::readingLocked(const QString& key) const {
    const auto it = std::find_if(m_reading.begin(), m_reading.end(),
                                 [&](const auto& reading) { return reading->key == key; });
    return it == m_reading.end() ? nullptr : *it;
}

ContentResult PlaybackContentCache::refuseLocked(const QString& key, MemoryFallback reason,
                                                 qint64 size) {
    std::erase_if(m_refusals, [&](const Refusal& refusal) { return refusal.key == key; });
    if (m_refusals.size() >= kMaxRefusals) {
        m_refusals.erase(m_refusals.begin());
    }
    m_refusals.push_back({key, reason, size});
    return {.reason = reason, .size = size};
}

void PlaybackContentCache::waitLocked(std::unique_lock<std::mutex>& lock, Reading& reading,
                                      const ContentRequest& request) {
    ++reading.waiters;
    while (!reading.finished && !m_closing.load() && !request.cancelled()) {
        m_changed.wait_for(lock, kCancelCheck);
        lock.unlock();
        request.recheck();
        lock.lock();
    }
    --reading.waiters;
}

void PlaybackContentCache::makeRoomLocked(const QString& keepKey) {
    // 正在讀的（含自己）加上持有的最多 kMaxHeld 份；要留的那份最後才放
    while (!m_held.empty() && m_held.size() + m_reading.size() > size_t{kMaxHeld}) {
        const auto oldest =
            std::min_element(m_held.begin(), m_held.end(), [&](const Held& a, const Held& b) {
                return std::pair(a.key == keepKey, a.usedAt) <
                       std::pair(b.key == keepKey, b.usedAt);
            });
        m_discarded.push_back(std::move(oldest->content));
        m_held.erase(oldest);
    }
}

bool PlaybackContentCache::admitLocked(Reading& reading) {
    qint64 available = m_reader->availableMemory();
    for (const auto& other : m_reading) {
        if (other->admitted) {
            available -= other->size - other->done.load();
        }
    }
    reading.admitted = available - kReservedMemory >= reading.size;
    return reading.admitted;
}

ContentResult PlaybackContentCache::readAll(const QString& path,
                                            const FileContentReader::Stamp& stamp, Reading& reading,
                                            const std::function<bool()>& abandoned) {
    const ContentResult failed{.reason = MemoryFallback::ReadFailed, .size = stamp.size};
    try {
        auto opened = m_reader->open(path);
        if (!opened) {
            return failed;
        }
        const auto file = std::move(opened).value();
        // 讀之前、讀完之後都和一開始查到的相同，才確定整份是同一個版本
        const auto unchanged = [&] {
            const auto now = file->stamp();
            return now && now.value() == stamp;
        };
        if (!unchanged()) {
            return failed;
        }
        auto data = m_reader->allocate(stamp.size);
        for (qint64 at = 0; at < stamp.size;) {
            if (abandoned()) {
                return {.cancelled = true};
            }
            const auto got =
                file->read(data.get() + at, std::min<qint64>(stamp.size - at, kBlockBytes));
            if (!got || got.value() <= 0) {
                return failed;
            }
            at += got.value();
            reading.done = at;
        }
        if (!unchanged()) {
            return failed;
        }
        return {.content = std::make_shared<const FileContent>(std::move(data), stamp.size),
                .size = stamp.size};
    } catch (const std::bad_alloc&) {
        return {.reason = MemoryFallback::LowMemory, .size = stamp.size};
    }
}

ContentResult PlaybackContentCache::load(const QString& path, const ContentRequest& request) {
    ContentResult result = obtain(path, request);
    collect(); // 不論怎麼回來，換下來的都不留著
    return result;
}

ContentResult PlaybackContentCache::obtain(const QString& path, const ContentRequest& request) {
    const QString key = keyOf(path);
    const auto cancelled = [&] {
        return m_closing.load() || request.cancelled();
    };
    if (!request.acceptsContent) {
        const std::lock_guard lock(m_mutex);
        return refuseLocked(key, MemoryFallback::Unsupported, -1);
    }
    const auto stamp = m_reader->stat(path);
    const auto reading = std::make_shared<Reading>();
    // 比 lock 早宣告：可能是內容的最後一個參考，要等放開鎖才釋放
    std::shared_ptr<Reading> busy;
    std::unique_lock lock(m_mutex);
    for (;;) {
        if (cancelled()) {
            return {.cancelled = true};
        }
        const auto held = heldLocked(key);
        if (held != m_held.end()) {
            // 查不到檔案（播放中被改名、刪除、拔掉硬碟）時，手上的那份仍然能播
            if (!stamp || held->stamp == stamp.value()) {
                held->usedAt = ++m_clock;
                return {.content = held->content, .size = held->content->size()};
            }
            m_discarded.push_back(std::move(held->content));
            m_held.erase(held);
        }
        busy = readingLocked(key);
        if (!busy) {
            break;
        }
        waitLocked(lock, *busy, request);
        if (cancelled()) {
            return {.cancelled = true};
        }
        if (busy->content) {
            return {.content = busy->content, .size = busy->size};
        }
        // 對方放棄或失敗（沒有內容）：換自己讀
    }
    if (!stamp) {
        return refuseLocked(key, MemoryFallback::ReadFailed, -1);
    }
    reading->key = key;
    reading->size = stamp.value().size;
    if (reading->size > request.limitBytes) {
        return refuseLocked(key, MemoryFallback::TooLarge, reading->size);
    }
    m_reading.push_back(reading);
    makeRoomLocked(request.keepPath.isEmpty() ? QString() : keyOf(request.keepPath));
    lock.unlock();
    collect(); // 舊的真的放掉之後才看記憶體夠不夠
    lock.lock();
    ContentResult result{.reason = MemoryFallback::LowMemory, .size = reading->size};
    // 有人在等同一份時照樣讀完，不讓它從頭再讀
    const auto abandoned = [&] {
        return m_closing.load() || (request.cancelled() && reading->waiters.load() == 0);
    };
    if (admitLocked(*reading)) {
        lock.unlock();
        result = readAll(path, stamp.value(), *reading, [&] {
            request.recheck();
            return abandoned();
        });
        lock.lock();
    }
    std::erase(m_reading, reading);
    reading->finished = true;
    m_changed.notify_all();
    if (result.cancelled || abandoned()) {
        lock.unlock(); // 可能已經整份讀完：result 是唯一的參考，放開鎖才釋放
        return {.cancelled = true};
    }
    if (!result.content) {
        return refuseLocked(key, result.reason, result.size);
    }
    reading->content = result.content;
    m_held.push_back({key, stamp.value(), result.content, ++m_clock});
    return result;
}

ContentResult PlaybackContentCache::find(const QString& path) {
    const QString key = keyOf(path);
    const std::lock_guard lock(m_mutex);
    const auto held = heldLocked(key);
    if (held != m_held.end()) {
        held->usedAt = ++m_clock;
        return {.content = held->content, .size = held->content->size()};
    }
    if (!readingLocked(key)) {
        for (const Refusal& refusal : m_refusals) {
            if (refusal.key == key) {
                return {.reason = refusal.reason, .size = refusal.size};
            }
        }
    }
    return {.reason = MemoryFallback::NotReady};
}

void PlaybackContentCache::discard(const QString& exceptPath, qint64 largerThan) {
    const QString keep = exceptPath.isEmpty() ? QString() : keyOf(exceptPath);
    const auto doomed = [&](const Held& held) {
        return held.key != keep && held.content->size() > largerThan;
    };
    const std::lock_guard lock(m_mutex);
    for (const Held& held : m_held) {
        if (doomed(held)) {
            m_discarded.push_back(held.content);
        }
    }
    std::erase_if(m_held, doomed);
    m_refusals.clear();
}

void PlaybackContentCache::collect() {
    std::vector<std::shared_ptr<const FileContent>> doomed;
    const std::lock_guard lock(m_mutex);
    doomed.swap(m_discarded);
}

void PlaybackContentCache::close() {
    m_closing = true;
}

int PlaybackContentCache::heldCount() const {
    const std::lock_guard lock(m_mutex);
    return static_cast<int>(m_held.size() + m_reading.size());
}

int PlaybackContentCache::waitingCount() const {
    const std::lock_guard lock(m_mutex);
    int waiting = 0;
    for (const auto& reading : m_reading) {
        waiting += reading->waiters.load();
    }
    return waiting;
}

} // namespace auralis::core
