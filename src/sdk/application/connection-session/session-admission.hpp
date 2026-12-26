// M15 · 停止截止由决策队列发布，唯一在途执行者持有启动代次。受理和重放归 M26、M27。
// 验证　connection-session.unit-tests.cpp、application.integration-tests.cpp
#pragma once

#include "error-codes.hpp"
#include "lease-release.hpp"
#include "ports/session-start.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <variant>

namespace nuclearboat::sdk::application {
// 仅接收 M26 已按快照复核的确认范围。无订阅 ID 表示全量，空结果拒绝本次操作。
// true 要求先核实 R1 归还。判定本身不停止会话、不授权写入。
[[nodiscard]] std::optional<bool> removalRequiresStop(std::optional<std::uint64_t> subscriptionId,
                                                      std::span<const std::uint64_t> affected,
                                                      std::optional<std::uint64_t> selected,
                                                      std::optional<std::uint64_t> active,
                                                      bool online) noexcept;

struct SessionRouteFacts {
    LeaseBinding binding{};
    std::uint64_t nodeId{}, activeNodeId{}, catalogRevision{}, runtimeRevision{};
    bool loopbackOwned{}, requestSucceeded{}, held{};
    // 回读端没有缺省模式。未提供证据时即使请求配置模式也不能确认。
    std::optional<ControlMode> routeMode{};
    // 直连须独立观察请求成功和代理零命中。
    std::optional<std::uint64_t> proxyHits{};
};

// plan 无副作用，每次尝试使用递增的服务代次。仅 worker 模式可等待可取消的受控回执。
// inspectRoute 在接管前后独立核实入口、实际出口和请求结果。
// 未尝试写入时 restore 仅检查本代无端口引用，不得改写原设置。
class SessionRuntimePort : public LeaseRecoveryPort, public LeasedServicePort {
public:
    [[nodiscard]] virtual LeaseBinding plan(const SessionStartRequest&) const noexcept = 0;
    [[nodiscard]] virtual SessionRouteFacts inspectRoute(const SessionStartRequest&,
                                                         LeaseBinding) = 0;
    [[nodiscard]] virtual bool guardStopped(ServiceStopped) noexcept = 0;
};

// 每次仅允许一个执行者。启动中由 M26 发取消信号，回执返回后才能从队列调用 stop。
class VerifiedSession final {
public:
    explicit VerifiedSession(SessionRuntimePort& runtime) noexcept : runtime_(runtime) {}
    VerifiedSession(const VerifiedSession&) = delete;
    VerifiedSession& operator=(const VerifiedSession&) = delete;
    [[nodiscard]] SessionStartReceipt start(const SessionStartRequest& request);
    // 无服务可直接确认。归还未明时保留绑定，服务已停时只重试守护退出核实。
    [[nodiscard]] bool stop() noexcept;

private:
    SessionRuntimePort& runtime_;
    std::optional<LeaseRelease> release_;
    std::uint64_t lastGeneration_{};
};

// immediate 只接收常量时间的受控执行者。true 表示已核实运行，false 表示已确认离线。
// 不得绑定进程、网络或系统设置 I/O。正式宿主不提供此执行者。
class SessionAdmission final {
public:
    using Start = std::function<SessionStartReceipt(const SessionStartRequest&)>;
    using Result = std::variant<std::uint64_t, foundation::ErrorCode>;

    explicit SessionAdmission(Start start);
    SessionAdmission(const SessionAdmission&) = delete;
    SessionAdmission& operator=(const SessionAdmission&) = delete;
    void recordStop(std::uint64_t ingressSequence) noexcept;
    [[nodiscard]] bool superseded(std::uint64_t ingressSequence) const noexcept;
    [[nodiscard]] bool available() const noexcept;
    [[nodiscard]] Result start(const SessionStartRequest& request) noexcept;

    [[nodiscard]] std::uint16_t localHttpPort() const noexcept { return localHttpPort_.load(); }

private:
    Start start_;
    std::atomic_uint16_t localHttpPort_{};
    std::atomic_uint64_t stoppedThrough_{};
    std::uint64_t generation_{};
};
} // namespace nuclearboat::sdk::application
