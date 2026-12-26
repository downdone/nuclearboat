// M15 → M20 · 隔离受管服务。服务停止许可不可用于短时核查。
// 验证 U15、U20、B07。服务代次只在一次启动尝试内有效，失败后也不可复用。
#pragma once
#include "core-inspection-port.hpp"

namespace nuclearboat::sdk::application {
struct ControlIdentity {
    std::uint64_t generation{};
    std::uint16_t controlPort{};
    std::uint16_t httpPort{};
    bool operator==(const ControlIdentity&) const = default;
};

class ControlStopPermit final {
public:
    ControlStopPermit(const ControlStopPermit&) = delete;
    ControlStopPermit& operator=(const ControlStopPermit&) = delete;
    ControlStopPermit(ControlStopPermit&& source) noexcept
        : target_(std::exchange(source.target_, {})) {}
    [[nodiscard]] bool consume(ControlIdentity target) noexcept {
        return std::exchange(target_, {}) == target;
    }

private:
    friend class ControlSession;
    explicit ControlStopPermit(ControlIdentity target) : target_(target) {}
    std::optional<ControlIdentity> target_;
};

enum class ControlResult { Ready, Rejected, Unverified, PortInUse, RecoveryRequired, Finished };

class ControlServicePort {
public:
    virtual ~ControlServicePort() = default;
    [[nodiscard]] virtual CoreInspectionPort& preflight() noexcept = 0;
    [[nodiscard]] virtual ControlResult launch(std::uint64_t generation) = 0;
    [[nodiscard]] virtual std::optional<ControlIdentity> activeService() const noexcept = 0;
    [[nodiscard]] virtual bool ownsController(ControlIdentity target) const noexcept = 0;
    [[nodiscard]] virtual bool listenersAccountedFor(ControlIdentity identity) const noexcept = 0;
    [[nodiscard]] virtual bool stopService(ControlStopPermit permit) noexcept = 0;
};
} // namespace nuclearboat::sdk::application
