#include "audio/output_monitor_impl.h"

#include "audio/sample_convert.h"

#include <algorithm>
#include <cstring>

namespace auralis::core {

void OutputMonitorImpl::addReader() noexcept {
    m_readers.fetch_add(1, std::memory_order_relaxed);
}

void OutputMonitorImpl::removeReader() noexcept {
    // 多呼叫的 removeReader() 不讓計數變負（之後的 addReader() 才會照常生效）
    int readers = m_readers.load(std::memory_order_relaxed);
    while (readers > 0 &&
           !m_readers.compare_exchange_weak(readers, readers - 1, std::memory_order_relaxed)) {
    }
}

void OutputMonitorImpl::configure(Kind kind, const AudioFormat& format, qint64 ringFrames) {
    const std::lock_guard lock(m_configMutex);
    m_generation.fetch_add(1, std::memory_order_release);
    m_kind = kind;
    m_validFrom.store(kInvalid, std::memory_order_release);
    m_written.store(0, std::memory_order_release);
    m_reserved.store(0, std::memory_order_relaxed);
    m_copying = false;
    if (kind != Kind::Pcm) {
        m_data.clear();
        m_data.shrink_to_fit();
        return;
    }
    m_format = format;
    m_frameBytes = format.bytesPerFrame();
    m_ringFrames = ringFrames;
    // 最長讀 0.5 秒；環還要多放一段，讀取中寫入端往前寫也不會蓋到正在讀的部分
    m_maxRead = std::max<qint64>(1, format.rate / 2);
    m_capacity = ringFrames + m_maxRead * 2;
    m_data.assign(static_cast<std::size_t>(m_capacity * m_frameBytes), std::byte{0});
    m_scratch.assign(static_cast<std::size_t>(m_maxRead * m_frameBytes), std::byte{0});
    m_scratchDouble.assign(static_cast<std::size_t>(m_maxRead * format.channels), 0.0);
}

void OutputMonitorImpl::stop() {
    const std::lock_guard lock(m_configMutex);
    m_generation.fetch_add(1, std::memory_order_release);
    m_kind = Kind::Stopped;
    m_validFrom.store(kInvalid, std::memory_order_release);
    m_copying = false;
    m_data.clear();
    m_data.shrink_to_fit();
}

void OutputMonitorImpl::write(const std::byte* data, qint64 frames, qint64 at) noexcept {
    if (m_kind != Kind::Pcm || frames <= 0) {
        return;
    }
    if (m_readers.load(std::memory_order_relaxed) == 0) {
        // 沒有人讀：不複製（AC-23-3：視覺化關閉時寫入端只多這一個原子讀取）
        if (m_copying) {
            m_copying = false;
            m_validFrom.store(kInvalid, std::memory_order_release);
        }
        return;
    }
    if (!m_copying) {
        // 有讀者了：從這一段起有資料，之前環裡的是舊的
        m_copying = true;
        m_written.store(at, std::memory_order_relaxed);
        m_validFrom.store(at, std::memory_order_release);
    }
    // seqlock 的寫入端：先公告這次寫到哪裡（開裝置後只增不減，重做退回、跳轉都不縮），再寫資料。
    // 讀取端抄完下 acquire fence 再看這個值，被蓋到的那一格就丟掉
    if (at + frames > m_reserved.load(std::memory_order_relaxed)) {
        m_reserved.store(at + frames, std::memory_order_relaxed);
    }
    std::atomic_thread_fence(std::memory_order_release);
    // 一次寫的比環還長時只留最後一段（不會發生：一段最多一個環形緩衝）
    const qint64 skip = std::max<qint64>(0, frames - m_capacity);
    qint64 pos = at + skip;
    const std::byte* src = data + skip * m_frameBytes;
    for (qint64 left = frames - skip; left > 0;) {
        const qint64 slot = pos % m_capacity;
        const qint64 n = std::min(left, m_capacity - slot);
        std::memcpy(m_data.data() + slot * m_frameBytes, src,
                    static_cast<std::size_t>(n * m_frameBytes));
        src += n * m_frameBytes;
        pos += n;
        left -= n;
    }
    m_written.store(at + frames, std::memory_order_release);
    m_copied.fetch_add(frames, std::memory_order_relaxed);
}

void OutputMonitorImpl::restart(qint64 at) noexcept {
    restartRange(at);
    restartGeneration();
}

void OutputMonitorImpl::restartRange(qint64 at) noexcept {
    // m_reserved 不調小：讀取端最後才讀它，調小會讓「先讀到舊世代與舊起點、再讀到變小的公告」的
    // 讀取放過已被蓋過的資料。跳轉丟掉的資料都在 at＋環形緩衝之內，舊的公告不會誤判新世代
    m_written.store(at, std::memory_order_relaxed);
    if (m_copying) {
        m_validFrom.store(at, std::memory_order_relaxed);
    }
}

void OutputMonitorImpl::restartGeneration() noexcept {
    // 最後才換世代：release 讓讀到新世代的人看得到上面改好的範圍（跳轉前的資料不會標成新世代）
    m_generation.fetch_add(1, std::memory_order_release);
}

bool OutputMonitorImpl::overwritten(qint64 start) const noexcept {
    // 看寫入端自己在 memcpy 前的公告，不看送出的框：音訊執行緒從環形緩衝讀走（寫入端馬上有空間）
    // 到累加送出的框之間差一個回呼，用送出的框判斷會在那一個回呼寬的窗口放過覆寫
    return m_reserved.load(std::memory_order_relaxed) > start + m_capacity;
}

void OutputMonitorImpl::rewind(qint64 at) noexcept {
    // 收回的部分還沒送進裝置（讀取的結尾不會超過送出的框），只要寫入序號跟著退回
    m_written.store(at, std::memory_order_release);
}

OutputMonitorBlock OutputMonitorImpl::read(qint64 frames, std::vector<float>& samples) {
    samples.clear();
    OutputMonitorBlock block;
    block.state = OutputMonitorBlock::State::Unavailable;
    const std::unique_lock lock(m_configMutex, std::try_to_lock);
    const quint64 generation = m_generation.load(std::memory_order_acquire);
    block.generation = generation;
    if (!lock.owns_lock()) {
        return block; // 正在換格式或停止：這一格讀不到，不等
    }
    switch (m_kind) {
    case Kind::Stopped:
        block.state = OutputMonitorBlock::State::Stopped;
        return block;
    case Kind::DsdPassthrough:
        block.state = OutputMonitorBlock::State::DsdPassthrough;
        return block;
    case Kind::ConverterDsd:
        block.state = OutputMonitorBlock::State::ConverterDsd;
        return block;
    case Kind::Pcm:
        break;
    }
    if (frames <= 0 || m_readers.load(std::memory_order_relaxed) == 0) {
        return block;
    }
    const qint64 validFrom = m_validFrom.load(std::memory_order_acquire);
    const qint64 written = m_written.load(std::memory_order_acquire);
    const qint64 rendered = m_rendered.load(std::memory_order_acquire);
    if (validFrom == kInvalid) {
        return block;
    }
    // 結尾是已經送進裝置的位置（寫好的才算）；重做收回、跳轉丟掉的資料都在它之後
    const qint64 end = std::min(rendered, written);
    const qint64 start = std::max(validFrom, end - std::min(frames, m_maxRead));
    if (end <= start) {
        return block;
    }
    const qint64 count = end - start;
    for (qint64 done = 0; done < count;) {
        const qint64 slot = (start + done) % m_capacity;
        const qint64 n = std::min(count - done, m_capacity - slot);
        std::memcpy(m_scratch.data() + done * m_frameBytes, m_data.data() + slot * m_frameBytes,
                    static_cast<std::size_t>(n * m_frameBytes));
        done += n;
    }
    // 抄完再確認：沒換世代、讀者沒斷過、寫入端沒有開始寫會蓋到讀的那一段。不成立時抄到的可能
    // 混了新資料，這一格不給
    std::atomic_thread_fence(std::memory_order_acquire);
    if (m_generation.load(std::memory_order_acquire) != generation ||
        m_validFrom.load(std::memory_order_acquire) != validFrom || overwritten(start)) {
        return block;
    }
    toDouble(m_scratch.data(), m_format, count, m_scratchDouble.data());
    const auto values = static_cast<std::size_t>(count * m_format.channels);
    samples.resize(values);
    std::transform(m_scratchDouble.begin(),
                   m_scratchDouble.begin() + static_cast<std::ptrdiff_t>(values), samples.begin(),
                   [](double v) { return static_cast<float>(v); });
    block.state = OutputMonitorBlock::State::Ok;
    block.frame = start;
    block.frames = count;
    block.sampleRate = m_format.rate;
    block.channels = m_format.channels;
    return block;
}

} // namespace auralis::core
