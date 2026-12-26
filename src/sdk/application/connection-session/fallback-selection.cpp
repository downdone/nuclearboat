// M15 · D21.2 本代授权和时效核查，M17 测量，M19 按组内原顺序裁决。验证 U15-10。
#include "fallback-selection.hpp"
#include "latency-batch.hpp"
#include "route-policy.hpp"
#include <algorithm>
#include <set>
#include <string>
namespace nuclearboat::sdk::application {
std::optional<std::uint64_t>
verifiedFallbackCandidate(const FallbackScope& scope, const ActiveExitCheck& checks,
                          std::stop_token stop,
                          std::chrono::steady_clock::time_point* validThrough) noexcept {
    using namespace std::chrono;
    using Time = steady_clock::time_point;
    if (validThrough)
        *validThrough = Time::min();
    if (!scope.enabled || !scope.generation || !scope.catalogRevision || !scope.selected ||
        !scope.active || !checks.monitor || !checks.inspect || !checks.now ||
        !checks.fallbackTargetId || checks.fallbackMaxAge.count() <= 0 || stop.stop_requested())
        return {};
    try {
        const auto selected =
            std::ranges::find(scope.members, scope.selected, &FallbackMember::nodeId);
        if (selected == scope.members.end())
            return {};
        const auto group = scope.group.value_or(selected->groupId);
        std::set<std::uint64_t> ids;
        std::vector<std::uint64_t> candidates;
        for (auto [source, node] : scope.members) {
            if (!source || !node || !ids.insert(node).second)
                return {};
            if (source == group && node != scope.active)
                candidates.push_back(node);
        }
        if (candidates.empty() || !ids.contains(scope.active))
            return {};
        const auto valid = [&] {
            if (stop.stop_requested())
                return false;
            auto network = checks.monitor->latest();
            if (!network || network->state != NetworkState::Online)
                return false;
            auto facts = checks.inspect();
            return facts.processRunning && facts.leaseHeld &&
                   facts.generation == scope.generation && facts.activeNodeId == scope.active &&
                   !stop.stop_requested();
        };
        const auto millis = [](Time time) {
            return static_cast<std::uint64_t>(
                duration_cast<milliseconds>(time.time_since_epoch()).count());
        };
        const auto start = checks.now();
        if (start < Time{})
            return {};
        const auto maxAge = static_cast<std::uint64_t>(checks.fallbackMaxAge.count());
        std::vector<domain::NodeId> order;
        std::vector<domain::FallbackSample> samples;
        std::vector<Time> deadlines(candidates.size());
        const auto groupName = std::to_string(group);
        for (auto node : candidates) {
            order.push_back({std::to_string(node)});
            samples.push_back({order.back(),
                               groupName,
                               scope.generation,
                               checks.fallbackTargetId,
                               0,
                               domain::SamplePurpose::VerifiedFallback,
                               {}});
        }
        // 首轮后仅补测已过期成员一次。整个范围检查有上限，超时不采用未完整检查的排名。
        auto last = start;
        for (int pass = 0; pass < 2; ++pass) {
            for (std::size_t i = 0; i < samples.size(); ++i) {
                const auto now = checks.now();
                if (now < last || now - start >= seconds(15) || !valid())
                    return {};
                auto& sample = samples[i];
                if (pass && now <= deadlines[i])
                    continue;
                sample.latencyMs =
                    probeFallbackNode(checks.fallbackProbe, candidates[i], scope.catalogRevision,
                                      scope.generation, checks.fallbackTargetId, checks.now, stop);
                last = checks.now();
                if (last < now || last - start >= seconds(15))
                    return {};
                sample.sampledAtMs = millis(last);
                // 先比较剩余整毫秒，避免过大的有效期转换为时钟刻度时溢出。
                deadlines[i] =
                    checks.fallbackMaxAge > duration_cast<milliseconds>(Time::max() - last)
                        ? Time::max()
                        : last + checks.fallbackMaxAge;
            }
        }
        if (!valid())
            return {};
        const auto end = checks.now();
        if (end < last || end - start >= seconds(15))
            return {};
        // 领域按毫秒排名。这里先剔除刚越过闭区间、但整毫秒仍相同的样本。
        for (std::size_t i = 0; i < samples.size(); ++i)
            if (end > deadlines[i])
                samples[i].latencyMs.reset();
        const auto chosen = domain::chooseFallback(
            {true, groupName, scope.generation, checks.fallbackTargetId, millis(end), maxAge},
            order, samples);
        if (!chosen || stop.stop_requested())
            return {};
        const auto found = std::ranges::find(order, *chosen);
        if (found != order.end()) {
            const auto index = static_cast<std::size_t>(found - order.begin());
            if (validThrough)
                *validThrough = deadlines[index];
            return candidates[index];
        }
    } catch (...) {
        // 观测端异常不等价于候选可用。
    }
    return {};
}
} // namespace nuclearboat::sdk::application
