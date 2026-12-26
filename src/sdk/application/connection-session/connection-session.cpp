// M15 · sdk/application/connection-session · 仅在不存在待回收资源时完成会话关闭，未明事实阻止关闭。
// 验证　tests/sdk/application/connection-session/connection-session.unit-tests.cpp
#include "connection-session.hpp"
#include "latency-batch.hpp"
#include "ports/active-exit-check.hpp"

namespace nuclearboat::sdk::application {

bool confirmExitInterruption(const ActiveExitCheck& check, std::uint64_t generation,
                             std::uint64_t nodeId, std::uint64_t catalogRevision,
                             std::stop_token stop) noexcept {
    if (!check.monitor || !check.inspect)
        return false;
    try {
        std::uint64_t observed{};
        const auto eligible = [&] {
            if (stop.stop_requested())
                return false;
            const auto network = check.monitor->latest();
            if (!network || network->state != NetworkState::Online ||
                network->observedAtMs < observed)
                return false;
            observed = network->observedAtMs;
            const auto facts = check.inspect();
            return !stop.stop_requested() && facts.processRunning && facts.leaseHeld &&
                   facts.generation == generation && facts.activeNodeId == nodeId;
        };
        return verifyActiveExitFailures(check.probe, generation, nodeId, catalogRevision, stop,
                                        check.now, eligible);
    } catch (...) {
        // 端口错误或无法获取事实只表示本次不能确认，禁止将异常文本带到决策队列。
        return false;
    }
}

ConnectionSession::ConnectionSession(const NetworkStatusMonitor& monitor) noexcept
    : network_(&monitor) {
}

std::optional<NetworkSample> ConnectionSession::networkSample() const noexcept {
    return network_ ? network_->latest() : std::nullopt;
}

ConnectionSession::ConnectionSession(ProxyCorePort& core, SystemProxyLease& lease) noexcept
    : core_(&core), lease_(&lease) {
}

bool ConnectionSession::prepareDesktop(PreviousLeaseRecovery& prior) {
    return prior.reconcilePrevious() && canStartDesktop(prior);
}
bool ConnectionSession::canStartDesktop(const SystemProxyLease& prior) noexcept {
    const auto facts = prior.inspectLease();
    return facts.settled && facts.endpointReference == EndpointReference::Absent &&
           facts.guardStopped;
}

bool ConnectionSession::stopSession() noexcept {
    stopping_ = true;
    lastStopFailure_.reset();
    if (!core_ && !lease_) {
        return true;
    }
    // 即使内核已退出，仍需独立确认租约、守护及在途写入。
    const auto lease = lease_->inspectLease();
    const auto core = core_->inspectCore();
    if (core == CoreState::Unknown || !lease.settled ||
        lease.endpointReference == EndpointReference::Unknown) {
        lastStopFailure_ = foundation::ErrorCode::Unconfirmed;
    } else if (lease.endpointReference != EndpointReference::Absent) {
        lastStopFailure_ = foundation::ErrorCode::Conflict;
    } else if (core != CoreState::Idle || !lease.guardStopped) {
        lastStopFailure_ = foundation::ErrorCode::Busy;
    }
    return !lastStopFailure_;
}

std::optional<foundation::ErrorCode> ConnectionSession::lastStopFailure() const noexcept {
    return lastStopFailure_;
}

std::optional<domain::NodeId>
ConnectionSession::assessFallback(NetworkState network, const domain::FallbackPolicy& policy,
                                  std::span<const domain::NodeId> eligible,
                                  std::span<const domain::FallbackSample> samples) const {
    if (stopping_ || network != NetworkState::Online) {
        return std::nullopt;
    }
    // 已装配实时观察时，较早获得的在线样本不能覆盖新的离线或未知事实。
    if (network_) {
        const auto now = networkSample();
        if (!now || now->state != NetworkState::Online)
            return std::nullopt;
    }
    return domain::chooseFallback(policy, eligible, samples);
}

} // namespace nuclearboat::sdk::application
