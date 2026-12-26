// M15 · 只允许无接管能力的装配显式验证回环收发，控制就绪不代表代理已通。
// 验证 U15 和 managed_forwarding。未明释放时由本对象继续持有同一服务，禁止再试。
#pragma once
#include "control-session.hpp"
#include <functional>
#include <memory>

namespace nuclearboat::sdk::application {
enum class ForwardingResult { Passed, Failed, PortsExhausted, RecoveryRequired };
class LoopbackForwarding final {
public:
    using Create = std::function<std::unique_ptr<ControlServicePort>(unsigned)>;
    using Probe = std::function<bool(std::uint16_t)>;
    explicit LoopbackForwarding(const SystemProxyLease& lease) : lease_(lease) {}
    [[nodiscard]] ForwardingResult verify(const Create& create, const Probe& probe);
    [[nodiscard]] bool release() noexcept;

private:
    const SystemProxyLease& lease_;
    std::unique_ptr<ControlServicePort> service_;
    std::unique_ptr<ControlSession> session_;
};
} // namespace nuclearboat::sdk::application
