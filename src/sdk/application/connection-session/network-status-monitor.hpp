// M15 · NetworkStatusMonitor 只读平台状态，不接收代理设置。
// 验证　tests/sdk/application/connection-session/connection-session.unit-tests.cpp、B07
#pragma once

#include <cstdint>
#include <optional>

namespace nuclearboat::sdk::application {

enum class NetworkState { Unknown, Online, Offline };

struct NetworkSample {
    NetworkState state;
    std::uint64_t observedAtMs;
};

class NetworkStatusMonitor {
public:
    virtual ~NetworkStatusMonitor() = default;
    [[nodiscard]] virtual std::optional<NetworkSample> latest() const noexcept = 0;
};

} // namespace nuclearboat::sdk::application
