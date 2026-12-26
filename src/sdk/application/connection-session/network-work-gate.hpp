// M15 · 按单一平台观察时钟收拢未处理通知。验证 U15-10、I6-7。
// 平台突发通知最多保留离线边沿和最后状态，不跳过撤销，也不重放中间恢复。
#pragma once
#include "ports/network-status-monitor.hpp"
namespace nuclearboat::sdk::application {
class NetworkWorkGate final {
public:
    bool accept(NetworkSample sample) noexcept {
        if (latest_ && latest_->observedAtMs >= sample.observedAtMs)
            return false;
        const bool changed = !latest_ || sample.state != latest_->state;
        latest_ = sample;
        if (!changed)
            return false;
        interrupted_ |= sample.state == NetworkState::Offline;
        pending_ = true;
        return true;
    }
    [[nodiscard]] bool pending() const noexcept { return pending_; }
    NetworkState consume() noexcept {
        if (interrupted_) {
            interrupted_ = false;
            pending_ = latest_->state != NetworkState::Offline;
            return NetworkState::Offline;
        }
        pending_ = false;
        return latest_->state;
    }

private:
    std::optional<NetworkSample> latest_;
    bool pending_{};
    bool interrupted_{};
};
} // namespace nuclearboat::sdk::application
