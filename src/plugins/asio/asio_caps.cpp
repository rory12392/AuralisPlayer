// ASIO 後端的裝置能力（T-143，AC-20-1）：只回報這次 open 時已初始化的驅動，給取樣率轉換器決定
// 升頻目標。不為了問能力另外載入驅動或 init（Holo 驅動後開的會接手，正在播的程式會被擠掉）。
#include "asio_backend.h"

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

void AsioBackend::readCaps() {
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
}

DeviceCaps AsioBackend::deviceCaps(quint16 channels) {
    (void)channels;
    DeviceCaps caps;
    m_control.run([&] { caps = m_caps; });
    return caps;
}

} // namespace auralis::mod::out
