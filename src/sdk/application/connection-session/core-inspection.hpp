// M15 · 核查从未接管且无入口的短时进程。验证见 U15 和 B07。
#pragma once
#include "ports/core-inspection-port.hpp"
#include "ports/proxy-lease-port.hpp"

namespace nuclearboat::sdk::application {
class CoreInspection final {
public:
    CoreInspection(CoreInspectionPort& port, const SystemProxyLease& lease) noexcept
        : port_(port), lease_(lease) {}
    [[nodiscard]] InspectionResult prepare();
    [[nodiscard]] InspectionResult run();
    [[nodiscard]] bool release() noexcept;

private:
    [[nodiscard]] InspectionResult attempt(InspectionPurpose purpose);
    CoreInspectionPort& port_;
    const SystemProxyLease& lease_;
};
} // namespace nuclearboat::sdk::application
