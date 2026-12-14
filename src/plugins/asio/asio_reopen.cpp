// ASIO 驅動的建立、init 與切不回 PCM 時的重開（T-195）：問原生 DSD 能力或放棄原生 DSD 之後，
// 驅動不接受 kAsioSetIoFormat(PCM) 時，接著的 PCM 協商會拿到 DSD 的樣本格式而整首被跳過；
// ASIO 沒有別的重設方法，所以放掉驅動物件、重新建立並 init 一次。
#include "asio_backend.h"
#include "asio_dsd.h"

#include <windows.h>

#include <objbase.h>

#include <asiosys.h>

#include <asio.h>
#include <iasiodrv.h>

#include <QLoggingCategory>

Q_DECLARE_LOGGING_CATEGORY(lcAsio)

namespace auralis::mod::out {

Result<bool> AsioBackend::initDriver() {
    auto created = m_drivers->create(m_entry.clsid);
    if (!created) {
        return created.error();
    }
    m_driver = created.value();
    const HWND window = m_window != 0 ? reinterpret_cast<HWND>(m_window) : GetDesktopWindow();
    if (!m_driver->init(window)) {
        char message[128] = {};
        m_driver->getErrorMessage(message);
        return Error{QStringLiteral("ASIO 驅動「%1」無法啟動，裝置可能沒有連接：%2")
                         .arg(m_entry.name, QString::fromLocal8Bit(message)),
                     0, QStringLiteral("IASIO::init")};
    }
    return true;
}

Result<bool> AsioBackend::reopenInPcm() {
    qCWarning(lcAsio).noquote() << "ASIO 驅動切不回 PCM，重開驅動一次：" << m_entry.name;
    m_driver->Release();
    m_driver = nullptr;
    m_ioFormatDsd = false;
    if (auto initialized = initDriver(); !initialized) {
        return initialized.error();
    }
    // 重開後的驅動也可能留在 DSD：再切一次；仍不行就照原本的處理（PCM 協商判定格式不支援）
    m_ioFormatDsd = !setAsioIoFormat(m_driver, false);
    if (m_ioFormatDsd) {
        qCWarning(lcAsio).noquote() << "ASIO 驅動重開後仍切不回 PCM：" << m_entry.name;
    }
    return !m_ioFormatDsd;
}

} // namespace auralis::mod::out
