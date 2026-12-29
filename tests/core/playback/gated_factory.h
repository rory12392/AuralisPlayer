// 開檔會卡住的音源工廠（T-215、T-216）：由測試決定開檔何時做完，不靠時間差。
// 只給測試的 .cpp include。
#pragma once

#include "output_fixture.h"

namespace {

/// 開 path 時等到 release()（模擬很慢的磁碟，由測試決定何時開好）；其他路徑照常。
class GatedFactory final : public auralis::ISourceFactory {
public:
    explicit GatedFactory(std::shared_ptr<MemoryFactory> inner) : m_inner(std::move(inner)) {}
    QString name() const override { return QStringLiteral("卡住的記憶體"); }
    QStringList extensions() const override { return m_inner->extensions(); }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>> open(const QString& path) override {
        if (path == gatedPath) {
            opening = true;
            while (!released.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        return m_inner->open(path);
    }
    /// 測試在開始播放前填好；之後只讀。
    QString gatedPath;
    std::atomic<bool> opening{false};
    std::atomic<bool> released{false};

private:
    std::shared_ptr<MemoryFactory> m_inner;
};

} // namespace
