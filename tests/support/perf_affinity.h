// 效能量測前把測試行程綁到效能最高的核心（T-199）。
// 大小核的 CPU（例 i7-14700F）上，沒有前景視窗的測試行程常被排到效能核心以外，
// 以毫秒為門檻的量測（AC-09-1 搜尋）會慢 2–3 倍；綁到最高的 EfficiencyClass 後才量得準。
// 連結 perf_affinity.cpp 的測試執行檔在 Catch2 開始跑測試時自動綁定一次（事件 listener），
// 失敗只印警告、照常跑，不讓測試失敗。
#pragma once

#include <cstdint>
#include <vector>

namespace auralis::test {

// 一個邏輯處理器的 CPU set 資訊（取自 GetSystemCpuSetInformation）
struct CpuSetEntry {
    std::uint32_t id = 0;
    std::uint16_t group = 0;
    std::uint8_t logicalIndex = 0;
    std::uint8_t efficiencyClass = 0;
};

struct PerformanceCores {
    bool hybrid = false;              // 有兩種以上的 EfficiencyClass
    std::uint8_t efficiencyClass = 0; // 挑中的那一類（最高）
    std::vector<CpuSetEntry> cores;   // hybrid 時是最高那一類的處理器，否則空
};

// 純邏輯，可單獨測：只有一種 EfficiencyClass（沒有大小核）時 hybrid=false、不挑
PerformanceCores pickPerformanceCores(const std::vector<CpuSetEntry>& entries);

// 讀系統資訊並綁定，印一行結果
void bindToPerformanceCores();

} // namespace auralis::test
