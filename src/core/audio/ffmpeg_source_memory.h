#pragma once

// 讓 FFmpeg 從記憶體讀檔案內容的自訂 IO：只給 ffmpeg_source.cpp 用。
#include <auralis/file_content.h>

#include <memory>

extern "C" {
#include <libavformat/avio.h>
}

namespace auralis::core {

/// 一次開檔用的唯讀 AVIOContext，讀取與搜尋都對記憶體，規則和讀檔相同：可以搜尋到結尾之後，
/// 在那裡讀是 AVERROR_EOF。持有內容的一份參考與 AVIOContext 本身。
/// AVFormatContext 只借用 io()，它的關閉與開啟失敗都不會放掉 io()，所以這個物件要活得比它久。
/// 執行緒：和用它的音源相同，同一時間只有一條。
class FfmpegMemoryInput {
public:
    /// content 不能是空指標；FFmpeg 配置不到記憶體時回傳 nullptr。
    static std::unique_ptr<FfmpegMemoryInput> create(std::shared_ptr<const FileContent> content);
    ~FfmpegMemoryInput();

    FfmpegMemoryInput(const FfmpegMemoryInput&) = delete;
    FfmpegMemoryInput& operator=(const FfmpegMemoryInput&) = delete;

    AVIOContext* io() const noexcept { return m_io; }

private:
    explicit FfmpegMemoryInput(std::shared_ptr<const FileContent> content) noexcept;

    static int read(void* opaque, uint8_t* dest, int size) noexcept;
    static int64_t seek(void* opaque, int64_t offset, int whence) noexcept;

    std::shared_ptr<const FileContent> m_content;
    /// 可以大於內容長度（搜尋到結尾之後），不會是負的。
    int64_t m_position = 0;
    AVIOContext* m_io = nullptr;
};

} // namespace auralis::core
