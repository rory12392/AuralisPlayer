// 觀察用的測試輸出（T-216）：後端 start() 被呼叫那一刻，記下「引擎可能在用外掛」的訊號與播放中
// 標記是不是已經好了。只給測試的 .cpp include。
#pragma once

#include "output_fixture.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {

/// 測試輸出的額外行為，與後端 start() 被呼叫那一刻（背景執行緒）看到的狀況。
struct Watch {
    /// 訊號目前的值。
    std::atomic<bool> inUse{false};
    std::atomic<int> starts{0};
    /// start() 被呼叫時訊號還不是真、或標記不完整的次數。
    std::atomic<int> startsBeforeSignal{0};
    std::atomic<int> startsWithoutMarker{0};
    /// 播放中標記的路徑；空的表示這個測試不看檔案。開始播放前填好。
    QString markerPath;
    /// start() 回錯；開 48 kHz 時一律回「不支援這個格式」。
    std::atomic<bool> startFails{false};
};

bool markerComplete(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) &&
           !QJsonDocument::fromJson(file.readAll()).object().value("plugins").toArray().isEmpty();
}

class WatchedBackend final : public auralis::IOutputBackend, public auralis::DeviceCapsSource {
public:
    WatchedBackend(DeviceState& state, Watch& watch) : m_inner(state), m_watch(watch) {}

    QString name() const override { return m_inner.name(); }
    auralis::Result<AudioFormat> open(const AudioFormat& requested) override {
        m_unsupported = requested.rate == 48000;
        if (m_unsupported) {
            return auralis::Error{QStringLiteral("不支援 48 kHz"), 0, QStringLiteral("open")};
        }
        return m_inner.open(requested);
    }
    auralis::Result<bool> start(auralis::IRenderSource& source) override {
        ++m_watch.starts;
        if (!m_watch.inUse.load()) {
            ++m_watch.startsBeforeSignal;
        }
        if (!m_watch.markerPath.isEmpty() && !markerComplete(m_watch.markerPath)) {
            ++m_watch.startsWithoutMarker;
        }
        if (m_watch.startFails.load()) {
            return auralis::Error{QStringLiteral("啟動失敗"), 0, QStringLiteral("start")};
        }
        return m_inner.start(source);
    }
    void stop() noexcept override { m_inner.stop(); }
    void close() noexcept override { m_inner.close(); }
    OutputErrorKind lastErrorKind() const noexcept override {
        return m_unsupported ? OutputErrorKind::FormatNotSupported : m_inner.lastErrorKind();
    }
    std::optional<OutputError> playbackError() const override { return m_inner.playbackError(); }
    auralis::DeviceCaps deviceCaps(quint16 channels) override {
        return m_inner.deviceCaps(channels);
    }

private:
    TestBackend m_inner;
    Watch& m_watch;
    bool m_unsupported = false;
};

const QString kWatchedPath = QStringLiteral("觀察路徑");

/// 裝置和 devices 相同，後端是 WatchedBackend 的輸出路徑。
class WatchedFactory final : public auralis::IOutputBackendFactory {
public:
    WatchedFactory(TestFactory& devices, Watch& watch) : m_devices(devices), m_watch(watch) {}
    QString name() const override { return kWatchedPath; }
    QList<auralis::OutputDevice> devices() override { return m_devices.devices(); }
    auralis::Result<std::unique_ptr<auralis::IOutputBackend>>
    create(const QString& deviceId) override {
        return std::unique_ptr<auralis::IOutputBackend>(
            std::make_unique<WatchedBackend>(*m_devices.states.at(deviceId), m_watch));
    }

private:
    TestFactory& m_devices;
    Watch& m_watch;
};

} // namespace
