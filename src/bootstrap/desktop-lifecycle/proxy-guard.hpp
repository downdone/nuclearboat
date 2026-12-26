// M25 · 独立守护自检与宿主共用 M21 的只读判定。验证见 B13。
#pragma once

#include "startup-lease-inspection.hpp"
#include "system-proxy-lease.hpp"

namespace nuclearboat::bootstrap {

// 仅验证缺失证据不会被误判为已归还，不能作为真实租约检查的结果。
[[nodiscard]] inline bool guardSelfCheck() noexcept {
    return sdk::adapters::inspectRecovery({}) == sdk::adapters::RecoveryDecision::Unconfirmed;
}

// 独立核查只在取得同一把排他锁后执行。参数仅由装配点或临时目录测试提供。
[[nodiscard]] inline bool checkPreviousLease(const std::filesystem::path& root) {
    const sdk::adapters::StartupLeaseInspection owner(root);
    if (!owner)
        return false;
    const auto facts = owner.inspectLease();
    return facts.settled && facts.guardStopped &&
           facts.endpointReference == sdk::application::EndpointReference::Absent;
}
} // namespace nuclearboat::bootstrap
