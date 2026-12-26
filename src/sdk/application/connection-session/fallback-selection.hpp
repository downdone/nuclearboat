// M15 · 以原选择确定授权范围，核验期间不修改出口。验证 U15、U17、U19。
#pragma once
#include "ports/active-exit-check.hpp"
#include <chrono>
#include <optional>
#include <vector>
namespace nuclearboat::sdk::application {
struct FallbackMember {
    std::uint64_t groupId{}, nodeId{};
};
struct FallbackScope {
    std::uint64_t generation{}, catalogRevision{}, selected{}, active{};
    bool enabled{};
    std::optional<std::uint64_t> group{};
    std::vector<FallbackMember> members{};
};
// 仅在独立确认中断后调用。返回的候选不构成切线许可，提交前需复核当前范围与身份。
// validThrough 是所选样本的有效截止时刻（含），无候选时置为最小值。
[[nodiscard]] std::optional<std::uint64_t>
verifiedFallbackCandidate(const FallbackScope& scope, const ActiveExitCheck& checks,
                          std::stop_token stop,
                          std::chrono::steady_clock::time_point* validThrough = nullptr) noexcept;
} // namespace nuclearboat::sdk::application
