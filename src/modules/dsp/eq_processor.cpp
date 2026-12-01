#include "eq_processor.h"

#include <QCoreApplication>
#include <QLoggingCategory>

#include <algorithm>
#include <exception>
#include <utility>

Q_LOGGING_CATEGORY(lcDspProcessor, "auralis.dsp")

namespace auralis::mod::dsp {

namespace {

/// 換組時交叉淡化的長度。夠短（AC-21-6 要 0.2 秒內聽得到），又長到聽不出切換。
constexpr qint64 kFadeMs = 20;
/// 每段每聲道的歷史樣本數：x1、x2、y1、y2。
constexpr int kStateSize = 4;
/// prepare() 讀共用設定碰到正在寫的次數上限（UI 寫一次只要幾百奈秒，實際上一兩次就讀到）。
constexpr int kReadAttempts = 1000;

} // namespace

EqProcessor::EqProcessor(std::shared_ptr<const EqShared> shared) : m_shared(std::move(shared)) {}

void EqProcessor::prepare(const AudioFormat& format) {
    m_ready.store(false, std::memory_order_release);
    if (format.rate == 0 || format.channels == 0 || !m_shared) {
        return;
    }
    try {
        m_rate = static_cast<double>(format.rate);
        m_channels = format.channels;
        m_fadeFrames = std::max<qint64>(1, static_cast<qint64>(format.rate) * kFadeMs / 1000);
        const auto size = static_cast<std::size_t>(kBandCount * m_channels * kStateSize);
        m_state[0].assign(size, 0.0);
        m_state[1].assign(size, 0.0);
        EqValues values;
        std::uint32_t version = 0;
        bool read = false;
        for (int attempt = 0; attempt < kReadAttempts && !read; ++attempt) {
            read = m_shared->read(values, version);
        }
        if (read) {
            m_targetEnabled = m_shared->enabled();
            m_targetVersion = version;
            m_sets[0] = coefficientSet(values, m_rate, m_targetEnabled);
        } else {
            // 設定讀不到只是暫時的（正在寫），不是準備失敗：先以直通準備好，之後的區塊讀到時
            // 照換組的交叉淡化進入，不用等下一次 prepare（AC-21-6）
            m_targetEnabled = false;
            m_sets[0] = coefficientSet(values, m_rate, false);
        }
        m_pendingRead = !read;
        m_current = 0;
        m_fadePos = -1;
        m_idle.store(!m_targetEnabled, std::memory_order_release);
        m_ready.store(true, std::memory_order_release);
    } catch (const std::exception& e) {
        // 錯誤邊界：只有等化器不作用，播放照常（整數直通）
        qCWarning(lcDspProcessor) << "等化器準備失敗，這首不經等化器：" << e.what();
    }
}

bool EqProcessor::isActive() const noexcept {
    if (!m_ready.load(std::memory_order_acquire)) {
        return false;
    }
    return m_shared->enabled() || !m_idle.load(std::memory_order_acquire);
}

QString EqProcessor::reason() const {
    return QCoreApplication::translate("Equalizer", "等化器");
}

void EqProcessor::startFadeIfChanged() noexcept {
    const bool enabled = m_shared->enabled();
    if (!m_pendingRead && enabled == m_targetEnabled && m_shared->version() == m_targetVersion) {
        return;
    }
    EqValues values;
    std::uint32_t version = 0;
    if (!m_shared->read(values, version)) {
        return; // 正在寫：下一個區塊再看
    }
    m_pendingRead = false;
    const int next = 1 - m_current;
    m_sets[next] = coefficientSet(values, m_rate, enabled);
    if (m_idle.load(std::memory_order_relaxed)) {
        // 關閉期間引擎沒有呼叫 process()，歷史樣本是舊的：從靜音開始，淡入時權重從 0 起，聽不出來
        std::fill(m_state[m_current].begin(), m_state[m_current].end(), 0.0);
    }
    // 兩組結構相同（固定 10 段，Direct Form I 的歷史就是訊號本身），新組沿用舊組的歷史樣本
    std::copy(m_state[m_current].begin(), m_state[m_current].end(), m_state[next].begin());
    m_targetEnabled = enabled;
    m_targetVersion = version;
    m_fadePos = 0;
    m_idle.store(false, std::memory_order_release);
}

double EqProcessor::runBank(int bank, int channel, double x) noexcept {
    const EqCoefficientSet& set = m_sets[bank];
    double* state = m_state[bank].data();
    double value = x * set.preampGain;
    for (int stage = 0; stage < kBandCount; ++stage) {
        double* z = state + (stage * m_channels + channel) * kStateSize;
        const BiquadCoefficients& c = set.stages[stage];
        const double y = c.b0 * value + c.b1 * z[0] + c.b2 * z[1] - c.a1 * z[2] - c.a2 * z[3];
        z[1] = z[0];
        z[0] = value;
        z[3] = z[2];
        z[2] = y;
        value = y;
    }
    return value;
}

void EqProcessor::process(double* samples, qint64 frames, int channels) noexcept {
    if (!m_ready.load(std::memory_order_relaxed) || channels != m_channels) {
        return;
    }
    if (m_fadePos < 0) {
        startFadeIfChanged();
    }
    const int next = 1 - m_current;
    for (qint64 frame = 0; frame < frames; ++frame) {
        double* sample = samples + frame * channels;
        if (m_fadePos < 0) {
            for (int ch = 0; ch < channels; ++ch) {
                sample[ch] = runBank(m_current, ch, sample[ch]);
            }
            continue;
        }
        const double t = static_cast<double>(m_fadePos + 1) / static_cast<double>(m_fadeFrames);
        for (int ch = 0; ch < channels; ++ch) {
            const double from = runBank(m_current, ch, sample[ch]);
            const double to = runBank(next, ch, sample[ch]);
            sample[ch] = from + (to - from) * t;
        }
        if (++m_fadePos >= m_fadeFrames) {
            // 淡化完成：之後只跑新組；剩下的樣本照新組處理
            m_current = next;
            m_fadePos = -1;
            if (!m_targetEnabled) {
                m_idle.store(true, std::memory_order_release);
            }
            for (qint64 rest = frame + 1; rest < frames; ++rest) {
                double* tail = samples + rest * channels;
                for (int ch = 0; ch < channels; ++ch) {
                    tail[ch] = runBank(m_current, ch, tail[ch]);
                }
            }
            return;
        }
    }
}

EqProcessorFactory::EqProcessorFactory(std::shared_ptr<const EqShared> shared)
    : m_shared(std::move(shared)) {}

QString EqProcessorFactory::name() const {
    return QCoreApplication::translate("Equalizer", "等化器");
}

std::unique_ptr<IProcessor> EqProcessorFactory::create() {
    return std::make_unique<EqProcessor>(m_shared);
}

} // namespace auralis::mod::dsp
