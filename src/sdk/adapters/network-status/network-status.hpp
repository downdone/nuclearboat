// M31 · sdk/adapters/network-status · 按观察身份去重，取消或过期的通知不改变联网判断。
// 验证　tests/sdk/adapters/network-status/network-status.unit-tests.cpp
#pragma once

#include "ports/network-status-monitor.hpp"

#include <cstdint>
#include <optional>

namespace nuclearboat::sdk::adapters {

// 每次订阅创建一个观察对象。平台回调以订阅身份在同一队列交付。
class NetworkStatus final : public application::NetworkStatusMonitor {
public:
    explicit NetworkStatus(std::uint64_t subscriptionId) noexcept;
    // 返回是否需要派发变化。重复状态仍推进观察时间，防止旧事件覆盖。
    [[nodiscard]] bool observe(std::uint64_t subscriptionId, application::NetworkSample sample);
    [[nodiscard]] std::optional<application::NetworkSample> latest() const noexcept override;
    void cancel() noexcept;

private:
    std::optional<std::uint64_t> subscriptionId_;
    std::optional<application::NetworkSample> latest_;
};

} // namespace nuclearboat::sdk::adapters
