// 記憶體播放（US-32）測試共用的零件：一顆可以整個停住的假硬碟、計數的讀檔器，與能從記憶體開的
// 音源工廠。只給測試的 .cpp include。
#pragma once

#include "output_fixture.h"

#include "../audio/stall_source.h"
#include "playback/playback_content_cache.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>

using auralis::FileContent;
using auralis::LowInterferenceStatus;
using auralis::MemoryFallback;
using auralis::PlaybackSnapshot;
using auralis::core::ContentRequest;
using auralis::core::FileContentReader;
using auralis::core::PlaybackContentCache;
using auralis::test::Gate;
using auralis::test::waitUntil;
using Item = LowInterferenceStatus::Item;
using RepeatMode = PlaybackService::RepeatMode;

namespace {

constexpr qint64 kMiB = 1024 * 1024;
constexpr qint64 kGiB = 1024 * kMiB;

/// 假硬碟：路徑對內容。stalled 時所有碰到硬碟的動作都停在那裡（最多 10 秒，測試不會卡死）。
class FakeDisk {
public:
    struct File {
        QByteArray bytes;
        qint64 modified = 1;
    };
    void put(const QString& path, QByteArray bytes, qint64 modified = 1) {
        const std::lock_guard lock(m_mutex);
        m_files[path] = {std::move(bytes), modified};
    }
    void remove(const QString& path) {
        const std::lock_guard lock(m_mutex);
        m_files.erase(path);
    }
    std::optional<File> get(const QString& path) const {
        const std::lock_guard lock(m_mutex);
        const auto it = m_files.find(path);
        return it == m_files.end() ? std::nullopt : std::optional(it->second);
    }
    void touch() const {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (stalled.load() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    std::atomic<bool> stalled{false};

private:
    mutable std::mutex m_mutex;
    std::map<QString, File> m_files;
};

/// 計數的讀檔器；可以讓某一個檔停在第幾個位元組、讀到一半失敗、配置不到記憶體。
class FakeReader final : public FileContentReader {
public:
    explicit FakeReader(std::shared_ptr<FakeDisk> disk) : m_disk(std::move(disk)) {}

    auralis::Result<Stamp> stat(const QString& path) override {
        ++stats;
        if (onStat) {
            onStat(path);
        }
        m_disk->touch();
        return stampOf(path);
    }
    auralis::Result<std::unique_ptr<File>> open(const QString& path) override {
        {
            const std::lock_guard lock(m_mutex);
            ++m_opens[path];
        }
        if (onOpen) {
            onOpen();
        }
        m_disk->touch();
        if (failOpen.contains(path) || !m_disk->get(path)) {
            return auralis::Error{QStringLiteral("開不了"), 0, QStringLiteral("open")};
        }
        return std::unique_ptr<File>(std::make_unique<Handle>(*this, path));
    }
    qint64 availableMemory() override { return available.load(); }
    std::unique_ptr<std::byte[]> allocate(qint64 bytes) override {
        if (failAllocate.load()) {
            throw std::bad_alloc();
        }
        return FileContentReader::allocate(bytes);
    }
    int opens(const QString& path) const {
        const std::lock_guard lock(m_mutex);
        const auto it = m_opens.find(path);
        return it == m_opens.end() ? 0 : it->second;
    }
    int opens(const TrackRef& track) const { return opens(track.path); }

    std::atomic<int> stats{0};
    std::atomic<int> reads{0};
    std::atomic<int> openHandles{0};
    std::atomic<qint64> available{64 * kGiB};
    std::atomic<bool> failAllocate{false};
    // 以下在有人讀之前設定
    std::set<QString> failOpen;
    /// 讀到 failReadAt 之後失敗。
    QString failRead;
    qint64 failReadAt = 0;
    /// 讀到 gateAt 時停在 gate。
    QString gated;
    qint64 gateAt = 0;
    Gate gate;
    std::function<void()> onOpen;
    std::function<void(const QString&)> onStat;

private:
    class Handle final : public File {
    public:
        Handle(FakeReader& reader, QString path) : m_reader(reader), m_path(std::move(path)) {
            ++m_reader.openHandles;
        }
        ~Handle() override { --m_reader.openHandles; }
        auralis::Result<Stamp> stamp() override { return m_reader.stampOf(m_path); }
        auralis::Result<qint64> read(std::byte* dest, qint64 bytes) override {
            ++m_reader.reads;
            m_reader.m_disk->touch();
            if (m_path == m_reader.gated && m_at >= m_reader.gateAt) {
                m_reader.gate.pass();
            }
            if (m_path == m_reader.failRead && m_at >= m_reader.failReadAt) {
                return auralis::Error{QStringLiteral("讀不到"), 0, QStringLiteral("read")};
            }
            const auto file = m_reader.m_disk->get(m_path);
            const qint64 left = file ? file->bytes.size() - m_at : 0;
            const qint64 count = std::clamp<qint64>(left, 0, bytes);
            if (count > 0) {
                std::memcpy(dest, file->bytes.constData() + m_at, static_cast<size_t>(count));
            }
            m_at += count;
            return count;
        }

    private:
        FakeReader& m_reader;
        QString m_path;
        qint64 m_at = 0;
    };

    auralis::Result<Stamp> stampOf(const QString& path) const {
        const auto file = m_disk->get(path);
        if (!file) {
            return auralis::Error{QStringLiteral("找不到檔案"), 0, QStringLiteral("stat")};
        }
        return Stamp{file->bytes.size(), file->modified};
    }

    std::shared_ptr<FakeDisk> m_disk;
    mutable std::mutex m_mutex;
    std::map<QString, int> m_opens;
};

/// 內容就是 CD 格式的樣本。fromFile 時每次讀、跳轉都碰假硬碟，和一般方式開檔相同。
class RawSource final : public auralis::IAudioSource {
public:
    RawSource(std::shared_ptr<FakeDisk> disk, QByteArray bytes)
        : m_disk(std::move(disk)), m_inner(cd(), std::move(bytes)) {}
    explicit RawSource(std::shared_ptr<const FileContent> content)
        : m_content(std::move(content)),
          m_inner(cd(), QByteArray::fromRawData(reinterpret_cast<const char*>(m_content->data()),
                                                static_cast<qsizetype>(m_content->size()))) {}
    AudioFormat format() const override { return m_inner.format(); }
    qint64 lengthFrames() const override { return m_inner.lengthFrames(); }
    auralis::Result<qint64> read(std::byte* dest, qint64 maxFrames) override {
        touch();
        return m_inner.read(dest, maxFrames);
    }
    auralis::Result<qint64> seek(qint64 frame) override {
        touch();
        return m_inner.seek(frame);
    }

private:
    void touch() const {
        if (m_disk) {
            m_disk->touch();
        }
    }
    std::shared_ptr<FakeDisk> m_disk;
    std::shared_ptr<const FileContent> m_content;
    MemorySource m_inner;
};

/// 副檔名 .raw 能從記憶體開，.old 不能（沒有實作 openContent 的第三方工廠）。
class RawFactory final : public auralis::ISourceFactory {
public:
    RawFactory(std::shared_ptr<FakeDisk> disk, bool accepts, QString extension = {})
        : m_disk(std::move(disk)), m_accepts(accepts), m_extension(std::move(extension)) {
        if (m_extension.isEmpty()) {
            m_extension = accepts ? QStringLiteral("raw") : QStringLiteral("old");
        }
    }
    QString name() const override { return QStringLiteral("樣本檔"); }
    QStringList extensions() const override { return {m_extension}; }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>> open(const QString& path) override {
        {
            const std::lock_guard lock(m_mutex);
            ++m_opens[path];
        }
        m_disk->touch();
        const auto file = m_disk->get(path);
        if (!file) {
            return auralis::Error{QStringLiteral("找不到檔案"), 0, QStringLiteral("open")};
        }
        return std::unique_ptr<auralis::IAudioSource>(
            std::make_unique<RawSource>(m_disk, file->bytes));
    }
    bool acceptsContent() const override { return m_accepts; }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>>
    openContent(const QString& path, std::shared_ptr<const FileContent> content) override {
        const std::lock_guard lock(m_mutex);
        ++m_contentOpens[path];
        m_contents.push_back(content);
        return std::unique_ptr<auralis::IAudioSource>(
            std::make_unique<RawSource>(std::move(content)));
    }
    /// 照一般方式開檔的次數、從記憶體開的次數。
    int opens(const TrackRef& track) const { return countOf(m_opens, track); }
    int contentOpens(const TrackRef& track) const { return countOf(m_contentOpens, track); }
    /// 交出過的內容還有幾份沒釋放。
    int aliveContents() const {
        const std::lock_guard lock(m_mutex);
        std::set<const FileContent*> alive;
        for (const auto& weak : m_contents) {
            if (const auto content = weak.lock()) {
                alive.insert(content.get());
            }
        }
        return static_cast<int>(alive.size());
    }

private:
    int countOf(const std::map<QString, int>& counts, const TrackRef& track) const {
        const std::lock_guard lock(m_mutex);
        const auto it = counts.find(track.path);
        return it == counts.end() ? 0 : it->second;
    }
    std::shared_ptr<FakeDisk> m_disk;
    const bool m_accepts;
    QString m_extension;
    mutable std::mutex m_mutex;
    std::map<QString, int> m_opens;
    std::map<QString, int> m_contentOpens;
    std::vector<std::weak_ptr<const FileContent>> m_contents;
};

/// 播放服務接上假硬碟。曲目要比 30 秒長：引擎剩 30 秒就要下一首，短的曲目一開始播就要了。
struct MemoryFixture : Fixture {
    explicit MemoryFixture(bool on = true) {
        sources.add(files);
        sources.add(oldFiles);
        service.contentCache().setReader(reader);
        REQUIRE(service.switchOutput(choice("a")).hasValue());
        if (on) {
            enable();
        }
    }
    ~MemoryFixture() { // 中途失敗時解構服務會等讀檔
        reader->gate.release();
        disk->stalled = false;
    }

    void enable(qint64 limit = 2 * kGiB) { service.setMemoryPlayback(true, limit); }
    void disable() { service.setMemoryPlayback(false, 2 * kGiB); }

    TrackRef add(const char* name, double seconds = 34.0, const char* suffix = ".raw") {
        const QString path = QString::fromLatin1(name) + QString::fromLatin1(suffix);
        disk->put(path, makeNoise(cd(), static_cast<int>(44100 * seconds),
                                  static_cast<quint32>(name[0])));
        return TrackRef{path, 0};
    }
    QByteArray data(const TrackRef& track) const { return disk->get(track.path)->bytes; }
    /// 從 seconds 秒開始到結尾的樣本。
    QByteArray dataFrom(const TrackRef& track, int seconds) const {
        return data(track).mid(qsizetype{seconds} * 44100 * 4);
    }

    bool cached(const TrackRef& track) {
        return service.contentCache().find(track.path).content != nullptr;
    }
    bool untilCached(const TrackRef& track) {
        return drive([&] { return cached(track); });
    }
    bool untilPlaying(const TrackRef& track) {
        return drive([&] {
            const auto entry = service.currentEntry();
            return service.state() == State::Playing && entry && entry->track.path == track.path;
        });
    }
    bool untilStopped() {
        return drive([&] { return service.state() == State::Stopped; });
    }
    void start(const QList<TrackRef>& list) {
        service.playFrom(list, 0);
        service.waitForStart();
        REQUIRE(service.state() == State::Playing);
    }
    /// 暫停、移到 seconds 秒再繼續：之後送出的從這裡開始，和前面播了多久無關。
    void resumeAt(int seconds) {
        service.pause();
        service.seek(qint64{seconds} * 1000);
        service.play();
        service.waitForStart();
        REQUIRE(service.state() == State::Playing);
    }
    QByteArray captured() const { return factory->last->capture().captured(); }

    Item memory() const { return service.snapshot().lowInterference.memoryPlayback; }
    MemoryFallback fallback() const { return service.snapshot().lowInterference.memoryFallback; }

    std::shared_ptr<FakeDisk> disk = std::make_shared<FakeDisk>();
    std::shared_ptr<FakeReader> reader = std::make_shared<FakeReader>(disk);
    std::shared_ptr<RawFactory> files = std::make_shared<RawFactory>(disk, true);
    std::shared_ptr<RawFactory> oldFiles = std::make_shared<RawFactory>(disk, false);
};

} // namespace
