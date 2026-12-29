// WASAPI 獨占的初始化：裝置緩衝的長度（US-32）、最小週期、對齊重試與退回裝置預設。
// 從 wasapi_backend.cpp 拆出（T-221）。
#include "audio/wasapi_backend.h"

#include <QLoggingCategory>

#include <algorithm>

Q_DECLARE_LOGGING_CATEGORY(lcWasapi)

namespace auralis::core {

namespace {

/// 這些錯誤和緩衝長度無關，換成裝置預設再試也一樣：照原本的錯誤分類回報。
bool unrelatedToBuffer(long hr) {
    return hr == AUDCLNT_E_DEVICE_IN_USE || hr == AUDCLNT_E_DEVICE_INVALIDATED ||
           hr == AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED || hr == AUDCLNT_E_UNSUPPORTED_FORMAT;
}

} // namespace

Result<bool> WasapiBackend::initializeExclusive(const WAVEFORMATEXTENSIBLE& wave) {
    REFERENCE_TIME period = 0;
    if (m_deviceBufferMs <= 0) {
        AURALIS_HR_CHECK(m_client->GetDevicePeriod(&period, nullptr));
        return initializeWithPeriod(wave, period);
    }
    REFERENCE_TIME minimum = 0;
    AURALIS_HR_CHECK(m_client->GetDevicePeriod(&period, &minimum));
    const REFERENCE_TIME wanted =
        std::max<REFERENCE_TIME>(static_cast<REFERENCE_TIME>(m_deviceBufferMs) * 10000, minimum);
    auto initialized = initializeWithPeriod(wave, wanted);
    if (initialized || unrelatedToBuffer(initialized.error().hresult)) {
        return initialized;
    }
    const auto code = static_cast<quint32>(initialized.error().hresult);
    const QString text =
        QStringLiteral("裝置不接受 %1 毫秒的緩衝（HRESULT 0x%2），改用裝置預設")
            .arg(QString::number(m_deviceBufferMs), QString::number(code, 16).toUpper());
    qCWarning(lcWasapi).noquote() << text;
    // 初始化失敗過的 IAudioClient 不能再用：換一個新的
    auto client = m_endpoints->activate(m_deviceId);
    if (!client) {
        return client.error();
    }
    m_client = client.value();
    initialized = initializeWithPeriod(wave, period);
    m_bufferFellBack = initialized.hasValue();
    return initialized;
}

Result<bool> WasapiBackend::initializeWithPeriod(const WAVEFORMATEXTENSIBLE& wave,
                                                 REFERENCE_TIME period) {
    HRESULT hr =
        m_client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period,
                             period, &wave.Format, nullptr);
    if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
        // 依文件的做法：取對齊後的框數算出週期，換一個新的 IAudioClient 再初始化一次
        UINT32 frames = 0;
        AURALIS_HR_CHECK(m_client->GetBufferSize(&frames));
        period =
            static_cast<REFERENCE_TIME>(10000.0 * 1000 * frames / wave.Format.nSamplesPerSec + 0.5);
        auto client = m_endpoints->activate(m_deviceId);
        if (!client) {
            return client.error();
        }
        m_client = client.value();
        hr = m_client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                  period, period, &wave.Format, nullptr);
    }
    if (FAILED(hr)) {
        return hresultError(hr, "IAudioClient::Initialize");
    }
    return true;
}

double WasapiBackend::bufferMs() const {
    if (m_bufferFrames == 0) {
        return -1;
    }
    return m_bufferFrames * 1000.0 / m_device.rate;
}

} // namespace auralis::core
