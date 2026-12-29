#pragma once

#include <QtGlobal>

#include <cstddef>
#include <memory>
#include <utility>

namespace auralis {

/// 一個檔案的完整內容，放在一塊唯讀的記憶體裡（US-32 記憶體播放）。
/// 一律以 std::shared_ptr<const FileContent> 傳遞；用它開的音源自己持有一份參考，直到關閉。
/// 執行緒：建立後不變，任何執行緒都能同時讀。
class FileContent {
public:
    /// 接手一塊已經填好的記憶體；data 是空的或 size 是負的時當成空檔。
    /// 用 std::make_unique_for_overwrite<std::byte[]>(n) 配置可以省掉大檔案的清零。
    FileContent(std::unique_ptr<const std::byte[]> data, qint64 size) noexcept
        : m_data(std::move(data)), m_size(m_data && size > 0 ? size : 0) {}

    FileContent(const FileContent&) = delete;
    FileContent& operator=(const FileContent&) = delete;

    /// size() 是 0 時可能是空指標。
    const std::byte* data() const noexcept { return m_data.get(); }
    /// 位元組數。
    qint64 size() const noexcept { return m_size; }

private:
    std::unique_ptr<const std::byte[]> m_data;
    qint64 m_size;
};

} // namespace auralis
