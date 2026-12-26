// M15 · 串行核查工作线程中的单次控制服务。该路径无权写入系统代理或发布已连接。
// 验证 U15、B07、原生控制测试。未决释放必须保留同一宿主和端口，不能重放启动。
#pragma once
#include "ports/control-service-port.hpp"
#include "ports/proxy-lease-port.hpp"

namespace nuclearboat::sdk::application {
class ControlSession final {
public:
    ControlSession(ControlServicePort& service, const SystemProxyLease& lease) noexcept
        : service_(service), lease_(lease) {}
    ControlSession(const ControlSession&) = delete;
    ControlSession& operator=(const ControlSession&) = delete;
    [[nodiscard]] ControlResult start();
    [[nodiscard]] bool release() noexcept;
    [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }

private:
    [[nodiscard]] bool releasable(ControlIdentity target) const noexcept;
    ControlServicePort& service_;
    const SystemProxyLease& lease_;
    std::uint64_t generation_{};
    bool attempted_{}, ready_{};
};
} // namespace nuclearboat::sdk::application
