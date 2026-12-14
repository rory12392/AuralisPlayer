// 處理器的即時規則（Architecture §8「處理器」）：process() 不配置記憶體，換組、關閉、再開啟也一樣。
// 這個檔案替換整個測試程式的 operator new，只數被監看的執行緒上的配置（照核心即時路徑測試的做法）。
#include "dsp_test_helpers.h"
#include "plugin_processor.h"
#include "plugin_processor_test_helpers.h"

#include <catch2/catch_test_macros.hpp>

#include <windows.h>

#include <atomic>
#include <cstdlib>
#include <new>

namespace {

std::atomic<unsigned long> g_watchedThread{0};
std::atomic<int> g_watchedAllocations{0};

void* allocate(std::size_t size) {
    const unsigned long watched = g_watchedThread.load(std::memory_order_relaxed);
    if (watched != 0 && watched == GetCurrentThreadId()) {
        g_watchedAllocations.fetch_add(1, std::memory_order_relaxed);
    }
    if (void* p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc();
}

} // namespace

void* operator new(std::size_t size) {
    return allocate(size);
}
void* operator new[](std::size_t size) {
    return allocate(size);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

using namespace auralis::test::dsp;

TEST_CASE("即時規則：等化器的 process() 不配置記憶體（換組、關閉、再開啟時也不配置）") {
    EqRig rig(oneBand(EqFilterType::Peak, 1000.0, 6.0), true, 48000);
    auto samples = sine(1000.0, 48000.0, 48000, 2, 0.2);
    const EqValues next = oneBand(EqFilterType::HighShelf, 4000.0, -6.0, 0.7, -3.0);
    const qint64 block = 480;

    g_watchedAllocations.store(0);
    g_watchedThread.store(GetCurrentThreadId());
    for (qint64 start = 0, n = 0; start < 48000; start += block, ++n) {
        // 寫入端（publish、setEnabled）也只動原子變數；這裡和處理器在同一條執行緒，一起被監看
        if (n == 10) {
            rig.shared->publish(next);
        } else if (n == 30) {
            rig.shared->setEnabled(false);
        } else if (n == 60) {
            rig.shared->setEnabled(true);
        }
        if (rig.processor->isActive()) {
            rig.processor->process(samples.data() + start * 2, block, 2);
        }
    }
    g_watchedThread.store(0);
    CHECK(g_watchedAllocations.load() == 0);
}

TEST_CASE("即時規則：外掛處理器的 process() 不配置記憶體（開關、回錯直通時也不配置；T-180）") {
    fakeProcessor().reset();
    auto shared = std::make_shared<PluginProcessorShared>(QStringLiteral("範例增益"));
    PluginProcessor processor(fakeProcessorApi(), shared);
    processor.prepare(auralis::AudioFormat{48000, 24, 32, 2, false, 0});
    auto samples = sine(1000.0, 48000.0, 48000, 2, 0.2);
    const qint64 block = 480;

    g_watchedAllocations.store(0);
    g_watchedThread.store(GetCurrentThreadId());
    for (qint64 start = 0, n = 0; start < 48000; start += block, ++n) {
        // 開關只動原子變數；回錯時處理器記旗標（不碰 Qt）、之後直通
        if (n == 5) {
            shared->setEnabled(true);
        } else if (n == 30) {
            shared->setEnabled(false);
        } else if (n == 40) {
            shared->setEnabled(true);
        } else if (n == 70) {
            fakeProcessor().failProcess = true;
        }
        processor.process(samples.data() + start * 2, block, 2);
    }
    g_watchedThread.store(0);
    fakeProcessor().failProcess = false;
    CHECK(g_watchedAllocations.load() == 0);
    CHECK(fakeProcessor().processes > 0);
    CHECK(shared->failed());
}
