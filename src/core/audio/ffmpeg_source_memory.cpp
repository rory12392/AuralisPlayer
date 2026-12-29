#include "audio/ffmpeg_source_memory.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

extern "C" {
#include <libavutil/error.h>
#include <libavutil/mem.h>
}

namespace auralis::core {

namespace {

/// 和 FFmpeg 讀檔用的緩衝一樣大，搜尋時「在緩衝裡移動或重新讀」的選擇才會相同。
constexpr int kBufferBytes = 32768;

} // namespace

FfmpegMemoryInput::FfmpegMemoryInput(std::shared_ptr<const FileContent> content) noexcept
    : m_content(std::move(content)) {}

std::unique_ptr<FfmpegMemoryInput>
FfmpegMemoryInput::create(std::shared_ptr<const FileContent> content) {
    std::unique_ptr<FfmpegMemoryInput> input(new FfmpegMemoryInput(std::move(content)));
    auto* buffer = static_cast<unsigned char*>(av_malloc(kBufferBytes));
    if (buffer == nullptr) {
        return nullptr;
    }
    input->m_io = avio_alloc_context(buffer, kBufferBytes, 0, input.get(), &FfmpegMemoryInput::read,
                                     nullptr, &FfmpegMemoryInput::seek);
    if (input->m_io == nullptr) {
        av_free(buffer);
        return nullptr;
    }
    return input;
}

FfmpegMemoryInput::~FfmpegMemoryInput() {
    if (m_io != nullptr) {
        // FFmpeg 探測時會換掉緩衝，要放的是目前這一塊；avio_context_free 不會放它
        av_freep(&m_io->buffer);
        avio_context_free(&m_io);
    }
}

int FfmpegMemoryInput::read(void* opaque, uint8_t* dest, int size) noexcept {
    auto& self = *static_cast<FfmpegMemoryInput*>(opaque);
    const int64_t left = self.m_content->size() - self.m_position;
    if (left <= 0) {
        return AVERROR_EOF;
    }
    const int count = static_cast<int>(std::min<int64_t>(left, size));
    std::memcpy(dest, self.m_content->data() + self.m_position, static_cast<size_t>(count));
    self.m_position += count;
    return count;
}

int64_t FfmpegMemoryInput::seek(void* opaque, int64_t offset, int whence) noexcept {
    auto& self = *static_cast<FfmpegMemoryInput*>(opaque);
    if (whence == AVSEEK_SIZE) {
        return self.m_content->size();
    }
    // avio_seek 把相對位移換成絕對位置（含溢位檢查）才呼叫，所以只會收到 SEEK_SET
    if (whence != SEEK_SET || offset < 0) {
        return AVERROR(EINVAL);
    }
    self.m_position = offset;
    return offset;
}

} // namespace auralis::core
