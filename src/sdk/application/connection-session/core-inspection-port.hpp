// M15 → M20 · 独立、无数据入口的内核核查。短时许可只对应一次进程和用途。
// 验证　U15、U20、B07。禁止携带服务代次、凭据、原始配置和平台句柄。
#pragma once
#include <cstdint>
#include <optional>
#include <utility>

namespace nuclearboat::sdk::application {
enum class InspectionPurpose { Version, Preflight, IsolatedStartup };
struct InspectionIdentity {
    std::uint64_t id;
    InspectionPurpose purpose;
    bool operator==(const InspectionIdentity&) const = default;
};
enum class InspectionResult {
    Passed,
    InvalidImage,
    InvalidDirectory,
    CreationFailed,
    InvalidOutput,
    Rejected,
    TimedOut,
    PendingRecovery,
    PortInUse,
    WrongOrder
};

class InspectionStopPermit final {
public:
    InspectionStopPermit(const InspectionStopPermit&) = delete;
    InspectionStopPermit& operator=(const InspectionStopPermit&) = delete;
    InspectionStopPermit(InspectionStopPermit&& other) noexcept
        : identity_(std::exchange(other.identity_, {})) {}
    [[nodiscard]] bool consume(InspectionIdentity target) noexcept {
        return std::exchange(identity_, {}) == target;
    }

private:
    friend class CoreInspection;
    explicit InspectionStopPermit(InspectionIdentity identity) : identity_(identity) {}
    std::optional<InspectionIdentity> identity_;
};

class CoreInspectionPort {
public:
    virtual ~CoreInspectionPort() = default;
    [[nodiscard]] virtual InspectionResult inspect(InspectionPurpose purpose) = 0;
    [[nodiscard]] virtual std::optional<InspectionIdentity> active() const noexcept = 0;
    [[nodiscard]] virtual bool noListeners(InspectionIdentity target) const noexcept = 0;
    [[nodiscard]] virtual bool stop(InspectionStopPermit permit) noexcept = 0;
};
} // namespace nuclearboat::sdk::application
