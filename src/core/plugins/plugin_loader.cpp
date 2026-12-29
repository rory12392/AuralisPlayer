#include "plugins/plugin_loader.h"
#include "plugins/plugin_manager_keys.h"
#include "plugins/plugin_trust.h"

#include <auralis_plugin/dsp.h>
#include <auralis_plugin/output.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>

#include <windows.h>

#include <array>
#include <cstring>

namespace auralis::core {

namespace {

/// C++ 例外在 Windows 上的結構化例外代碼（MSVC）。
constexpr DWORD kCppExceptionCode = 0xE06D7363;

/// 外掛寫進主程式日誌（AuralisHostApi.log）；外掛只在非即時執行緒呼叫。
void AURALIS_CALL hostLog(int32_t level, const char* message) {
    try {
        const QString text = QString::fromUtf8(message != nullptr ? message : "");
        if (level >= AURALIS_LOG_WARNING) {
            qCWarning(lcPlugins).noquote() << text;
        } else if (level == AURALIS_LOG_INFO) {
            qCInfo(lcPlugins).noquote() << text;
        } else {
            qCDebug(lcPlugins).noquote() << text;
        }
    } catch (...) {
        // 例外不得穿過外掛邊界（日誌寫不進去就算了）
    }
}

/// 主程式給外掛的服務表，到程式結束都有效。
const AuralisHostApi kHostApi{sizeof(AuralisHostApi), AURALIS_SDK_ABI_VERSION, hostLog};

/// 呼叫進入點：外掛丟出的 C++ 例外與存取違規都在這裡接住，不讓主程式結束。
/// __try 的函式裡不能有要解構的 C++ 物件，所以單獨一個函式。例外時 *code 是例外代碼。
AuralisResult callEntry(AuralisPluginEntry2Fn entry, const AuralisPluginInfo** info,
                        DWORD* code) noexcept {
    __try {
        return entry(&kHostApi, info);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *code = GetExceptionCode();
        return AURALIS_ERR_EXCEPTION;
    }
}

/// 函式表 table（可以是 NULL）的 structSize 至少 minSize；不夠時回傳原因。
template <typename Table>
QString checkTable(const Table* table, std::size_t minSize, const char* what) {
    if (table == nullptr) {
        return QStringLiteral("外掛沒有提供%1").arg(QString::fromUtf8(what));
    }
    if (table->structSize < minSize) {
        return QStringLiteral("外掛的%1比這一版需要的小，請更新外掛").arg(QString::fromUtf8(what));
    }
    return {};
}

/// 從已開的檔案算 SHA-256；bytes 是讀到的位元組數。讀到超過 maxBytes 就停下來回 false
/// （這時 bytes 大於 maxBytes）。
bool hashHandle(HANDLE file, qint64 maxBytes, QByteArray& out, qint64& bytes) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    std::array<char, 64 * 1024> buffer{};
    bytes = 0;
    for (;;) {
        DWORD read = 0;
        if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
            return false;
        }
        if (read == 0) {
            break;
        }
        bytes += read;
        if (bytes > maxBytes) {
            return false;
        }
        hash.addData(QByteArrayView(buffer.data(), static_cast<qsizetype>(read)));
    }
    out = hash.result().toHex();
    return true;
}

/// 只讀、只讓別人讀（不能寫、不能刪或改名）的方式開檔。
HANDLE openLocked(const QString& path) {
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    return CreateFileW(native.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
}

QString lastErrorText(DWORD error) {
    wchar_t* text = nullptr;
    const DWORD length = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    QString message =
        length > 0 ? QString::fromWCharArray(text, static_cast<qsizetype>(length)) : QString();
    LocalFree(text);
    return QStringLiteral("%1（0x%2）")
        .arg(message.trimmed())
        .arg(static_cast<qulonglong>(error), 8, 16, QLatin1Char('0'));
}

} // namespace

Result<QByteArray> sha256OfFile(const QString& path, qint64 maxBytes, qint64* bytesRead) {
    const HANDLE file = openLocked(path);
    if (file == INVALID_HANDLE_VALUE) {
        return Error{QStringLiteral("讀不到 %1：%2")
                         .arg(QFileInfo(path).fileName(), lastErrorText(GetLastError())),
                     0, QStringLiteral("sha256OfFile")};
    }
    QByteArray hash;
    qint64 bytes = 0;
    const bool ok = hashHandle(file, maxBytes, hash, bytes);
    CloseHandle(file);
    if (bytesRead != nullptr) {
        *bytesRead = bytes;
    }
    if (!ok) {
        return Error{(bytes > maxBytes ? QStringLiteral("%1 超過外掛的大小上限")
                                       : QStringLiteral("讀不到 %1"))
                         .arg(QFileInfo(path).fileName()),
                     0, QStringLiteral("sha256OfFile")};
    }
    return hash;
}

PluginLoadResult loadPluginDll(const QString& dllPath, const QByteArray& expectedSha256) {
    PluginLoadResult result;
    const QString absolute = QDir::cleanPath(QFileInfo(dllPath).absoluteFilePath());
    // 開著檔案直到載入完成：比對過的內容就是載入的內容
    const HANDLE file = openLocked(absolute);
    if (file == INVALID_HANDLE_VALUE) {
        result.reason = QStringLiteral("讀不到外掛的 DLL：%1").arg(lastErrorText(GetLastError()));
        return result;
    }
    QByteArray actual;
    qint64 bytes = 0;
    LARGE_INTEGER size{};
    // 先看大小：超過上限的不必等它算完（在 UI 執行緒），讀的時候也不超過
    const bool sized = GetFileSizeEx(file, &size) != FALSE;
    const bool tooBig = sized && size.QuadPart > kMaxPluginFileBytes;
    if (!sized || tooBig || !hashHandle(file, kMaxPluginFileBytes, actual, bytes)) {
        CloseHandle(file);
        result.reason = tooBig || bytes > kMaxPluginFileBytes
                            ? QStringLiteral("外掛的 DLL %1 超過 %2 MiB，不能載入")
                                  .arg(QFileInfo(absolute).fileName())
                                  .arg(kMaxPluginFileBytes / (1024 * 1024))
                            : QStringLiteral("讀不到外掛的 DLL");
        return result;
    }
    if (expectedSha256.isEmpty() || actual.compare(expectedSha256, Qt::CaseInsensitive) != 0) {
        CloseHandle(file);
        result.kind = PluginLoadResult::Kind::HashMismatch;
        result.reason = QStringLiteral("不是這個版本的官方外掛（檔案不符）");
        return result;
    }
    const std::wstring native = QDir::toNativeSeparators(absolute).toStdWString();
    const HMODULE module = LoadLibraryExW(
        native.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    const DWORD loadError = GetLastError();
    CloseHandle(file);
    if (module == nullptr) {
        result.reason = QStringLiteral("無法載入外掛：%1").arg(lastErrorText(loadError));
        return result;
    }
    const auto entry = reinterpret_cast<AuralisPluginEntry2Fn>(
        reinterpret_cast<void*>(GetProcAddress(module, AURALIS_PLUGIN_ENTRY2_NAME)));
    if (entry == nullptr) {
        // ABI 1 的外掛只匯出舊的進入點：認出來就拒絕，不呼叫它（它交出的是 C++ 物件）
        const bool v1 = GetProcAddress(module, AURALIS_PLUGIN_ENTRY_V1_NAME) != nullptr;
        FreeLibrary(module);
        if (v1) {
            result.kind = PluginLoadResult::Kind::AbiMismatch;
            result.pluginAbi = 1;
            result.reason = QStringLiteral("外掛介面版本 1，這一版需要 %1，請更新外掛")
                                .arg(AURALIS_PLUGIN_ABI_VERSION);
        } else {
            result.reason =
                QStringLiteral("外掛沒有進入點 %1").arg(QLatin1String(AURALIS_PLUGIN_ENTRY2_NAME));
        }
        return result;
    }
    DWORD code = 0;
    const AuralisPluginInfo* info = nullptr;
    const AuralisResult entryResult = callEntry(entry, &info, &code);
    if (entryResult != AURALIS_OK || info == nullptr) {
        FreeLibrary(module);
        if (code == kCppExceptionCode) {
            result.reason = QStringLiteral("外掛初始化時丟出例外");
        } else if (code != 0) {
            result.reason = QStringLiteral("外掛初始化時發生錯誤（0x%1）")
                                .arg(static_cast<qulonglong>(code), 8, 16, QLatin1Char('0'));
        } else if (entryResult == AURALIS_ERR_UNSUPPORTED) {
            // 外掛自己判斷不認得這一版主程式的服務表
            result.kind = PluginLoadResult::Kind::AbiMismatch;
            result.reason = QStringLiteral("外掛不支援這一版主程式的介面，請更新外掛");
        } else if (entryResult != AURALIS_OK) {
            result.reason = QStringLiteral("外掛初始化失敗（錯誤碼 %1）").arg(entryResult);
        } else {
            result.reason = QStringLiteral("外掛初始化失敗");
        }
        return result;
    }
    QString mismatch;
    if (info->structSize < AURALIS_PLUGIN_INFO_MIN_SIZE) {
        mismatch = QStringLiteral("外掛的資訊結構比這一版需要的小，請更新外掛");
    } else if (info->abiVersion != AURALIS_PLUGIN_ABI_VERSION) {
        result.pluginAbi = static_cast<int>(info->abiVersion);
        mismatch = QStringLiteral("外掛介面版本 %1，這一版需要 %2，請更新外掛")
                       .arg(info->abiVersion)
                       .arg(AURALIS_PLUGIN_ABI_VERSION);
    } else {
        mismatch = checkCapability(*info);
    }
    if (!mismatch.isEmpty()) {
        FreeLibrary(module);
        result.kind = PluginLoadResult::Kind::AbiMismatch;
        result.reason = mismatch;
        return result;
    }
    result.kind = PluginLoadResult::Kind::Loaded;
    result.info = info;
    return result;
}

QString checkCapability(const AuralisPluginInfo& info) {
    const char* type = info.type != nullptr ? info.type : "";
    if (std::strcmp(type, AURALIS_PLUGIN_TYPE_OUTPUT) == 0) {
        const auto* api = static_cast<const AuralisOutputPluginApi*>(info.capability);
        QString reason = checkTable(api, AURALIS_OUTPUT_PLUGIN_API_MIN_SIZE, "輸出能力表");
        if (reason.isEmpty()) {
            reason = checkTable(api->factoryApi, AURALIS_OUTPUT_FACTORY_API_MIN_SIZE, "工廠函式表");
        }
        if (reason.isEmpty()) {
            reason = checkTable(api->backendApi, AURALIS_OUTPUT_BACKEND_API_MIN_SIZE, "後端函式表");
        }
        return reason;
    }
    if (std::strcmp(type, AURALIS_PLUGIN_TYPE_DSP) == 0) {
        const auto* api = static_cast<const AuralisDspPluginApi*>(info.capability);
        QString reason = checkTable(api, AURALIS_DSP_PLUGIN_API_MIN_SIZE, "處理能力表");
        // 兩種處理沒提供的那一種是 NULL，不算錯
        if (reason.isEmpty() && api->processor != nullptr) {
            reason = checkTable(api->processor, AURALIS_DSP_PROCESSOR_API_MIN_SIZE, "處理函式表");
        }
        if (reason.isEmpty() && api->rateConverter != nullptr) {
            reason = checkTable(api->rateConverter, AURALIS_RATE_CONVERTER_API_MIN_SIZE,
                                "取樣率轉換函式表");
        }
        return reason;
    }
    return {};
}

} // namespace auralis::core
