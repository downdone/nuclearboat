// M29 · sdk/application/activity-history · 按实例内的有序采样去重，缺失与零值分开表达。
// 验证　tests/sdk/application/activity-history/activity-history.unit-tests.cpp
#include "activity-history.hpp"

#include <limits>

namespace nuclearboat::sdk::application {

Accumulation ActivityHistory::recordTraffic(TrafficDelta delta) noexcept {
    if (last_ && (delta.runtimeGeneration < last_->runtimeGeneration ||
                  (delta.runtimeGeneration == last_->runtimeGeneration &&
                   delta.sampleId <= last_->sampleId))) {
        return Accumulation::DuplicateOrLate;
    }
    const auto previous = totals_.value_or(TrafficTotals{});
    constexpr auto maxBytes = std::numeric_limits<std::uint64_t>::max();
    if (delta.uploadBytes > maxBytes - previous.uploadBytes ||
        delta.downloadBytes > maxBytes - previous.downloadBytes) {
        return Accumulation::Overflow;
    }
    totals_ = TrafficTotals{previous.uploadBytes + delta.uploadBytes,
                            previous.downloadBytes + delta.downloadBytes};
    last_ = delta;
    return Accumulation::Recorded;
}

std::optional<TrafficTotals> ActivityHistory::totals() const noexcept {
    return totals_;
}

} // namespace nuclearboat::sdk::application
