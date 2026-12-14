// 效能量測的前置條件（T-199）：大小核的電腦上只挑效能最高的那一類核心，沒有大小核時不綁。
#include "perf_affinity.h"

#include <catch2/catch_test_macros.hpp>

using auralis::test::CpuSetEntry;
using auralis::test::pickPerformanceCores;

TEST_CASE("AC-09-1 量測條件：有大小核時只挑最高的 EfficiencyClass") {
    // i7-14700F 的樣子縮小：P 核 0–3 是 class 1，E 核 4–5 是 class 0
    const std::vector<CpuSetEntry> entries = {
        {256, 0, 0, 1}, {257, 0, 1, 1}, {258, 0, 2, 1},
        {259, 0, 3, 1}, {260, 0, 4, 0}, {261, 0, 5, 0},
    };
    const auto picked = pickPerformanceCores(entries);
    REQUIRE(picked.hybrid);
    REQUIRE(picked.efficiencyClass == 1);
    REQUIRE(picked.cores.size() == 4);
    for (const auto& core : picked.cores) {
        REQUIRE(core.efficiencyClass == 1);
        REQUIRE(core.logicalIndex < 4);
    }
}

TEST_CASE("AC-09-1 量測條件：沒有大小核時不綁定") {
    const std::vector<CpuSetEntry> entries = {{256, 0, 0, 0}, {257, 0, 1, 0}};
    const auto picked = pickPerformanceCores(entries);
    REQUIRE_FALSE(picked.hybrid);
    REQUIRE(picked.cores.empty());
    REQUIRE_FALSE(pickPerformanceCores({}).hybrid);
}
