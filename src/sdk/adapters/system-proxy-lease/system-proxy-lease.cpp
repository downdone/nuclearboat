// M21 · sdk/adapters/system-proxy-lease · 宿主与守护复用只读归还判定。缺失记录不等于已核实无租约。
// 验证　tests/sdk/adapters/system-proxy-lease/system-proxy-lease.unit-tests.cpp
#include "system-proxy-lease.hpp"

namespace nuclearboat::sdk::adapters {

RecoveryDecision inspectRecovery(const RecoveryEvidence& evidence) noexcept {
    if (evidence.phase == LeasePhase::NoRecord) {
        return RecoveryDecision::NoLease;
    }
    // 仅有准备记录不能证明曾经写入，即使第三方恰好写成相同设置。
    if (!evidence.bindingVerified ||
        (evidence.phase != LeasePhase::Applying && evidence.phase != LeasePhase::Held &&
         evidence.phase != LeasePhase::Restoring && evidence.phase != LeasePhase::Settled)) {
        return RecoveryDecision::Unconfirmed;
    }
    switch (evidence.settings) {
    case SettingsMatch::Original:
        return RecoveryDecision::AlreadyRestored;
    case SettingsMatch::Planned:
        return evidence.phase == LeasePhase::Settled ? RecoveryDecision::Unconfirmed
                                                     : RecoveryDecision::StillOwned;
    case SettingsMatch::External:
        return RecoveryDecision::ExternalChange;
    default:
        return RecoveryDecision::Unconfirmed;
    }
}

SystemProxyInspection::SystemProxyInspection(RecoveryEvidence& evidence) noexcept
    : evidence_(evidence) {
}

application::LeaseFacts SystemProxyInspection::inspectLease() const noexcept {
    const auto decision = inspectRecovery(evidence_);
    const bool settled =
        decision == RecoveryDecision::NoLease ||
        (evidence_.phase == LeasePhase::Settled && (decision == RecoveryDecision::AlreadyRestored ||
                                                    decision == RecoveryDecision::ExternalChange));
    return {evidence_.endpointReference, settled, evidence_.guardStopped};
}

} // namespace nuclearboat::sdk::adapters
