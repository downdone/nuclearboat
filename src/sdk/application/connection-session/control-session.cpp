// M15 · 与短时进程分开核对服务。R1 两次观察之间任何变化都使本次许可失效。
// 验证 U15 和独立 managed_control 测试。故障时不得尝试其他控制地址。
#include "control-session.hpp"
#include "core-inspection.hpp"
#include <atomic>

namespace nuclearboat::sdk::application {
namespace {
std::atomic<std::uint64_t> nextGeneration{1};
}
ControlResult ControlSession::start() {
    if (attempted_) {
        const auto active = service_.activeService();
        if (!active)
            return service_.preflight().active() ? ControlResult::RecoveryRequired
                                                 : ControlResult::Finished;
        return ready_ && active->generation == generation_ && active->controlPort &&
                       active->httpPort != active->controlPort && service_.ownsController(*active)
                   ? ControlResult::Ready
                   : ControlResult::RecoveryRequired;
    }
    if (service_.activeService() || service_.preflight().active())
        return ControlResult::RecoveryRequired;
    attempted_ = true;
    CoreInspection verification(service_.preflight(), lease_);
    const auto checked = verification.prepare();
    if (checked != InspectionResult::Passed)
        return checked == InspectionResult::PendingRecovery ? ControlResult::RecoveryRequired
                                                            : ControlResult::Rejected;
    const auto facts = lease_.inspectLease();
    if (!facts.neverApplied || !facts.settled || !facts.guardStopped ||
        facts.endpointReference != EndpointReference::Absent)
        return ControlResult::RecoveryRequired;
    generation_ = nextGeneration.fetch_add(1);
    if (!generation_)
        return ControlResult::Rejected;
    const auto result = service_.launch(generation_);
    const auto observed = service_.activeService();
    if (result == ControlResult::Ready && observed && observed->generation == generation_ &&
        observed->controlPort && observed->httpPort != observed->controlPort &&
        service_.ownsController(*observed)) {
        ready_ = true;
        return result;
    }
    if (!release())
        return ControlResult::RecoveryRequired;
    return result == ControlResult::Ready ? ControlResult::Unverified : result;
}

bool ControlSession::releasable(ControlIdentity target) const noexcept {
    const auto facts = lease_.inspectLease();
    return facts.neverApplied && facts.settled && facts.guardStopped &&
           facts.endpointReference == EndpointReference::Absent &&
           service_.listenersAccountedFor(target) && service_.activeService() == target;
}

bool ControlSession::release() noexcept {
    ready_ = false;
    if (!attempted_)
        return !service_.activeService() && !service_.preflight().active();
    if (!CoreInspection(service_.preflight(), lease_).release())
        return false;
    const auto target = service_.activeService();
    if (!target)
        return true;
    if (!generation_ || target->generation != generation_ || !releasable(*target))
        return false;
    ControlStopPermit permit(*target);
    if (!releasable(*target))
        return false;
    return service_.stopService(std::move(permit)) && !service_.activeService();
}
} // namespace nuclearboat::sdk::application
