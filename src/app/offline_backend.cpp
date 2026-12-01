#include "offline_backend.h"

#include <chrono>

namespace auralis::app {

namespace {

/// 每次向引擎要的樣本框數（和解碼的區塊同大小）。
constexpr qint64 kPeriodFrames = 4096;

} // namespace

OfflineBackend::OfflineBackend(OfflineSink& sink) : m_sink(sink) {}

OfflineBackend::~OfflineBackend() {
    stop();
}

QString OfflineBackend::name() const {
    return QStringLiteral("離線算圖");
}

Result<AudioFormat> OfflineBackend::open(const AudioFormat& requested) {
    if (!requested.isValid()) {
        return Error{QStringLiteral("格式無效"), 0, QStringLiteral("OfflineBackend::open")};
    }
    if (m_opened) {
        return Error{QStringLiteral("離線算圖中途要換輸出格式，一個檔只能有一種格式"), 0,
                     QStringLiteral("OfflineBackend::open")};
    }
    if (auto begun = m_sink.begin(requested); !begun) {
        return begun.error();
    }
    m_opened = true;
    m_format = requested;
    m_periodFrames = kPeriodFrames;
    m_period = std::make_unique<std::byte[]>(
        static_cast<std::size_t>(m_periodFrames * requested.bytesPerFrame()));
    return requested;
}

Result<bool> OfflineBackend::start(IRenderSource& source) {
    if (!m_period) {
        return Error{QStringLiteral("還沒開啟"), 0, QStringLiteral("OfflineBackend::start")};
    }
    stop();
    m_stop.store(false);
    m_thread = std::thread([this, &source] { run(&source); });
    return true;
}

void OfflineBackend::stop() noexcept {
    m_stop.store(true);
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void OfflineBackend::close() noexcept {
    stop();
    m_period.reset();
}

std::optional<OutputError> OfflineBackend::playbackError() const {
    if (!m_failed.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    return OutputError{OutputErrorKind::Other,
                       Error{m_sink.error(), 0, QStringLiteral("OfflineSink::write")}};
}

DeviceCaps OfflineBackend::deviceCaps(quint16 channels) {
    (void)channels;
    DeviceCaps caps;
    caps.rates = {44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000, 705600, 768000};
    caps.maxBits = 32;
    caps.dsdRates = {2822400, 5644800, 11289600, 22579200};
    return caps;
}

void OfflineBackend::run(IRenderSource* source) {
    // 一般執行緒：引擎補的靜音（render 回傳的框數之後的部分）不寫出去
    while (!m_stop.load(std::memory_order_acquire)) {
        const qint64 rendered = source->render(m_period.get(), m_periodFrames);
        if (rendered > 0) {
            if (!m_sink.write(m_period.get(), rendered)) {
                m_failed.store(true, std::memory_order_release);
                return;
            }
            m_written.fetch_add(rendered, std::memory_order_acq_rel);
        }
        if (rendered < m_periodFrames) {
            // 緩衝暫時空了：等解碼執行緒補
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
}

} // namespace auralis::app
