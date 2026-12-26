// M15 · 每个已尝试写入的租约独立收尾，受理取消不能替代系统值核实。
// 验证 U15、B07、B08。成功移交后同一对象不得再次签发许可。
#pragma once
#include "error-codes.hpp"
#include "ports/lease-recovery-port.hpp"

namespace nuclearboat::sdk::application {
[[nodiscard]] std::optional<foundation::ErrorCode>
recoveryFailure(const ReturnFacts& facts) noexcept;
class LeaseRelease final {
public:
    LeaseRelease(LeaseBinding binding, LeaseRecoveryPort& lease,
                 LeasedServicePort& service) noexcept
        : binding_(binding), lease_(lease), service_(service) {}
    LeaseRelease(const LeaseRelease&) = delete;
    LeaseRelease& operator=(const LeaseRelease&) = delete;
    [[nodiscard]] bool release();
    [[nodiscard]] std::optional<ServiceStopped> confirmation() const noexcept {
        if (stopped_)
            return ServiceStopped(binding_);
        return {};
    }
    [[nodiscard]] const ReturnFacts& observed() const noexcept { return last_; }

private:
    const LeaseBinding binding_;
    LeaseRecoveryPort& lease_;
    LeasedServicePort& service_;
    ReturnFacts last_;
    bool stopped_{};
};
} // namespace nuclearboat::sdk::application
