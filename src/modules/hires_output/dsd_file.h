#pragma once

#include <auralis/file_content.h>
#include <auralis/result.h>

#include <QString>

#include <memory>
#include <utility>

namespace auralis::mod::out {

/// 唯讀開啟的 DSD 檔。只讀取、不修改使用者的音樂檔；開啟期間使用者照常可以搬移或刪除檔案。
/// 執行緒：一個實例只給一個執行緒用（解碼執行緒）。
class DsdFile {
public:
    /// 開不了時回傳給使用者看的原因（找不到檔案、被其他程式使用中…）。
    static Result<std::unique_ptr<DsdFile>> open(const QString& path);
    /// 從已經讀進記憶體的內容建立（不能是空指標），不碰檔案；持有 content 直到解構。
    static std::unique_ptr<DsdFile> fromContent(std::shared_ptr<const FileContent> content);
    ~DsdFile();

    DsdFile(const DsdFile&) = delete;
    DsdFile& operator=(const DsdFile&) = delete;

    /// 開啟當下的檔案長度；解析器以它為上限，檔頭宣告的長度超過時不採信。
    qint64 size() const noexcept { return m_size; }

    /// 從 offset 起讀滿 length 個位元組到 dest；範圍超出檔案、讀不滿或 I/O 錯誤時回傳 false，
    /// 不會讀超過 length。
    bool readAt(qint64 offset, void* dest, qint64 length) noexcept;

private:
    DsdFile(void* handle, qint64 size) noexcept : m_handle(handle), m_size(size) {}
    explicit DsdFile(std::shared_ptr<const FileContent> content) noexcept
        : m_handle(nullptr), m_size(content->size()), m_content(std::move(content)) {}

    /// 從記憶體建立時是 nullptr。
    void* m_handle;
    qint64 m_size;
    /// 從檔案開啟時是空的。
    std::shared_ptr<const FileContent> m_content;
};

} // namespace auralis::mod::out
