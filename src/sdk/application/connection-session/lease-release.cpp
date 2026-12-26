// M15 · 即使系统值已归还也要独立核实端口引用和记录状态。验证 U15、B07、B08。
// 已停止仅表示本代服务收回，不能替代 M25 等待守护退出。
#include "lease-release.hpp"

namespace nuclearboat::sdk::application {
using foundation::ErrorCode;
std::optional<ErrorCode> recoveryFailure(const ReturnFacts& facts) noexcept {
    if (!facts.binding.valid())
        return ErrorCode::LeaseUnknown;
    switch (facts.state) {
    case ReturnState::ExternalChange:
        return ErrorCode::LeaseConflict;
    case ReturnState::StillOwned:
        return ErrorCode::LeaseStillOwned;
    case ReturnState::Restored:
        if (facts.settled && facts.reference == EndpointReference::Absent)
            return {};
        break;
    case ReturnState::Unknown:
        break;
    }
    return ErrorCode::LeaseUnknown;
}
bool LeaseRelease::release() {
    if (stopped_)
        return true;
    if (!binding_.valid())
        return false;
    last_ = lease_.restore(binding_);
    if (last_.binding != binding_ || !last_.settled ||
        last_.reference != EndpointReference::Absent ||
        (last_.state != ReturnState::Restored && last_.state != ReturnState::ExternalChange))
        return false;
    ReleasedLeasePermit permit(binding_);
    const auto checked = lease_.inspectReturn(binding_);
    if (checked != last_) {
        last_ = checked;
        return false;
    }
    stopped_ = service_.stopAfterReturn(std::move(permit));
    return stopped_;
}
} // namespace nuclearboat::sdk::application
