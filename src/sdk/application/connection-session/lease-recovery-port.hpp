// M15 → M21、M20 · 只交付绑定与归还事实。系统原值仅由 M21 持有。
// 验证 U15、U21、B07。守护不能构造或消费服务停机授权。
#pragma once
#include "proxy-lease-port.hpp"
#include <cstdint>
#include <optional>
#include <stop_token>
#include <utility>

namespace nuclearboat::sdk::application {
struct LeaseBinding {
    std::uint64_t leaseId{}, generation{}, watchId{};
    std::uint16_t controlPort{}, httpPort{};
    bool operator==(const LeaseBinding&) const = default;
    [[nodiscard]] bool valid() const noexcept {
        return leaseId && generation && watchId && controlPort && httpPort &&
               httpPort != controlPort;
    }
};
enum class Acquisition { Preserved, Held, RecoveryRequired };
enum class ReturnState { Restored, ExternalChange, StillOwned, Unknown };
struct ReturnFacts {
    LeaseBinding binding{};
    ReturnState state{ReturnState::Unknown};
    EndpointReference reference{EndpointReference::Unknown};
    bool settled{};
    bool operator==(const ReturnFacts&) const = default;
};
class LeaseRecoveryPort {
public:
    virtual ~LeaseRecoveryPort() = default;
    [[nodiscard]] virtual Acquisition acquire(LeaseBinding binding, std::stop_token stop) = 0;
    [[nodiscard]] virtual ReturnFacts restore(LeaseBinding binding) = 0;
    [[nodiscard]] virtual ReturnFacts inspectReturn(LeaseBinding binding) = 0;
};
class ReleasedLeasePermit final {
public:
    ReleasedLeasePermit(const ReleasedLeasePermit&) = delete;
    ReleasedLeasePermit& operator=(const ReleasedLeasePermit&) = delete;
    ReleasedLeasePermit(ReleasedLeasePermit&& other) noexcept
        : binding_(std::exchange(other.binding_, {})) {}
    [[nodiscard]] bool consume(LeaseBinding target) noexcept {
        return std::exchange(binding_, {}) == target;
    }

private:
    friend class LeaseRelease;
    explicit ReleasedLeasePermit(LeaseBinding binding) : binding_(binding) {}
    std::optional<LeaseBinding> binding_;
};
class ServiceStopped final {
public:
    [[nodiscard]] LeaseBinding binding() const noexcept { return binding_; }

private:
    friend class LeaseRelease;
    explicit ServiceStopped(LeaseBinding binding) : binding_(binding) {}
    LeaseBinding binding_;
};
class LeasedServicePort {
public:
    virtual ~LeasedServicePort() = default;
    [[nodiscard]] virtual bool stopAfterReturn(ReleasedLeasePermit permit) noexcept = 0;
};
} // namespace nuclearboat::sdk::application
