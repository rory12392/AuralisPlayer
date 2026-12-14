#pragma once

// 輸出監看（US-23，T-161）的測試共用：一直讀監看的讀者執行緒、樣本值就是框序號的斜坡訊號、
// 把讀到的段和 Capture 錄到的位元組逐樣本比對。

#include "audio/sample_convert.h"

#include <auralis/output_monitor.h>

#include <QByteArray>
#include <QtEndian>

#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

namespace auralis::test {

/// 讀到的一段（Ok 的才記）。
struct MonitorRead {
    OutputMonitorBlock block;
    std::vector<float> samples;
};

/// 登記成讀者、另開一條執行緒每 2 毫秒讀一次（模擬畫面一直在讀），解構時停下並取消登記。
class MonitorReader {
public:
    MonitorReader(OutputMonitor& monitor, qint64 frames) : m_monitor(monitor) {
        m_monitor.addReader();
        m_thread = std::thread([this, frames] {
            std::vector<float> samples;
            while (!m_stop.load()) {
                const OutputMonitorBlock block = m_monitor.read(frames, samples);
                if (block.state == OutputMonitorBlock::State::Ok) {
                    m_reads.push_back(MonitorRead{block, samples});
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });
    }
    ~MonitorReader() {
        stop();
        m_monitor.removeReader();
    }
    MonitorReader(const MonitorReader&) = delete;
    MonitorReader& operator=(const MonitorReader&) = delete;

    /// 停下讀者執行緒；之後才可以讀 reads()。
    void stop() {
        m_stop.store(true);
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }
    const std::vector<MonitorRead>& reads() const { return m_reads; }

private:
    OutputMonitor& m_monitor;
    std::atomic<bool> m_stop{false};
    std::vector<MonitorRead> m_reads;
    std::thread m_thread;
};

/// 24-in-32 雙聲道的斜坡：第 i 框兩個聲道的值都是 (offset + i)，轉成浮點後乘 2^23 就讀回序號。
inline QByteArray rampPcm(qint64 frames, qint64 offset = 0) {
    QByteArray data(frames * 8, Qt::Uninitialized);
    for (qint64 i = 0; i < frames; ++i) {
        const auto value = static_cast<qint32>((offset + i) << 8);
        qToLittleEndian<qint32>(value, data.data() + i * 8);
        qToLittleEndian<qint32>(value, data.data() + i * 8 + 4);
    }
    return data;
}

/// 斜坡訊號一個樣本的序號。
inline qint64 rampIndex(float sample) {
    return std::llround(static_cast<double>(sample) * 8388608.0);
}

/// 讀到的段和 Capture 錄到的同一段（frame 起算，格式 format）逐樣本相同的段數；
/// 錄到的資料不夠時那一段不算相同。
inline std::size_t matchingReads(const std::vector<MonitorRead>& reads, const QByteArray& captured,
                                 const AudioFormat& format) {
    std::size_t matching = 0;
    std::vector<double> expected;
    for (const MonitorRead& read : reads) {
        const qint64 bytes = (read.block.frame + read.block.frames) * format.bytesPerFrame();
        if (bytes > captured.size()) {
            continue;
        }
        expected.resize(static_cast<std::size_t>(read.block.frames * format.channels));
        core::toDouble(reinterpret_cast<const std::byte*>(captured.constData()) +
                           read.block.frame * format.bytesPerFrame(),
                       format, read.block.frames, expected.data());
        bool same = read.samples.size() == expected.size();
        for (std::size_t i = 0; same && i < expected.size(); ++i) {
            same = read.samples[i] == static_cast<float>(expected[i]);
        }
        matching += same ? 1 : 0;
    }
    return matching;
}

} // namespace auralis::test
