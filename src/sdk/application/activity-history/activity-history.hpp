// M29 · sdk/application/activity-history · 按实例内的有序采样去重，缺失与零值分开表达。
// 验证　tests/sdk/application/activity-history/activity-history.unit-tests.cpp
#pragma once

#include "network-metrics.hpp"

#include <cstdint>
#include <optional>

namespace nuclearboat::sdk::application {

struct TrafficTotals {
    std::uint64_t uploadBytes;
    std::uint64_t downloadBytes;
};

enum class Accumulation { Recorded, DuplicateOrLate, Overflow };

// 单个 SDK 实例内按 M17 的有序交付聚合。仅提供内存统计，不推断历史完整性。
class ActivityHistory {
public:
    [[nodiscard]] Accumulation recordTraffic(TrafficDelta delta) noexcept;
    [[nodiscard]] std::optional<TrafficTotals> totals() const noexcept;

private:
    std::optional<TrafficDelta> last_;
    std::optional<TrafficTotals> totals_;
};

} // namespace nuclearboat::sdk::application
