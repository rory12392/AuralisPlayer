// output 類型外掛的轉接層（T-136）：C 函式表 → 核心的 IOutputBackendFactory／IOutputBackend。
// 只換介面、不改行為：名稱、裝置、錯誤訊息與種類照外掛交出的原樣轉成核心的型別。
#include "output_plugin_api.h"

#include <auralis/rate_converter.h>

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QLoggingCategory>

#include <optional>
#include <utility>

Q_LOGGING_CATEGORY(lcOutPlugin, "auralis.out.plugin")

namespace auralis::mod::out {

namespace {

QString fromUtf8(const char* text) {
    return text != nullptr ? QString::fromUtf8(text) : QString();
}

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

/// 錯誤碼 → 核心的錯誤種類（分不出種類的一律當成一般失敗）。
OutputErrorKind kindOf(AuralisResult result) {
    switch (result) {
    case AURALIS_ERR_FORMAT_NOT_SUPPORTED:
        return OutputErrorKind::FormatNotSupported;
    case AURALIS_ERR_DEVICE_BUSY:
        return OutputErrorKind::DeviceBusy;
    case AURALIS_ERR_DEVICE_LOST:
        return OutputErrorKind::DeviceLost;
    default:
        return OutputErrorKind::Other;
    }
}

/// 外掛的工廠物件與提示的接收端。後端各自持有它：外掛規定工廠要在它建立的後端之後才釋放。
struct FactoryHandle {
    const AuralisOutputPluginApi* api = nullptr;
    AuralisOutputFactory* factory = nullptr;
    std::function<void(const QString&)> notice;

    FactoryHandle() = default;
    FactoryHandle(const FactoryHandle&) = delete;
    FactoryHandle& operator=(const FactoryHandle&) = delete;
    ~FactoryHandle() {
        if (factory != nullptr) {
            api->factoryApi->destroy(factory);
        }
    }
};

/// 外掛在非即時執行緒交來的提示（UTF-8，只在呼叫期間有效）。例外不得穿過邊界。
void AURALIS_CALL noticeFromPlugin(void* context, const char* message) {
    try {
        const auto* handle = static_cast<const FactoryHandle*>(context);
        if (handle->notice) {
            handle->notice(fromUtf8(message));
        }
    } catch (...) {
        // 提示送不出去只少一則通知，播放照常
    }
}

/// 外掛的即時音訊執行緒取資料：直接轉給引擎的 IRenderSource（即時路徑，只轉呼叫）。
int64_t AURALIS_CALL renderFromPlugin(void* context, void* dest, int64_t frames) noexcept {
    return static_cast<IRenderSource*>(context)->render(static_cast<std::byte*>(dest), frames);
}

/// 轉接後端也回報裝置能力（T-143）：外掛的後端表有 deviceCaps 才問（舊外掛＝不知道）。
class PluginBackend final : public IOutputBackend, public DeviceCapsSource {
public:
    PluginBackend(std::shared_ptr<FactoryHandle> owner, AuralisOutputBackend* backend)
        : m_owner(std::move(owner)), m_api(m_owner->api->backendApi), m_backend(backend) {}
    ~PluginBackend() override { m_api->destroy(m_backend); }
    PluginBackend(const PluginBackend&) = delete;
    PluginBackend& operator=(const PluginBackend&) = delete;

    QString name() const override { return fromUtf8(m_api->name(m_backend)); }

    Result<AudioFormat> open(const AudioFormat& requested) override {
        const AuralisAudioFormat c = toC(requested);
        AuralisAudioFormat actual{};
        actual.structSize = sizeof(AuralisAudioFormat);
        const AuralisResult result = m_api->open(m_backend, &c, &actual);
        if (result != AURALIS_OK) {
            return failed(result, "open");
        }
        m_lastErrorKind = OutputErrorKind::Other;
        // 外掛只在開著時知道能力（ASIO）：每次開成功就記下來。升頻關著時引擎不問，不在這裡記的話，
        // 之後打開升頻、裝置關著時就問不到（T-158）
        (void)deviceCaps(requested.channels);
        return fromC(actual);
    }

    Result<bool> start(IRenderSource& source) override {
        // 來源表留在後端物件裡：外掛在 stop 回傳前都會讀它（即時執行緒只讀，不配置）
        m_source = AuralisRenderSource{sizeof(AuralisRenderSource), &source, renderFromPlugin};
        const AuralisResult result = m_api->start(m_backend, &m_source);
        if (result != AURALIS_OK) {
            return failed(result, "start");
        }
        m_lastErrorKind = OutputErrorKind::Other;
        return true;
    }

    void stop() noexcept override { m_api->stop(m_backend); }
    void close() noexcept override { m_api->close(m_backend); }
    OutputErrorKind lastErrorKind() const noexcept override { return m_lastErrorKind; }

    std::optional<OutputError> playbackError() const override {
        const char* message = nullptr;
        const AuralisResult result = m_api->playbackError(m_backend, &message);
        if (result == AURALIS_OK) {
            return std::nullopt;
        }
        return OutputError{kindOf(result), Error{fromUtf8(message), 0, call("playbackError")}};
    }

    QString signalChange() const override { return fromUtf8(m_api->signalChange(m_backend)); }

    DeviceCaps deviceCaps(quint16 channels) override {
        if (!AURALIS_HAS_FIELD(m_api, AuralisOutputBackendApi, deviceCaps) ||
            m_api->deviceCaps == nullptr) {
            return {};
        }
        AuralisDeviceCaps c{};
        c.structSize = sizeof(AuralisDeviceCaps);
        DeviceCaps caps;
        if (m_api->deviceCaps(m_backend, channels, &c) == AURALIS_OK && c.rates != nullptr) {
            caps.rates.reserve(static_cast<qsizetype>(c.rateCount));
            for (uint32_t i = 0; i < c.rateCount; ++i) {
                caps.rates.append(c.rates[i]);
            }
            caps.maxBits = c.maxBits;
            // 原生 DSD 的位元率（T-157）：後來加的欄位，外掛沒填（舊外掛不認得這一欄）就是不知道
            if (AURALIS_HAS_FIELD(&c, AuralisDeviceCaps, dsdRateCount) && c.dsdRates != nullptr) {
                caps.dsdRates.reserve(static_cast<qsizetype>(c.dsdRateCount));
                for (uint32_t i = 0; i < c.dsdRateCount; ++i) {
                    caps.dsdRates.append(c.dsdRates[i]);
                }
            }
        }
        // 外掛只知道開啟中的裝置（ASIO 不為了問能力另外 init 驅動）：關著時沿用這個裝置上次問到的，
        // 換曲時引擎開裝置前就有能力，不用再為了它重開
        if (caps.rates.isEmpty()) {
            const auto known = m_knownCaps.constFind(channels);
            return known != m_knownCaps.cend() ? *known : DeviceCaps{};
        }
        m_knownCaps.insert(channels, caps);
        return caps;
    }

private:
    QString call(const char* function) const {
        return QStringLiteral("%1 外掛 %2").arg(name(), QLatin1String(function));
    }

    Error failed(AuralisResult result, const char* function) {
        m_lastErrorKind = kindOf(result);
        return Error{fromUtf8(m_api->lastError(m_backend)), 0, call(function)};
    }

    std::shared_ptr<FactoryHandle> m_owner;
    const AuralisOutputBackendApi* m_api;
    AuralisOutputBackend* m_backend;
    AuralisRenderSource m_source{};
    OutputErrorKind m_lastErrorKind = OutputErrorKind::Other;
    /// 每個聲道數最近一次問到、不是空的裝置能力。
    QHash<quint16, DeviceCaps> m_knownCaps;
};

class PluginFactory final : public IOutputBackendFactory {
public:
    PluginFactory(std::shared_ptr<FactoryHandle> handle, PluginOrigin origin)
        : m_handle(std::move(handle)), m_api(m_handle->api->factoryApi),
          m_origin(std::move(origin)) {}

    QString name() const override {
        // 第三方用模組定好的名稱（plugin.json 的名稱，同名時加 id，T-179）
        return m_origin.thirdParty ? m_origin.name : fromUtf8(m_api->name(m_handle->factory));
    }
    QString note() const override { return fromUtf8(m_api->note(m_handle->factory)); }
    bool thirdParty() const override { return m_origin.thirdParty; }

    QList<OutputDevice> devices() override {
        QList<OutputDevice> list;
        const AuralisOutputDevice* devices = nullptr;
        uint32_t count = 0;
        if (m_api->devices(m_handle->factory, &devices, &count) != AURALIS_OK ||
            devices == nullptr || count == 0 ||
            devices->structSize < AURALIS_OUTPUT_DEVICE_MIN_SIZE) {
            return list;
        }
        // 陣列的間距是外掛建置時的結構大小（之後的版本可能在最後加欄位）
        const auto* bytes = reinterpret_cast<const char*>(devices);
        const std::size_t stride = devices->structSize;
        for (uint32_t i = 0; i < count; ++i) {
            const auto* device = reinterpret_cast<const AuralisOutputDevice*>(bytes + i * stride);
            list.append({fromUtf8(device->id), fromUtf8(device->name)});
        }
        return list;
    }

    Result<std::unique_ptr<IOutputBackend>> create(const QString& deviceId) override {
        const QByteArray id = deviceId.toUtf8();
        AuralisOutputBackend* backend = nullptr;
        const AuralisResult result = m_api->create(m_handle->factory, id.constData(), &backend);
        if (result != AURALIS_OK || backend == nullptr) {
            return Error{fromUtf8(m_api->lastError(m_handle->factory)), 0,
                         QStringLiteral("%1 外掛 create").arg(name())};
        }
        return std::unique_ptr<IOutputBackend>(std::make_unique<PluginBackend>(m_handle, backend));
    }

private:
    std::shared_ptr<FactoryHandle> m_handle;
    const AuralisOutputFactoryApi* m_api;
    PluginOrigin m_origin;
};

/// 必要的函式表欄位都不是 NULL（T-179）：核心載入時只檢查了 structSize，第三方外掛可能留空，
/// 呼叫到 NULL 會讓整個程式當掉。deviceCaps 是後來加的選用欄位，不在這裡檢查。
bool hasRequiredFunctions(const AuralisOutputPluginApi& api) {
    const AuralisOutputFactoryApi* f = api.factoryApi;
    const AuralisOutputBackendApi* b = api.backendApi;
    return api.createFactory != nullptr && f != nullptr && b != nullptr && f->destroy != nullptr &&
           f->name != nullptr && f->note != nullptr && f->devices != nullptr &&
           f->create != nullptr && f->lastError != nullptr && b->destroy != nullptr &&
           b->name != nullptr && b->open != nullptr && b->start != nullptr && b->stop != nullptr &&
           b->close != nullptr && b->playbackError != nullptr && b->signalChange != nullptr &&
           b->lastError != nullptr;
}

} // namespace

QString thirdPartyPathName(const QString& name, const QString& id, const QStringList& taken) {
    const QString own = name.trimmed().isEmpty() ? id : name.trimmed();
    if (!taken.contains(own, Qt::CaseInsensitive)) {
        return own;
    }
    return QStringLiteral("%1（%2）").arg(own, id);
}

bool pluginNativeDsd(const AuralisOutputPluginApi& api) {
    return (api.flags & AURALIS_OUTPUT_NATIVE_DSD) != 0;
}

Result<std::shared_ptr<IOutputBackendFactory>>
createPluginFactory(const AuralisOutputPluginApi& api, quintptr window,
                    std::function<void(const QString&)> notice, PluginOrigin origin) {
    if (!hasRequiredFunctions(api)) {
        qCWarning(lcOutPlugin) << "輸出外掛的函式表缺少必要的函式，不註冊這個輸出路徑";
        return Error{QStringLiteral("輸出外掛的函式表不完整"), 0, QStringLiteral("createFactory")};
    }
    auto handle = std::make_shared<FactoryHandle>();
    handle->api = &api;
    handle->notice = std::move(notice);
    AuralisOutputFactoryParams params{};
    params.structSize = sizeof(AuralisOutputFactoryParams);
    params.window = static_cast<uintptr_t>(window);
    params.noticeContext = handle.get();
    params.notice = noticeFromPlugin;
    const AuralisResult result = api.createFactory(&params, &handle->factory);
    if (result != AURALIS_OK || handle->factory == nullptr) {
        // 回錯卻交出了工廠（違反契約）：先釋放再丟掉，和 DSP 的 PluginRateConverter::prepare 一樣
        if (handle->factory != nullptr) {
            api.factoryApi->destroy(handle->factory);
        }
        handle->factory = nullptr;
        qCWarning(lcOutPlugin) << "輸出外掛建立工廠失敗，不註冊這個輸出路徑；錯誤碼" << result;
        return Error{QStringLiteral("輸出外掛建立失敗（錯誤碼 %1）").arg(result), 0,
                     QStringLiteral("createFactory")};
    }
    return std::shared_ptr<IOutputBackendFactory>(
        std::make_shared<PluginFactory>(handle, std::move(origin)));
}

} // namespace auralis::mod::out
