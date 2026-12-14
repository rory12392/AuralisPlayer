// 效能量測前綁定效能核心（T-199）；做法與原因見 perf_affinity.h
#include "perf_affinity.h"

#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstdio>

namespace auralis::test {

PerformanceCores pickPerformanceCores(const std::vector<CpuSetEntry>& entries) {
    PerformanceCores result;
    if (entries.empty()) {
        return result;
    }
    const auto [lowest, highest] = std::minmax_element(
        entries.begin(), entries.end(), [](const CpuSetEntry& a, const CpuSetEntry& b) {
            return a.efficiencyClass < b.efficiencyClass;
        });
    if (lowest->efficiencyClass == highest->efficiencyClass) {
        return result;
    }
    result.hybrid = true;
    result.efficiencyClass = highest->efficiencyClass;
    for (const CpuSetEntry& entry : entries) {
        if (entry.efficiencyClass == result.efficiencyClass) {
            result.cores.push_back(entry);
        }
    }
    return result;
}

namespace {

bool readCpuSets(std::vector<CpuSetEntry>& out) {
    ULONG length = 0;
    GetSystemCpuSetInformation(nullptr, 0, &length, GetCurrentProcess(), 0);
    if (length == 0) {
        return false;
    }
    std::vector<unsigned char> buffer(length);
    auto* first = reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buffer.data());
    if (!GetSystemCpuSetInformation(first, length, &length, GetCurrentProcess(), 0)) {
        return false;
    }
    for (ULONG offset = 0; offset < length;) {
        const auto* info =
            reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data() + offset);
        if (info->Size == 0) {
            break;
        }
        if (info->Type == CpuSetInformation) {
            out.push_back({info->CpuSet.Id, info->CpuSet.Group, info->CpuSet.LogicalProcessorIndex,
                           info->CpuSet.EfficiencyClass});
        }
        offset += info->Size;
    }
    return !out.empty();
}

// 全部在同一個處理器群組時用親和性遮罩（和 start /affinity 一樣，T-192 量過的做法）；
// 跨群組時遮罩表達不了，改用行程預設的 CPU set
bool applyBinding(const std::vector<CpuSetEntry>& cores) {
    const bool oneGroup = std::all_of(cores.begin(), cores.end(), [&](const CpuSetEntry& c) {
        return c.group == cores.front().group && c.logicalIndex < sizeof(DWORD_PTR) * 8;
    });
    USHORT group = 0;
    USHORT groupCount = 1;
    const bool processInGroup = GetProcessGroupAffinity(GetCurrentProcess(), &groupCount, &group) &&
                                groupCount == 1 && group == cores.front().group;
    if (oneGroup && processInGroup) {
        DWORD_PTR mask = 0;
        for (const CpuSetEntry& core : cores) {
            mask |= DWORD_PTR{1} << core.logicalIndex;
        }
        return SetProcessAffinityMask(GetCurrentProcess(), mask) != 0;
    }
    std::vector<ULONG> ids;
    for (const CpuSetEntry& core : cores) {
        ids.push_back(core.id);
    }
    return SetProcessDefaultCpuSets(GetCurrentProcess(), ids.data(),
                                    static_cast<ULONG>(ids.size())) != 0;
}

} // namespace

void bindToPerformanceCores() {
    std::vector<CpuSetEntry> entries;
    if (!readCpuSets(entries)) {
        const DWORD error = GetLastError();
        std::printf("perf：警告：讀不到 CPU set 資訊（錯誤 %lu），不綁定，照常量測\n", error);
        std::fflush(stdout);
        return;
    }
    const PerformanceCores picked = pickPerformanceCores(entries);
    if (!picked.hybrid) {
        std::printf("perf：沒有大小核，不綁定\n");
    } else if (!applyBinding(picked.cores)) {
        const DWORD error = GetLastError();
        std::printf("perf：警告：綁定效能核心失敗（錯誤 %lu），照常量測\n", error);
    } else {
        std::printf("perf：綁定 %zu 個效能核心（EfficiencyClass %u）\n", picked.cores.size(),
                    static_cast<unsigned>(picked.efficiencyClass));
    }
    std::fflush(stdout);
}

namespace {

// 測試開始跑之前綁一次；列出測試（ctest 探索）時不會呼叫，輸出不影響探索
class PerfAffinityListener : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;
    void testRunStarting(const Catch::TestRunInfo&) override { bindToPerformanceCores(); }
};

} // namespace

} // namespace auralis::test

CATCH_REGISTER_LISTENER(auralis::test::PerfAffinityListener)
