// ASIO 後端的裝置能力（T-143，AC-20-1）：只回報這次 open 時已初始化的驅動，給取樣率轉換器決定
// 升頻目標。不為了問能力另外載入驅動或 init（Holo 驅動後開的會接手，正在播的程式會被擠掉）。
#include "asio_backend.h"
#include "asio_dsd.h"

#include <windows.h>

#include <objbase.h>

#include <asiosys.h>

#include <asio.h>
#include <iasiodrv.h>

namespace auralis::mod::out {

namespace {

/// 驅動樣本格式的位元數；後端不支援的格式（和 open 的判斷相同）為 0＝不知道。
quint16 sampleBits(ASIOSampleType type) {
    switch (type) {
    case ASIOSTInt16LSB:
        return 16;
    case ASIOSTInt24LSB:
        return 24;
    case ASIOSTInt32LSB:
        return 32;
    default:
        return 0;
    }
}

} // namespace

Result<bool> AsioBackend::readCaps() {
    m_caps = {};
    for (const quint32 rate :
         {44100u, 48000u, 88200u, 96000u, 176400u, 192000u, 352800u, 384000u, 705600u, 768000u}) {
        if (m_driver->canSampleRate(static_cast<ASIOSampleRate>(rate)) == ASE_OK) {
            m_caps.rates.append(rate);
        }
    }
    // 位元數看第一個輸出聲道的樣本格式（各聲道不同時 open 會拒絕）
    ASIOChannelInfo info{};
    info.channel = 0;
    info.isInput = ASIOFalse;
    if (m_driver->getChannelInfo(&info) == ASE_OK) {
        m_caps.maxBits = sampleBits(info.type);
    }
    return readNativeDsdRates();
}

Result<bool> AsioBackend::readNativeDsdRates() {
    // 原生 DSD 的位元率（T-157，AC-28-4）：判斷照原生 DSD 開啟的做法，只信 kAsioSetIoFormat 與
    // DSD 狀態下的 setSampleRate（canSampleRate 在 PCM 狀態對清單外的 DSD 倍率也回 ASE_OK）。
    // 問完切回 PCM，open 接著照 PCM 或原生 DSD 協商；驅動不接受切換時是空的（不知道）
    if (!setAsioIoFormat(m_driver, true)) {
        return true;
    }
    m_ioFormatDsd = true;
    ASIOChannelInfo info{};
    info.channel = 0;
    info.isInput = ASIOFalse;
    if (m_driver->getChannelInfo(&info) == ASE_OK && info.type == ASIOSTDSDInt8MSB1) {
        for (const quint32 rate : {2822400u, 5644800u, 11289600u, 22579200u}) {
            if (m_driver->setSampleRate(static_cast<ASIOSampleRate>(rate)) == ASE_OK) {
                m_caps.dsdRates.append(rate);
            }
        }
    }
    if (setAsioIoFormat(m_driver, false)) {
        m_ioFormatDsd = false;
        return true;
    }
    // 切不回 PCM 的驅動狀態不可信，問到的位元率也當不知道；重開驅動讓 PCM 協商照常（T-195）
    m_caps.dsdRates.clear();
    if (auto reopened = reopenInPcm(); !reopened) {
        return reopened.error();
    }
    return true;
}

DeviceCaps AsioBackend::deviceCaps(quint16 channels) {
    (void)channels;
    DeviceCaps caps;
    m_control.run([&] { caps = m_caps; });
    return caps;
}

} // namespace auralis::mod::out
