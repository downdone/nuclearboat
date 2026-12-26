// M15 · sdk/application/connection-session · 仅在不存在待回收资源时完成会话关闭，未明事实阻止关闭。
// 验证　tests/sdk/application/connection-session/connection-session.unit-tests.cpp
#pragma once

#include "error-codes.hpp"
#include "ports/network-status-monitor.hpp"
#include "ports/proxy-core-port.hpp"
#include "ports/proxy-lease-port.hpp"
#include "route-policy.hpp"

#include <optional>
#include <span>

namespace nuclearboat::sdk::application {

// SDK 决策队列独占。默认构造只用于从未装配资源的离线宿主，不能接入外部进程。
class ConnectionSession final {
public:
    ConnectionSession() = default;
    explicit ConnectionSession(const NetworkStatusMonitor& monitor) noexcept;
    [[nodiscard]] std::optional<NetworkSample> networkSample() const noexcept;
    // 借用已装配的窄端口，生命周期由装配者覆盖本会话。
    ConnectionSession(ProxyCorePort& core, SystemProxyLease& lease) noexcept;
    ConnectionSession(const ConnectionSession&) = delete;
    ConnectionSession& operator=(const ConnectionSession&) = delete;

    // 只核查无人持有资源的分支。遇到活动进程、租约或不完整事实，保留恢复入口。
    // 不发 stopPermit，不代替 M26 对其他写入与发布任务的关闭检查。
    [[nodiscard]] bool stopSession() noexcept;

    // 只核查旧实例。当前会话尚未创建，不能借用空会话的 stopSession 当作证据。
    [[nodiscard]] static bool prepareDesktop(PreviousLeaseRecovery& prior);
    [[nodiscard]] static bool canStartDesktop(const SystemProxyLease& prior) noexcept;
    [[nodiscard]] std::optional<foundation::ErrorCode> lastStopFailure() const noexcept;

    // 仅判定候选，无切换副作用。停止之后到达的中断核验不能触发回退。
    [[nodiscard]] std::optional<domain::NodeId>
    assessFallback(NetworkState network, const domain::FallbackPolicy& policy,
                   std::span<const domain::NodeId> eligible,
                   std::span<const domain::FallbackSample> samples) const;

private:
    ProxyCorePort* core_ = nullptr;
    SystemProxyLease* lease_ = nullptr;
    const NetworkStatusMonitor* network_ = nullptr;
    bool stopping_ = false;
    std::optional<foundation::ErrorCode> lastStopFailure_;
};

} // namespace nuclearboat::sdk::application
