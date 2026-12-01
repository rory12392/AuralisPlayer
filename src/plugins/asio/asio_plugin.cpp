// ASIO 輸出外掛的進入點（T-103；T-136 改成 ABI 2）：AuralisAsio.dll 只匯出 auralis_plugin_entry2，
// 交出外掛 SDK 的 output 能力表。後端本體（asio_*.cpp）不變，這個檔只把它包成 C 函式表：
// 每個函式在外掛邊界內接住例外、轉成錯誤碼，字串與陣列放在物件裡，有效到同一物件的下一次呼叫。
#include "asio_backend_factory.h"

#include <auralis/rate_converter.h>
#include <auralis_plugin/output.h>

#include <QByteArray>

#include <exception>
#include <memory>
#include <string>
#include <vector>

/// 外掛 SDK 的不透明工廠：AsioBackendFactory 與交給主程式的字串、裝置陣列。
struct AuralisOutputFactory {
    std::shared_ptr<auralis::mod::out::AsioBackendFactory> impl;
    std::string name;
    std::string note;
    std::string error;
    std::vector<std::string> ids;
    std::vector<std::string> names;
    std::vector<AuralisOutputDevice> devices;
};

namespace auralis::mod::out {

/// 主程式的 AuralisRenderSource 轉成後端要的 IRenderSource（即時路徑，只轉呼叫）。
class RenderBridge final : public IRenderSource {
public:
    qint64 render(std::byte* dest, qint64 frames) noexcept override {
        return m_source.render(m_source.context, dest, frames);
    }
    void set(const AuralisRenderSource& source) noexcept { m_source = source; }

private:
    AuralisRenderSource m_source{};
};

} // namespace auralis::mod::out

/// 外掛 SDK 的不透明後端：AsioBackend 與交給主程式的字串。
struct AuralisOutputBackend {
    std::unique_ptr<auralis::IOutputBackend> impl;
    auralis::mod::out::RenderBridge bridge;
    std::string name;
    std::string error;
    std::string playbackError;
    std::string signalChange;
    std::vector<uint32_t> rates; // deviceCaps 交出的取樣率（T-143）
    /// deviceCaps 交出的原生 DSD 位元率（T-157）
    std::vector<uint32_t> dsdRates;
};

namespace auralis::mod::out {

namespace {

std::string utf8(const QString& text) {
    const QByteArray bytes = text.toUtf8();
    return std::string(bytes.constData(), static_cast<std::size_t>(bytes.size()));
}

std::string exceptionText(const std::exception_ptr& error) {
    try {
        std::rethrow_exception(error);
    } catch (const std::exception& e) {
        return std::string("ASIO 外掛內部錯誤：") + e.what();
    } catch (...) {
        return "ASIO 外掛內部錯誤";
    }
}

AuralisResult codeOf(OutputErrorKind kind) {
    switch (kind) {
    case OutputErrorKind::FormatNotSupported:
        return AURALIS_ERR_FORMAT_NOT_SUPPORTED;
    case OutputErrorKind::DeviceBusy:
        return AURALIS_ERR_DEVICE_BUSY;
    case OutputErrorKind::DeviceLost:
        return AURALIS_ERR_DEVICE_LOST;
    case OutputErrorKind::Other:
        break;
    }
    return AURALIS_ERR_FAILED;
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

void writeC(const AudioFormat& format, AuralisAudioFormat& c) {
    c.rate = format.rate;
    c.bits = format.bits;
    c.container = format.container;
    c.channels = format.channels;
    c.isFloat = format.isFloat ? 1 : 0;
    c.dsdRate = format.dsdRate;
}

// ---- 工廠 ----

void AURALIS_CALL factoryDestroy(AuralisOutputFactory* factory) {
    try {
        const std::unique_ptr<AuralisOutputFactory> owned(factory);
    } catch (...) {
    }
}

const char* AURALIS_CALL factoryName(AuralisOutputFactory* factory) {
    try {
        factory->name = utf8(factory->impl->name());
    } catch (...) {
        factory->name.clear();
    }
    return factory->name.c_str();
}

const char* AURALIS_CALL factoryNote(AuralisOutputFactory* factory) {
    try {
        factory->note = utf8(factory->impl->note());
    } catch (...) {
        factory->note.clear();
    }
    return factory->note.c_str();
}

AuralisResult AURALIS_CALL factoryDevices(AuralisOutputFactory* factory,
                                          const AuralisOutputDevice** devices, uint32_t* count) {
    try {
        factory->ids.clear();
        factory->names.clear();
        factory->devices.clear();
        for (const OutputDevice& device : factory->impl->devices()) {
            factory->ids.push_back(utf8(device.id));
            factory->names.push_back(utf8(device.name));
        }
        // 字串都放好之後才取指標（vector 擴充會搬動字串）
        for (std::size_t i = 0; i < factory->ids.size(); ++i) {
            factory->devices.push_back(
                {sizeof(AuralisOutputDevice), factory->ids[i].c_str(), factory->names[i].c_str()});
        }
        *devices = factory->devices.empty() ? nullptr : factory->devices.data();
        *count = static_cast<uint32_t>(factory->devices.size());
        return AURALIS_OK;
    } catch (...) {
        factory->error = exceptionText(std::current_exception());
        *devices = nullptr;
        *count = 0;
        return AURALIS_ERR_EXCEPTION;
    }
}

AuralisResult AURALIS_CALL factoryCreate(AuralisOutputFactory* factory, const char* deviceId,
                                         AuralisOutputBackend** backend) {
    try {
        auto created = factory->impl->create(QString::fromUtf8(deviceId));
        if (!created) {
            factory->error = utf8(created.error().message);
            return AURALIS_ERR_NOT_FOUND;
        }
        auto wrapper = std::make_unique<AuralisOutputBackend>();
        wrapper->impl = std::move(created).value();
        *backend = wrapper.release();
        return AURALIS_OK;
    } catch (...) {
        factory->error = exceptionText(std::current_exception());
        return AURALIS_ERR_EXCEPTION;
    }
}

const char* AURALIS_CALL factoryLastError(AuralisOutputFactory* factory) {
    return factory->error.c_str();
}

// ---- 後端 ----

void AURALIS_CALL backendDestroy(AuralisOutputBackend* backend) {
    try {
        const std::unique_ptr<AuralisOutputBackend> owned(backend);
    } catch (...) {
    }
}

const char* AURALIS_CALL backendName(AuralisOutputBackend* backend) {
    try {
        backend->name = utf8(backend->impl->name());
    } catch (...) {
        backend->name.clear();
    }
    return backend->name.c_str();
}

AuralisResult AURALIS_CALL backendOpen(AuralisOutputBackend* backend,
                                       const AuralisAudioFormat* requested,
                                       AuralisAudioFormat* actual) {
    try {
        const auto opened = backend->impl->open(fromC(*requested));
        if (!opened) {
            backend->error = utf8(opened.error().message);
            return codeOf(backend->impl->lastErrorKind());
        }
        writeC(opened.value(), *actual);
        return AURALIS_OK;
    } catch (...) {
        backend->error = exceptionText(std::current_exception());
        return AURALIS_ERR_EXCEPTION;
    }
}

AuralisResult AURALIS_CALL backendStart(AuralisOutputBackend* backend,
                                        const AuralisRenderSource* source) {
    try {
        backend->bridge.set(*source);
        const auto started = backend->impl->start(backend->bridge);
        if (!started) {
            backend->error = utf8(started.error().message);
            return codeOf(backend->impl->lastErrorKind());
        }
        return AURALIS_OK;
    } catch (...) {
        backend->error = exceptionText(std::current_exception());
        return AURALIS_ERR_EXCEPTION;
    }
}

void AURALIS_CALL backendStop(AuralisOutputBackend* backend) {
    backend->impl->stop();
}

void AURALIS_CALL backendClose(AuralisOutputBackend* backend) {
    backend->impl->close();
}

AuralisResult AURALIS_CALL backendPlaybackError(AuralisOutputBackend* backend,
                                                const char** message) {
    try {
        const auto failure = backend->impl->playbackError();
        if (!failure) {
            return AURALIS_OK;
        }
        backend->playbackError = utf8(failure->error.message);
        *message = backend->playbackError.c_str();
        return codeOf(failure->kind);
    } catch (...) {
        backend->playbackError = exceptionText(std::current_exception());
        *message = backend->playbackError.c_str();
        return AURALIS_ERR_EXCEPTION;
    }
}

const char* AURALIS_CALL backendSignalChange(AuralisOutputBackend* backend) {
    try {
        backend->signalChange = utf8(backend->impl->signalChange());
    } catch (...) {
        backend->signalChange.clear();
    }
    return backend->signalChange.c_str();
}

const char* AURALIS_CALL backendLastError(AuralisOutputBackend* backend) {
    return backend->error.c_str();
}

AuralisResult AURALIS_CALL backendDeviceCaps(AuralisOutputBackend* backend, uint16_t channels,
                                             AuralisDeviceCaps* caps) {
    if (caps == nullptr || caps->structSize < AURALIS_DEVICE_CAPS_MIN_SIZE) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    caps->rates = nullptr;
    caps->rateCount = 0;
    caps->maxBits = 0;
    // DSD 位元率是後來加的欄位：主程式的結構有這一欄才寫（T-157）
    const bool withDsd = AURALIS_HAS_FIELD(caps, AuralisDeviceCaps, dsdRateCount);
    if (withDsd) {
        caps->dsdRates = nullptr;
        caps->dsdRateCount = 0;
    }
    try {
        // 只有這次 open 已初始化的驅動才有能力；沒開啟時是空的（不另外載入驅動來問）
        auto* source = dynamic_cast<DeviceCapsSource*>(backend->impl.get());
        if (source == nullptr) {
            return AURALIS_OK;
        }
        const DeviceCaps known = source->deviceCaps(channels);
        backend->rates.assign(known.rates.cbegin(), known.rates.cend());
        caps->rates = backend->rates.empty() ? nullptr : backend->rates.data();
        caps->rateCount = static_cast<uint32_t>(backend->rates.size());
        caps->maxBits = known.maxBits;
        if (withDsd) {
            backend->dsdRates.assign(known.dsdRates.cbegin(), known.dsdRates.cend());
            caps->dsdRates = backend->dsdRates.empty() ? nullptr : backend->dsdRates.data();
            caps->dsdRateCount = static_cast<uint32_t>(backend->dsdRates.size());
        }
        return AURALIS_OK;
    } catch (...) {
        backend->error = exceptionText(std::current_exception());
        return AURALIS_ERR_EXCEPTION;
    }
}

// ---- 能力表與進入點 ----

AuralisResult AURALIS_CALL createFactory(const AuralisOutputFactoryParams* params,
                                         AuralisOutputFactory** factory) {
    try {
        AsioNotice notice;
        if (AURALIS_HAS_FIELD(params, AuralisOutputFactoryParams, notice) &&
            params->notice != nullptr) {
            const auto send = params->notice;
            void* context = params->noticeContext;
            notice = [send, context](const QString& text) {
                send(context, text.toUtf8().constData());
            };
        }
        auto wrapper = std::make_unique<AuralisOutputFactory>();
        // 沒有安裝 ASIO 驅動時這個路徑沒有裝置，輸出清單就不出現 ASIO，也不報錯（AC-03-1）
        wrapper->impl = std::make_shared<AsioBackendFactory>(
            systemAsioDrivers(), static_cast<quintptr>(params->window), std::move(notice));
        *factory = wrapper.release();
        return AURALIS_OK;
    } catch (...) {
        return AURALIS_ERR_EXCEPTION;
    }
}

const AuralisOutputFactoryApi kFactoryApi{sizeof(AuralisOutputFactoryApi),
                                          factoryDestroy,
                                          factoryName,
                                          factoryNote,
                                          factoryDevices,
                                          factoryCreate,
                                          factoryLastError};

const AuralisOutputBackendApi kBackendApi{sizeof(AuralisOutputBackendApi),
                                          backendDestroy,
                                          backendName,
                                          backendOpen,
                                          backendStart,
                                          backendStop,
                                          backendClose,
                                          backendPlaybackError,
                                          backendSignalChange,
                                          backendLastError,
                                          backendDeviceCaps};

const AuralisOutputPluginApi kOutputApi{sizeof(AuralisOutputPluginApi), AURALIS_OUTPUT_NATIVE_DSD,
                                        createFactory, &kFactoryApi, &kBackendApi};

const AuralisPluginInfo kInfo{sizeof(AuralisPluginInfo), AURALIS_SDK_ABI_VERSION,
                              AURALIS_ASIO_PLUGIN_ID, AURALIS_PLUGIN_TYPE_OUTPUT, &kOutputApi};

} // namespace

} // namespace auralis::mod::out

extern "C" AURALIS_PLUGIN_EXPORT AuralisResult AURALIS_CALL
auralis_plugin_entry2(const AuralisHostApi* host, const AuralisPluginInfo** info) {
    if (info == nullptr) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    if (host == nullptr || host->structSize < AURALIS_HOST_API_MIN_SIZE ||
        host->abiVersion != AURALIS_SDK_ABI_VERSION) {
        return AURALIS_ERR_UNSUPPORTED;
    }
    *info = &auralis::mod::out::kInfo;
    return AURALIS_OK;
}
