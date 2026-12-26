// M21 · sdk/adapters/system-proxy-lease · 宿主与守护复用只读归还判定。缺失记录不等于已核实无租约。
// 验证　tests/sdk/adapters/system-proxy-lease/system-proxy-lease.unit-tests.cpp
#pragma once

#include "ports/proxy-lease-port.hpp"

namespace nuclearboat::sdk::adapters {

enum class LeasePhase { Unknown, NoRecord, Prepared, Applying, Held, Restoring, Settled };
enum class SettingsMatch { Unknown, Original, Planned, External };
enum class RecoveryDecision { Unconfirmed, NoLease, AlreadyRestored, StillOwned, ExternalChange };

struct RecoveryEvidence {
    LeasePhase phase = LeasePhase::Unknown;
    SettingsMatch settings = SettingsMatch::Unknown;
    application::EndpointReference endpointReference = application::EndpointReference::Unknown;
    bool bindingVerified = false;
    bool guardStopped = false;
};

// 输入是同一次锁内观察的完整设置匹配分类与租约绑定，不代表任何写入授权。
// NoRecord 仅表示独立记录读取已成功且确认不存在，读失败必须交付 Unknown。
[[nodiscard]] RecoveryDecision inspectRecovery(const RecoveryEvidence& evidence) noexcept;

class SystemProxyInspection final : public application::SystemProxyLease {
public:
    // 借用本次观察槽，装配方在决策队列上更新并保证其寿命覆盖端口。
    explicit SystemProxyInspection(RecoveryEvidence& evidence) noexcept;
    [[nodiscard]] application::LeaseFacts inspectLease() const noexcept override;

private:
    const RecoveryEvidence& evidence_;
};

} // namespace nuclearboat::sdk::adapters
