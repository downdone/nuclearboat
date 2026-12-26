// M31 · sdk/adapters/network-status · 按观察身份去重，取消或过期的通知不改变联网判断。
// 验证　tests/sdk/adapters/network-status/network-status.unit-tests.cpp
#include "network-status.hpp"

namespace nuclearboat::sdk::adapters {

NetworkStatus::NetworkStatus(std::uint64_t subscriptionId) noexcept
    : subscriptionId_(subscriptionId) {
}

bool NetworkStatus::observe(std::uint64_t subscriptionId, application::NetworkSample sample) {
    if (subscriptionId_ != subscriptionId ||
        (latest_ && sample.observedAtMs <= latest_->observedAtMs)) {
        return false;
    }
    const bool changed = !latest_ || latest_->state != sample.state;
    latest_ = sample;
    return changed;
}

std::optional<application::NetworkSample> NetworkStatus::latest() const noexcept {
    return latest_;
}

void NetworkStatus::cancel() noexcept {
    subscriptionId_.reset();
    latest_.reset();
}

} // namespace nuclearboat::sdk::adapters
