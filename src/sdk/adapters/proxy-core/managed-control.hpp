// M20 · 隔离控制与可选回环 HTTP 候选，密钥和系统资源由状态对象独占。验证见 managed_control 和 U20。
// 单一核查工作线程持有至 M15 确认释放。用户计划只在显式工厂内构建，无系统写入。
#pragma once
#include "ports/control-selection-port.hpp"
#include "ports/lease-recovery-port.hpp"
#include "ports/managed-route-plan.hpp"
#include "ports/node-latency-probe.hpp"
#include <filesystem>
#include <memory>

namespace nuclearboat::sdk::adapters {
namespace control {
struct Channel;
}
class ManagedControl final : public application::ControlServicePort,
                             public application::ControlSelectionPort,
                             public application::LeasedServicePort {
public:
    explicit ManagedControl(const std::filesystem::path& emptyRoot);
    [[nodiscard]] static std::unique_ptr<ManagedControl>
    forRouting(const std::filesystem::path& emptyRoot, const application::ManagedRoutePlan& plan,
               const application::ReadMemberCredentials& read, std::uint16_t httpPort = 0);
    // 只在控制所属线程签发，返回的执行端可在 M17 的工作者上使用；失效后不拉起服务。
    [[nodiscard]] application::ProbeService::Executor httpProbe(std::uint16_t targetPort) const;
    // 只核验本代当前上游，不能用手动测速任务或旧代次代替。
    [[nodiscard]] application::ProbeService::Executor
    activeExitProbe(std::uint16_t targetPort) const;
    // 仅供持有独立目标授权的回退核验，候选必须在本代已确认的计划中。
    [[nodiscard]] application::ProbeService::Executor fallbackProbe(std::uint16_t targetPort,
                                                                    std::uint64_t targetId) const;
    [[nodiscard]] bool bindLease(application::LeaseBinding binding) noexcept;
    [[nodiscard]] bool stopAfterReturn(application::ReleasedLeasePermit permit) noexcept override;
    ~ManagedControl() override;
    ManagedControl(const ManagedControl&) = delete;
    ManagedControl& operator=(const ManagedControl&) = delete;
    [[nodiscard]] application::CoreInspectionPort& preflight() noexcept override;
    [[nodiscard]] application::ControlResult launch(std::uint64_t generation) override;
    [[nodiscard]] std::optional<application::ControlIdentity>
    activeService() const noexcept override;
    [[nodiscard]] bool
    listenersAccountedFor(application::ControlIdentity identity) const noexcept override;
    [[nodiscard]] bool ownsController(application::ControlIdentity target) const noexcept override;
    [[nodiscard]] bool stopService(application::ControlStopPermit permit) noexcept override;

    [[nodiscard]] std::optional<application::ControlSelection>
    readSelection(application::ControlIdentity target) override;
    [[nodiscard]] application::WriteResponse
    changeSelection(application::ControlIdentity target,
                    const application::ControlChange& change) override;

private:
    friend class LocalProxyRuntime;
    [[nodiscard]] control::Channel desktopChannel() const;
    [[nodiscard]] static std::unique_ptr<ManagedControl>
    createService(const std::filesystem::path& directory, const application::ManagedRoutePlan& plan,
                  const application::ReadMemberCredentials& read, std::uint16_t httpPort);
    [[nodiscard]] application::ProbeService::Executor
    bindHttpProbe(std::uint16_t targetPort, application::ProbePurpose purpose,
                  std::uint64_t targetId = 0) const;
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace nuclearboat::sdk::adapters
