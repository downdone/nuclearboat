// M33 · sdk/adapters/endpoint-probe · 端点任务只交付首个有效完成结果，失败不携带毫秒值。
// 验证　tests/sdk/adapters/endpoint-probe/endpoint-probe.unit-tests.cpp
#include "endpoint-probe.hpp"

#include <utility>

namespace nuclearboat::sdk::adapters {

EndpointProbe::EndpointProbe(application::ProbeIdentity identity, bool authorized)
    : pending_(std::move(identity)) {
    if (!authorized || pending_->nodeId.empty() ||
        (pending_->method != application::ProbeMethod::Tcp &&
         pending_->method != application::ProbeMethod::Icmp)) {
        finish(*pending_, application::LatencyStatus::Unavailable);
    }
}

void EndpointProbe::finish(const application::ProbeIdentity& identity,
                           application::LatencyStatus status,
                           std::optional<std::uint32_t> latencyMs) {
    if (!pending_ || identity != *pending_) {
        return;
    }
    if (status == application::LatencyStatus::Success && latencyMs.value_or(0) == 0) {
        status = application::LatencyStatus::Failed;
    }
    if (status != application::LatencyStatus::Success) {
        latencyMs.reset();
    }
    result_ = application::LatencyResult{std::move(*pending_), status, latencyMs};
    pending_.reset();
}

std::optional<application::LatencyResult> EndpointProbe::takeResult() {
    return std::exchange(result_, std::nullopt);
}

} // namespace nuclearboat::sdk::adapters
