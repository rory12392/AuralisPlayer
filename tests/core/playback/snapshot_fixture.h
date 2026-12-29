// 狀態快照測試共用（T-211）：1 倍速的 Capture，與可以暫停交出資料的音源（讓緩衝水位降下來）。
// 只給測試的 .cpp include。
#pragma once

#include "output_fixture.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using auralis::PlaybackSnapshot;
using SnapshotState = PlaybackSnapshot::State;

namespace {

/// hold 為 true 時 read() 等著（模擬很慢的硬碟），放開後照常交出。
class HeldSource final : public auralis::IAudioSource {
public:
    HeldSource(std::unique_ptr<auralis::IAudioSource> inner, std::atomic<bool>& hold)
        : m_inner(std::move(inner)), m_hold(hold) {}

    AudioFormat format() const override { return m_inner->format(); }
    qint64 lengthFrames() const override { return m_inner->lengthFrames(); }
    auralis::Result<qint64> read(std::byte* dest, qint64 maxFrames) override {
        while (m_hold.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return m_inner->read(dest, maxFrames);
    }
    auralis::Result<qint64> seek(qint64 frame) override { return m_inner->seek(frame); }

private:
    std::unique_ptr<auralis::IAudioSource> m_inner;
    std::atomic<bool>& m_hold;
};

/// 包住 Fixture 的記憶體音源（後註冊的優先）。
class HeldFactory final : public auralis::ISourceFactory {
public:
    explicit HeldFactory(std::shared_ptr<MemoryFactory> inner) : m_inner(std::move(inner)) {}
    QString name() const override { return QStringLiteral("會變慢的記憶體"); }
    QStringList extensions() const override { return m_inner->extensions(); }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>> open(const QString& path) override {
        auto opened = m_inner->open(path);
        if (!opened) {
            return opened.error();
        }
        return std::unique_ptr<auralis::IAudioSource>(
            std::make_unique<HeldSource>(std::move(opened).value(), hold));
    }
    std::atomic<bool> hold{false};

private:
    std::shared_ptr<MemoryFactory> m_inner;
};

struct SnapshotFixture : Fixture {
    SnapshotFixture() {
        sources.add(slow);
        for (auto& [id, state] : factory->states) {
            state->speed = 1.0;
        }
        REQUIRE(service.switchOutput(choice("a")).hasValue());
    }
    ~SnapshotFixture() {
        // 測試中途失敗時音源可能還等著，解構服務會等解碼執行緒
        slow->hold = false;
    }

    /// 播到 bufferLowestMs 有值（緩衝填滿過、又量過一次）。
    bool measured() {
        return drive([&] { return service.snapshot().bufferLowestMs >= 0; });
    }
    /// 音源停住，直到 condition 成立才放開。
    bool holdUntil(const std::function<bool()>& condition) {
        slow->hold = true;
        const bool reached = drive(condition);
        slow->hold = false;
        return reached;
    }

    std::shared_ptr<HeldFactory> slow = std::make_shared<HeldFactory>(sourceFactory);
};

} // namespace
