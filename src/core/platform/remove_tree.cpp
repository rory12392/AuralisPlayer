#include "platform/remove_tree.h"

#include <QDir>
#include <QFileInfo>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>
#include <winternl.h>

namespace auralis::core {

namespace {

/// 正常的外掛資料夾只有幾層；設上限避免刻意做出的深層資料夾把堆疊用完。
constexpr int kMaxDepth = 256;

// winternl.h 沒有宣告（ntdll 有匯出）
extern "C" NTSYSAPI NTSTATUS NTAPI NtSetInformationFile(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG,
                                                        FILE_INFORMATION_CLASS);
constexpr auto kFileRenameInformation = static_cast<FILE_INFORMATION_CLASS>(10);
// FILE_RENAME_INFO 直接當成 FILE_RENAME_INFORMATION 傳：SDK 改了版面時編譯就失敗
static_assert(offsetof(FILE_RENAME_INFO, RootDirectory) == sizeof(void*) &&
              offsetof(FILE_RENAME_INFO, FileNameLength) == 2 * sizeof(void*) &&
              offsetof(FILE_RENAME_INFO, FileName) == 2 * sizeof(void*) + sizeof(ULONG));

// STATUS_OBJECT_NAME_NOT_FOUND、STATUS_OBJECT_PATH_NOT_FOUND
constexpr NTSTATUS kNameNotFound = static_cast<NTSTATUS>(0xC0000034L);
constexpr NTSTATUS kPathNotFound = static_cast<NTSTATUS>(0xC000003AL);

class Handle {
public:
    explicit Handle(HANDLE handle) : m_handle(handle) {}
    ~Handle() {
        if (valid()) {
            CloseHandle(m_handle);
        }
    }
    Handle(Handle&& other) noexcept : m_handle(other.m_handle) {
        other.m_handle = INVALID_HANDLE_VALUE;
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle& operator=(Handle&&) = delete;

    bool valid() const { return m_handle != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return m_handle; }

private:
    HANDLE m_handle;
};

struct Child {
    std::wstring name;
    bool directory = false;
};

/// 相對於 parent 開 name（空字串＝再開一次 parent 本身）：名稱只在 parent 這個資料夾裡找，
/// 不經過任何路徑字串；name 是連結時開的是連結本身（FILE_OPEN_REPARSE_POINT）。
/// disposition、options 是 NtCreateFile 的（要建新的時候用），預設只開已存在的。
Handle openRelative(HANDLE parent, const std::wstring& name, ACCESS_MASK access, ULONG share,
                    NTSTATUS& status, ULONG disposition = FILE_OPEN, ULONG options = 0) {
    UNICODE_STRING unicode{};
    unicode.Buffer = const_cast<PWSTR>(name.c_str());
    unicode.Length = static_cast<USHORT>(name.size() * sizeof(wchar_t));
    unicode.MaximumLength = unicode.Length;
    OBJECT_ATTRIBUTES attributes{};
    InitializeObjectAttributes(&attributes, &unicode, OBJ_CASE_INSENSITIVE, parent, nullptr);
    IO_STATUS_BLOCK io{};
    HANDLE handle = nullptr;
    status = NtCreateFile(&handle, access | SYNCHRONIZE, &attributes, &io, nullptr, 0, share,
                          disposition,
                          options | FILE_OPEN_REPARSE_POINT | FILE_OPEN_FOR_BACKUP_INTENT |
                              FILE_SYNCHRONOUS_IO_NONALERT,
                          nullptr, 0);
    return Handle(status >= 0 ? handle : INVALID_HANDLE_VALUE);
}

bool notFound(NTSTATUS status) {
    return status == kNameNotFound || status == kPathNotFound;
}

/// 以開著的 handle 為準的屬性（列目錄時看到的之後可能被換掉）；失敗時 false。
bool attributesOf(HANDLE handle, DWORD& attributes) {
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &tag, sizeof(tag))) {
        return false;
    }
    attributes = tag.FileAttributes;
    return true;
}

/// 經由已開啟的 handle 刪除。唯讀屬性用旗標忽略，不另外改屬性（硬連結的其他名稱不受影響）。
bool deleteByHandle(HANDLE handle) {
    FILE_DISPOSITION_INFO_EX ex{};
    ex.Flags = FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS |
               FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE;
    if (SetFileInformationByHandle(handle, FileDispositionInfoEx, &ex, sizeof(ex))) {
        return true;
    }
    // 不支援的檔案系統（FAT 等）：關閉 handle 時才刪
    FILE_DISPOSITION_INFO info{};
    info.DeleteFile = TRUE;
    return SetFileInformationByHandle(handle, FileDispositionInfo, &info, sizeof(info)) != FALSE;
}

/// 列出已開啟的資料夾底下的項目（不含 . 與 ..）。
bool listChildren(HANDLE directory, std::vector<Child>& children) {
    std::vector<std::uint64_t> buffer(8 * 1024); // FILE_ID_BOTH_DIR_INFO 要 8 位元組對齊
    const DWORD bytes = static_cast<DWORD>(buffer.size() * sizeof(std::uint64_t));
    FILE_INFO_BY_HANDLE_CLASS kind = FileIdBothDirectoryRestartInfo;
    for (;;) {
        if (!GetFileInformationByHandleEx(directory, kind, buffer.data(), bytes)) {
            return GetLastError() == ERROR_NO_MORE_FILES;
        }
        kind = FileIdBothDirectoryInfo;
        const auto* cursor = reinterpret_cast<const unsigned char*>(buffer.data());
        for (;;) {
            const auto* entry = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(cursor);
            std::wstring name(entry->FileName, entry->FileNameLength / sizeof(wchar_t));
            if (name != L"." && name != L"..") {
                children.push_back(
                    {std::move(name), (entry->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
            }
            if (entry->NextEntryOffset == 0) {
                break;
            }
            cursor += entry->NextEntryOffset;
        }
    }
}

bool removeEntry(HANDLE parent, const std::wstring& name, int depth) {
    // 不給別人 FILE_SHARE_DELETE：處理底下的項目期間這一層不能被改名或刪掉
    NTSTATUS status = 0;
    const Handle handle = openRelative(parent, name, DELETE | FILE_READ_ATTRIBUTES,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE, status);
    if (!handle.valid()) {
        return notFound(status);
    }
    DWORD attributes = 0;
    if (!attributesOf(handle.get(), attributes)) {
        return false;
    }
    bool ok = true;
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        // 列目錄用另一個 handle 開同一個物件（相對於自己、名稱空白），不經過名稱
        const Handle listing =
            openRelative(handle.get(), std::wstring(), FILE_LIST_DIRECTORY,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, status);
        std::vector<Child> children;
        ok = depth < kMaxDepth && listing.valid() && listChildren(listing.get(), children);
        for (const Child& child : children) {
            // 相對於這一層的 handle 開：這一層之後被設成連結，名稱也只在原本的資料夾裡找
            ok = removeEntry(handle.get(), child.name, depth + 1) && ok;
        }
    }
    return deleteByHandle(handle.get()) && ok;
}

enum class Walk { Ok, Missing, Refused };

/// base 底下的 path 拆成相對的各層；path 不在 base 底下或等於 base 時空的。
QStringList relativeParts(const QString& base, const QString& path) {
    if (base.isEmpty() || path.isEmpty()) {
        return {};
    }
    const QString root = QDir::cleanPath(QFileInfo(base).absoluteFilePath());
    const QString relative =
        QDir(root).relativeFilePath(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    if (relative.isEmpty() || relative == QStringLiteral(".") ||
        relative.startsWith(QStringLiteral("..")) || QDir::isAbsolutePath(relative)) {
        return {};
    }
    return relative.split(QLatin1Char('/'));
}

/// 開 base（照一般路徑），再沿 parts 逐層相對開到最後一層的上一層，handle 放進 chain
/// （chain.back() 就是最後一層的上一層）。中間層是重新解析點時 Refused，不存在時 Missing
/// （create 時直接建成資料夾；base 本身一定要已經存在）。
Walk openParent(const QString& base, const QStringList& parts, std::vector<Handle>& chain,
                bool create = false) {
    const QString root =
        QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(base).absoluteFilePath()));
    Handle first(CreateFileW(root.toStdWString().c_str(), FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!first.valid()) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? Walk::Missing
                                                                              : Walk::Refused;
    }
    chain.push_back(std::move(first));
    for (int i = 0; i + 1 < parts.size(); ++i) {
        NTSTATUS status = 0;
        Handle next =
            openRelative(chain.back().get(), parts[i].toStdWString(), FILE_READ_ATTRIBUTES,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, status,
                         create ? FILE_OPEN_IF : FILE_OPEN, create ? FILE_DIRECTORY_FILE : 0);
        if (!next.valid()) {
            return notFound(status) ? Walk::Missing : Walk::Refused;
        }
        // 中間層是連結：另一邊不是 base 底下的東西
        DWORD attributes = 0;
        if (!attributesOf(next.get(), attributes) ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            return Walk::Refused;
        }
        chain.push_back(std::move(next));
    }
    return Walk::Ok;
}

} // namespace

bool removeTreeNoFollow(const QString& base, const QString& path) {
    const QStringList parts = relativeParts(base, path);
    if (parts.isEmpty()) {
        return false;
    }
    std::vector<Handle> chain;
    const Walk walk = openParent(base, parts, chain);
    if (walk != Walk::Ok) {
        return walk == Walk::Missing;
    }
    return removeEntry(chain.back().get(), parts.last().toStdWString(), 0);
}

qint64 copyFileNoFollow(const QString& base, const QString& source, const QString& to,
                        qint64 maxBytes) {
    const QStringList parts = relativeParts(base, to);
    if (parts.isEmpty()) {
        return -1;
    }
    // 先開來源（只讀、不讓別人寫）：打不開時什麼都不建
    const Handle from(CreateFileW(QDir::toNativeSeparators(source).toStdWString().c_str(),
                                  GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    std::vector<Handle> chain;
    if (!from.valid() || openParent(base, parts, chain, true) != Walk::Ok) {
        return -1;
    }
    // FILE_CREATE：名稱已存在（檔案、資料夾、連結）時失敗，不覆寫也不寫進連結的另一邊
    NTSTATUS status = 0;
    const Handle target =
        openRelative(chain.back().get(), parts.last().toStdWString(), FILE_WRITE_DATA | DELETE, 0,
                     status, FILE_CREATE, FILE_NON_DIRECTORY_FILE);
    if (!target.valid()) {
        return -1;
    }
    std::vector<char> buffer(64 * 1024);
    qint64 total = 0;
    for (;;) {
        DWORD read = 0;
        DWORD written = 0;
        const bool ok = ReadFile(from.get(), buffer.data(), static_cast<DWORD>(buffer.size()),
                                 &read, nullptr) != FALSE;
        if (ok && read == 0) {
            return total;
        }
        total += read;
        if (!ok || total > maxBytes ||
            !WriteFile(target.get(), buffer.data(), read, &written, nullptr) || written != read) {
            deleteByHandle(target.get());
            return -1;
        }
    }
}

bool moveNoFollow(const QString& base, const QString& from, const QString& to) {
    const QStringList fromParts = relativeParts(base, from);
    const QStringList toParts = relativeParts(base, to);
    std::vector<Handle> fromChain;
    std::vector<Handle> toChain;
    if (fromParts.isEmpty() || toParts.isEmpty() ||
        openParent(base, fromParts, fromChain) != Walk::Ok ||
        openParent(base, toParts, toChain) != Walk::Ok) {
        return false;
    }
    NTSTATUS status = 0;
    const Handle source =
        openRelative(fromChain.back().get(), fromParts.last().toStdWString(),
                     DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, status);
    DWORD attributes = 0;
    if (!source.valid() || !attributesOf(source.get(), attributes) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return false;
    }
    // 目標名稱相對於目標上一層開著的 handle（不經過路徑字串）；已存在時不取代
    const std::wstring name = toParts.last().toStdWString();
    const DWORD nameBytes = static_cast<DWORD>(name.size() * sizeof(wchar_t));
    std::vector<std::uint64_t> buffer((sizeof(FILE_RENAME_INFO) + nameBytes) / 8 + 1);
    auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = toChain.back().get();
    info->FileNameLength = nameBytes;
    std::memcpy(info->FileName, name.data(), nameBytes);
    // SetFileInformationByHandle 不收 RootDirectory（實測回 ERROR_INVALID_PARAMETER），直接用
    // NtSetInformationFile；FILE_RENAME_INFO 的版面和 FILE_RENAME_INFORMATION 相同
    IO_STATUS_BLOCK io{};
    return NtSetInformationFile(source.get(), &io, info,
                                static_cast<ULONG>(buffer.size() * sizeof(std::uint64_t)),
                                kFileRenameInformation) >= 0;
}

} // namespace auralis::core
