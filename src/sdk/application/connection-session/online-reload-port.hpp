// M15 → M20 · 仅允许对既有服务预检和条件替换完整受管计划。验证 U15、I6-4、I6-8。
#pragma once

#include "lease-recovery-port.hpp"
#include "managed-route-plan.hpp"

#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace nuclearboat::sdk::application {
// 固定保留域名只用于核对策略，不向公网解析。受控对端报告独立观察的命中行和目标。
inline constexpr std::string_view routingProbeDomain = "profile-probe.invalid";
struct OnlineReloadFacts {
    LeaseBinding binding{};
    std::uint64_t catalogRevision{}, runtimeRevision{}, builtinRevision{};
    std::uint64_t selectedId{}, activeNodeId{};
    std::vector<std::uint64_t> memberIds{};
    bool loopbackOwned{}, held{}, ruleMode{}, rejectFirst{}, globalSelectsGroup{};
    bool finalMatchSelectsGroup{}, requestSucceeded{}, stopped{};
    // 观察值缺失不能解释为已读回内置规则。
    std::uint64_t activeProfileId{};
    std::string routingRules{};
    std::uint32_t probeRuleLine{};
    std::string probeAction{};
    std::optional<ControlMode> routeMode{};
    // 仅经代理的探测报告实际命中节点，直连或拒绝时为零。
    std::uint64_t probeNodeId{};
    // 单次入口探测对应的代理命中次数。直连未观测到该数值时不能确认。
    std::optional<std::uint64_t> proxyHits{};
    // 仅本机显式代理使用。已鉴权回读完整规则、成员、选择及监听，不表示远端已可达。
    bool localControlVerified{};
};

class OnlineReloadPort {
public:
    virtual ~OnlineReloadPort() = default;
    [[nodiscard]] virtual OnlineReloadFacts inspectReload(std::stop_token stop) = 0;
    [[nodiscard]] virtual bool preflightReload(LeaseBinding binding, const ManagedRoutePlan& plan,
                                               std::stop_token stop) = 0;
    // 核实服务与当前计划仍匹配才可替换。不得重建服务、重取租约或保存计划引用。
    [[nodiscard]] virtual bool writeReload(LeaseBinding binding, const ManagedRoutePlan& expected,
                                           const ManagedRoutePlan& replacement,
                                           std::stop_token stop) = 0;
};
} // namespace nuclearboat::sdk::application
