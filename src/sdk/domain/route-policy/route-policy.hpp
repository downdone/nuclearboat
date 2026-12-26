// M19 · 规则预览不改启用引用，回退只采用已授权且确认中断的有效样本。
// 验证　tests/sdk/domain/route-policy/route-policy.unit-tests.cpp
#pragma once

#include "proxy-catalog.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace nuclearboat::sdk::domain {

inline constexpr std::string_view builtinRoutingRules = "MATCH,PROXY\n";

// 仅验证有序规则并返回有效条数。不展开引用、查询域名或向内核交付原文。
[[nodiscard]] std::optional<std::uint32_t> parseRoutingRules(std::string_view source) noexcept;

enum class RuleAction { proxy, direct, reject };
enum class RouteOverride { profile, proxy, direct };
// 场景只选择已有模式，禁止映射回另一个场景或读取系统网络标识。
[[nodiscard]] constexpr bool validSceneMapping(std::size_t scene, unsigned mode) noexcept {
    return scene < 3 && mode <= static_cast<unsigned>(RouteOverride::direct);
}
[[nodiscard]] constexpr std::optional<RouteOverride>
sceneRoute(std::size_t scene, const std::array<RouteOverride, 3>& modes) noexcept {
    if (scene >= modes.size() || !validSceneMapping(scene, static_cast<unsigned>(modes[scene])))
        return {};
    return modes[scene];
}
// 只解析 HTTP(S) 目的主机与裸域名。没有解析服务、文件系统或网络依赖。
[[nodiscard]] std::optional<std::string> routingHost(std::string_view destination);
[[nodiscard]] std::optional<RuleAction> effectiveRoute(RuleAction matched,
                                                       RouteOverride mode) noexcept;
struct RouteDecision {
    std::uint32_t line;
    RuleAction action;
    bool operator==(const RouteDecision&) const = default;
};
[[nodiscard]] std::optional<RouteDecision> evaluateProfile(std::string_view source,
                                                           std::string_view host) noexcept;

// 即使只有一份配置，恢复默认与启用仍是独立引用。未知规则不作预测。
struct RoutingReferences {
    std::string defaultId{"builtin"};
    std::string enabledId{"builtin"};
    std::uint64_t revision{1};
};
enum class FinalRoute { SelectedProxy };
[[nodiscard]] std::optional<FinalRoute> builtinFinalRoute(const RoutingReferences& references,
                                                          std::uint64_t expectedRevision) noexcept;

struct FallbackPolicy {
    bool interruptionConfirmed;
    std::optional<std::string> authorizedGroupId;
    std::uint64_t runtimeGeneration;
    std::uint64_t probeTargetId;
    std::uint64_t nowMs;
    std::uint64_t maxAgeMs;
};

enum class SamplePurpose { Manual, VerifiedFallback };

struct FallbackSample {
    NodeId nodeId;
    std::string groupId;
    std::uint64_t runtimeGeneration;
    std::uint64_t probeTargetId;
    std::uint64_t sampledAtMs;
    SamplePurpose purpose;
    std::optional<std::uint32_t> latencyMs;
};

// 只接收同一代理路径 HTTP 核验方法的样本，不把端点可达解释为代理可用。
// eligible 按授权组原序给出仍有效的身份。无候选时保留原策略。
[[nodiscard]] std::optional<NodeId> chooseFallback(const FallbackPolicy& policy,
                                                   std::span<const NodeId> eligible,
                                                   std::span<const FallbackSample> samples);

} // namespace nuclearboat::sdk::domain
