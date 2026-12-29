// dsp 外掛的取樣率轉換表 → 核心的 RateConverter（T-134，AC-20-0、AC-20-1）。
// 只換介面：外掛的格式與錯誤碼原樣轉成核心的型別；唯一多做的是先濾掉高於使用者上限的裝置取樣率。
// T-154（US-28）：裝置的 DSD 速率也交給外掛（PCM 轉 DSD），外掛可以回 DSD 格式。
#include "plugin_rate_converter.h"

#include "remodulate_probe.h"

#include <mutex>
#include <utility>
#include <vector>

namespace auralis::mod::dsp {

namespace {

AuralisAudioFormat toC(const AudioFormat& format) {
    AuralisAudioFormat c{};
    c.structSize = sizeof(AuralisAudioFormat);
    c.rate = format.rate;
    c.bits = format.bits;
    c.container = format.container;
    c.channels = format.channels;
    c.isFloat = format.isFloat ? 1 : 0;
    c.dsdRate = format.dsdRate;
    return c;
}

AudioFormat fromC(const AuralisAudioFormat& c) {
    AudioFormat format;
    format.rate = c.rate;
    format.bits = c.bits;
    format.container = c.container;
    format.channels = c.channels;
    format.isFloat = c.isFloat != 0;
    format.dsdRate = c.dsdRate;
    return format;
}

/// 交給外掛的最高 DSD 位元率：DSD512。
constexpr quint32 kMaxDsdRate = 22579200;

/// 呼叫外掛的 outputFormat 時拿著：設定頁的探問（UI 執行緒）和引擎（解碼執行緒）各有自己的包裝，
/// 問的是同一個外掛，而 SDK 沒有說它可以同時被呼叫。只包住那一次呼叫；處理音訊的函式不碰它。
std::mutex& outputFormatMutex() {
    static std::mutex mutex;
    return mutex;
}

QString fromUtf8(const char* text) {
    return text != nullptr ? QString::fromUtf8(text) : QString();
}

} // namespace

QList<quint32> ratesUpTo(const QList<quint32>& rates, quint32 maxRate) {
    QList<quint32> kept;
    for (const quint32 rate : rates) {
        if (rate <= maxRate) {
            kept.append(rate);
        }
    }
    return kept;
}

PluginRateConverter::PluginRateConverter(const AuralisRateConverterApi* api, QString name,
                                         quint32 maxRate, bool remodulateDsd)
    : m_api(api), m_name(std::move(name)), m_maxRate(maxRate), m_remodulateDsd(remodulateDsd) {}

PluginRateConverter::~PluginRateConverter() {
    release();
}

void PluginRateConverter::release() noexcept {
    if (m_converter != nullptr) {
        m_api->destroy(m_converter);
        m_converter = nullptr;
    }
}

std::optional<AudioFormat> PluginRateConverter::outputFormat(const AudioFormat& source,
                                                             const DeviceCaps& caps) {
    // 上限高於裝置能力時清單不變，外掛照裝置的最高同族取樣率（AC-20-1）
    const QList<quint32> allowed = ratesUpTo(caps.rates, m_maxRate);
    const std::vector<uint32_t> rates(allowed.begin(), allowed.end());
    AuralisDeviceCaps cCaps{};
    cCaps.structSize = sizeof(AuralisDeviceCaps);
    cCaps.rates = rates.empty() ? nullptr : rates.data();
    cCaps.rateCount = static_cast<uint32_t>(rates.size());
    cCaps.maxBits = caps.maxBits;
    // DSD 速率不受上限取樣率影響（上限只管 PCM，AC-28-4）；核心交來的已經是裝置收得下的，
    // DSD512 只有裝置回報有時才在清單裡，再高的不交（Rory 2026-11-29）
    const QList<quint32> allowedDsd = ratesUpTo(caps.dsdRates, kMaxDsdRate);
    const std::vector<uint32_t> dsdRates(allowedDsd.begin(), allowedDsd.end());
    cCaps.dsdRates = dsdRates.empty() ? nullptr : dsdRates.data();
    cCaps.dsdRateCount = static_cast<uint32_t>(dsdRates.size());
    const AuralisAudioFormat cSource = toC(source);
    AuralisAudioFormat output{};
    output.structSize = sizeof(AuralisAudioFormat);
    const AuralisResult result = [&] {
        const std::lock_guard lock(outputFormatMutex());
        return m_api->outputFormat(&cSource, &cCaps, &output);
    }();
    // 不轉換（AURALIS_ERR_UNSUPPORTED）與其他錯誤都照原取樣率播
    if (result != AURALIS_OK) {
        return std::nullopt;
    }
    return fromC(output);
}

std::optional<AudioFormat> PluginRateConverter::pcmForDsdSource(const DsdFormat& dsd,
                                                                const DeviceCaps& caps) {
    return remodulationPcm(*this, dsd, caps);
}

Result<bool> PluginRateConverter::prepare(const AudioFormat& input, const AudioFormat& output) {
    release();
    m_prepareError.clear();
    const AuralisAudioFormat cInput = toC(input);
    const AuralisAudioFormat cOutput = toC(output);
    AuralisRateConverter* created = nullptr;
    const AuralisResult result = m_api->create(&cInput, &cOutput, &created);
    if (result != AURALIS_OK || created == nullptr) {
        // create 失敗時沒有物件可問，外掛的原因放在 lastError(NULL)
        const QString reason = fromUtf8(m_api->lastError(nullptr));
        m_prepareError =
            reason.isEmpty()
                ? QStringLiteral("外掛建立轉換器失敗（錯誤碼 %1）").arg(static_cast<int>(result))
                : reason;
        if (created != nullptr) {
            m_api->destroy(created);
        }
        return Error{m_prepareError, 0, QStringLiteral("AuralisRateConverterApi::create")};
    }
    m_converter = created;
    return true;
}

RateConvertResult PluginRateConverter::process(const double* in, qint64 inFrames, double* out,
                                               qint64 outCapacity) noexcept {
    if (m_converter == nullptr) {
        return {0, 0, AURALIS_ERR_BAD_STATE};
    }
    AuralisProcessResult result{};
    result.structSize = sizeof(AuralisProcessResult);
    const AuralisResult code = m_api->process(m_converter, in, inFrames, out, outCapacity, &result);
    return {result.consumed, result.produced, static_cast<int>(code)};
}

qint64 PluginRateConverter::latencyFrames() const noexcept {
    return m_converter != nullptr ? m_api->latencyFrames(m_converter) : 0;
}

RateConvertResult PluginRateConverter::drain(double* out, qint64 outCapacity) noexcept {
    if (m_converter == nullptr) {
        return {0, 0, AURALIS_ERR_BAD_STATE};
    }
    AuralisProcessResult result{};
    result.structSize = sizeof(AuralisProcessResult);
    const AuralisResult code = m_api->drain(m_converter, out, outCapacity, &result);
    return {result.consumed, result.produced, static_cast<int>(code)};
}

void PluginRateConverter::reset() noexcept {
    if (m_converter != nullptr) {
        m_api->reset(m_converter);
    }
}

QString PluginRateConverter::lastError() const {
    if (m_converter == nullptr) {
        return m_prepareError;
    }
    return fromUtf8(m_api->lastError(m_converter));
}

} // namespace auralis::mod::dsp
