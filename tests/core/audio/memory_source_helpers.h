#pragma once

// 從檔案與從記憶體開同一份內容，比對格式、長度、樣本與錯誤（US-32）。核心與 OUT 的測試共用。

#include <auralis/audio_source.h>

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QFile>

#include <crtdbg.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>

namespace auralis::test {

inline std::shared_ptr<const FileContent> contentOf(const QByteArray& bytes) {
    auto data = std::make_unique_for_overwrite<std::byte[]>(static_cast<size_t>(bytes.size()));
    if (!bytes.isEmpty()) {
        std::memcpy(data.get(), bytes.constData(), static_cast<size_t>(bytes.size()));
    }
    return std::make_shared<const FileContent>(std::move(data), bytes.size());
}

inline QByteArray fileBytes(const QString& path) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

/// 一次開檔看得到的全部結果；開不了或讀到一半出錯時 error 是「呼叫｜訊息｜代碼」。
struct SourceOutcome {
    bool opened = false;
    std::string error;
    AudioFormat format;
    qint64 length = -1;
    QByteArray samples;
};

inline std::string describeError(const Error& error) {
    return (error.call + QStringLiteral("｜") + error.message + QStringLiteral("｜") +
            QString::number(error.hresult))
        .toStdString();
}

/// 從目前位置讀到結尾或出錯為止。
inline void drainInto(IAudioSource& source, SourceOutcome& out) {
    constexpr qint64 kChunk = 1000;
    QByteArray buffer(kChunk * source.format().bytesPerFrame(), '\0');
    for (;;) {
        const auto got = source.read(reinterpret_cast<std::byte*>(buffer.data()), kChunk);
        if (!got) {
            out.error = describeError(got.error());
            return;
        }
        if (got.value() == 0) {
            return;
        }
        out.samples.append(buffer.constData(), got.value() * source.format().bytesPerFrame());
    }
}

inline SourceOutcome outcomeOf(Result<std::unique_ptr<IAudioSource>>& result) {
    SourceOutcome out;
    out.opened = result.hasValue();
    if (!out.opened) {
        out.error = describeError(result.error());
        return out;
    }
    out.format = result.value()->format();
    out.length = result.value()->lengthFrames();
    drainInto(*result.value(), out);
    return out;
}

inline void checkSame(const SourceOutcome& file, const SourceOutcome& memory) {
    CHECK(memory.opened == file.opened);
    CHECK(memory.error == file.error);
    CHECK(memory.format == file.format);
    CHECK(memory.length == file.length);
    CHECK(memory.samples.size() == file.samples.size());
    CHECK((memory.samples == file.samples));
}

/// 開 path 與它的內容，兩邊的結果要完全相同；回傳從檔案開的結果。
inline SourceOutcome checkSameOpen(ISourceFactory& factory, const QString& path) {
    auto fromFile = factory.open(path);
    auto fromMemory = factory.openContent(path, contentOf(fileBytes(path)));
    const SourceOutcome file = outcomeOf(fromFile);
    checkSame(file, outcomeOf(fromMemory));
    return file;
}

/// 整首相同之後，再跳到開頭、中間、結尾前，之後的樣本也要相同。
inline void checkSameWithSeeks(ISourceFactory& factory, const QString& path) {
    REQUIRE(factory.acceptsContent());
    auto fromFile = factory.open(path);
    auto fromMemory = factory.openContent(path, contentOf(fileBytes(path)));
    const SourceOutcome whole = outcomeOf(fromFile);
    checkSame(whole, outcomeOf(fromMemory));
    REQUIRE(whole.opened);
    REQUIRE(whole.error.empty());
    REQUIRE(fromMemory.hasValue());
    const qint64 frames = whole.samples.size() / whole.format.bytesPerFrame();
    REQUIRE(frames > 0);
    for (const qint64 target : {qint64{0}, frames / 2, std::max<qint64>(0, frames - 100)}) {
        INFO("跳到 " << target);
        const auto a = fromFile.value()->seek(target);
        const auto b = fromMemory.value()->seek(target);
        REQUIRE(a.hasValue());
        REQUIRE(b.hasValue());
        CHECK(a.value() == b.value());
        SourceOutcome fileRest;
        SourceOutcome memoryRest;
        drainInto(*fromFile.value(), fileRest);
        drainInto(*fromMemory.value(), memoryRest);
        CHECK(fileRest.samples.size() > 0);
        CHECK(memoryRest.error == fileRest.error);
        CHECK((memoryRest.samples == fileRest.samples));
    }
}

/// 偵錯 CRT 目前還沒釋放的區塊數與位元組數（FFmpeg、Qt 的偵錯 DLL 和測試共用同一個 CRT 堆積）。
/// 發佈建置沒有這個功能，兩個都是 0。
struct HeapUse {
    size_t blocks = 0;
    size_t bytes = 0;
};

inline HeapUse heapUse() {
#ifdef _DEBUG
    _CrtMemState state{};
    _CrtMemCheckpoint(&state);
    return {state.lCounts[_NORMAL_BLOCK], state.lSizes[_NORMAL_BLOCK]};
#else
    return {};
#endif
}

} // namespace auralis::test
