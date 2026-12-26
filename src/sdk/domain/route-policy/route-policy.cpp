// M19 · 逐行校验路由规则，独立判断启用配置和授权回退，不执行网络请求。
// 验证　tests/sdk/domain/route-policy/route-policy.unit-tests.cpp
#include "route-policy.hpp"

#include <charconv>
#include <string_view>
#include <unordered_map>

namespace nuclearboat::sdk::domain {

std::optional<std::string> routingHost(std::string_view destination) {
    if (destination.empty() || destination.size() > 4096)
        return {};
    for (const unsigned char ch : destination)
        if (ch <= 0x20 || ch == 0x7f || ch == '\\')
            return {};
    const auto lower = [](std::string_view s) {
        std::string value{s};
        for (auto& c : value)
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c + ('a' - 'A'));
        return value;
    };
    const auto delim = destination.find("://");
    if (delim != destination.npos) {
        if (delim > 5)
            return {};
        const auto scheme = lower(destination.substr(0, delim));
        if (scheme != "https" && scheme != "http")
            return {};
        destination.remove_prefix(delim + 3);
        destination = destination.substr(0, destination.find_first_of("/?#"));
        // 不允许带凭据的 URL 或编码主机，避免将另一段文字误判为主机名。
        if (destination.find_first_of("@%") != destination.npos)
            return {};
        const auto colon = destination.find(':');
        if (colon != destination.npos) {
            const auto port = destination.substr(colon + 1);
            unsigned number{};
            const auto end = port.data() + port.size();
            const auto parsed = std::from_chars(port.data(), end, number);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !number || number > 65535)
                return {};
            destination = destination.substr(0, colon);
        }
    }
    if (destination.ends_with('.'))
        destination.remove_suffix(1);
    if (!validRoutingDomain(destination))
        return {};
    return lower(destination);
}

std::optional<RuleAction> effectiveRoute(RuleAction matched, RouteOverride mode) noexcept {
    if (matched != RuleAction::direct && matched != RuleAction::proxy &&
        matched != RuleAction::reject)
        return {};
    switch (mode) {
    case RouteOverride::profile:
        return matched;
    case RouteOverride::proxy:
        return RuleAction::proxy;
    case RouteOverride::direct:
        return RuleAction::direct;
    }
    return {};
}

std::optional<std::uint32_t> parseRoutingRules(std::string_view source) noexcept {
    if (source.empty() || source.size() > 32 * 1024)
        return {};
    std::uint32_t count{};
    while (!source.empty()) {
        if (++count > 512)
            return {};
        const auto newline = source.find('\n');
        auto line = source.substr(0, newline);
        if (newline == source.npos) {
            source = {};
        } else {
            source.remove_prefix(newline + 1);
            if (line.ends_with('\r'))
                line.remove_suffix(1);
        }
        const auto comma = line.rfind(',');
        if (comma == line.npos)
            return {};
        const auto action = line.substr(comma + 1);
        if (action != "DIRECT" && action != "REJECT" && action != "PROXY")
            return {};
        const auto condition = line.substr(0, comma);
        // MATCH 一旦出现必须结束，不允许后续规则被静默遮蔽。
        if (condition == "MATCH") {
            if (!source.empty())
                return {};
            return count;
        }
        const auto split = condition.find(',');
        const auto kind = condition.substr(0, split);
        if (split == condition.npos || (kind != "DOMAIN" && kind != "DOMAIN-SUFFIX") ||
            !validRoutingDomain(condition.substr(split + 1)))
            return {};
    }
    return {};
}

std::optional<RouteDecision> evaluateProfile(std::string_view source,
                                             std::string_view host) noexcept {
    // 先校验完整文件。即使首条命中也不能启用尾部残缺的计划。
    if (!parseRoutingRules(source) || !validRoutingDomain(host))
        return {};
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    for (std::uint32_t line = 1; !source.empty(); ++line) {
        const auto end = source.find('\n');
        auto rule = source.substr(0, end);
        source = end == source.npos ? std::string_view{} : source.substr(end + 1);
        if (rule.ends_with('\r'))
            rule.remove_suffix(1);
        const auto comma = rule.rfind(',');
        const auto condition = rule.substr(0, comma);
        if (condition != "MATCH") {
            const auto domain = condition.substr(condition.find(',') + 1);
            if (host.size() < domain.size())
                continue;
            const auto offset = host.size() - domain.size();
            if (offset && (!condition.starts_with("DOMAIN-SUFFIX,") || host[offset - 1] != '.'))
                continue;
            bool same = true;
            for (std::size_t i = 0; i < domain.size(); ++i)
                if (lower(host[offset + i]) != lower(domain[i])) {
                    same = false;
                    break;
                }
            if (!same)
                continue;
        }
        const auto action = rule.substr(comma + 1);
        return RouteDecision{line, action == "PROXY"    ? RuleAction::proxy
                                   : action == "DIRECT" ? RuleAction::direct
                                                        : RuleAction::reject};
    }
    return {};
}

std::optional<FinalRoute> builtinFinalRoute(const RoutingReferences& references,
                                            std::uint64_t expectedRevision) noexcept {
    if (references.enabledId != "builtin" || references.revision != 1 ||
        expectedRevision != references.revision)
        return {};
    return FinalRoute::SelectedProxy;
}

std::optional<NodeId> chooseFallback(const FallbackPolicy& policy, std::span<const NodeId> eligible,
                                     std::span<const FallbackSample> samples) {
    if (!policy.interruptionConfirmed || !policy.runtimeGeneration || !policy.probeTargetId ||
        !policy.authorizedGroupId || policy.authorizedGroupId->empty()) {
        return std::nullopt;
    }

    // 同一时刻互相冲突的回包不能按到达顺序决定选线，较新的超时也会淘汰旧成功。
    struct Latest {
        std::uint64_t sampledAtMs;
        std::optional<std::uint32_t> latencyMs;
    };
    std::unordered_map<std::string_view, Latest> latest;
    for (const auto& sample : samples) {
        if (sample.purpose != SamplePurpose::VerifiedFallback ||
            sample.groupId != *policy.authorizedGroupId ||
            sample.runtimeGeneration != policy.runtimeGeneration ||
            sample.probeTargetId != policy.probeTargetId || sample.sampledAtMs > policy.nowMs ||
            policy.nowMs - sample.sampledAtMs > policy.maxAgeMs) {
            continue;
        }
        Latest current{sample.sampledAtMs, sample.latencyMs};
        auto [it, inserted] = latest.try_emplace(sample.nodeId.value, current);
        auto& last = it->second;
        if (!inserted && current.sampledAtMs > last.sampledAtMs) {
            last = current;
        } else if (current.sampledAtMs == last.sampledAtMs && current.latencyMs != last.latencyMs) {
            last.latencyMs.reset();
        }
    }
    std::optional<std::uint32_t> bestMs;
    std::optional<NodeId> best;
    for (const auto& id : eligible) {
        const auto it = latest.find(id.value);
        if (id.value.empty() || it == latest.end()) {
            continue;
        }
        const auto latencyMs = it->second.latencyMs;
        if (latencyMs && *latencyMs > 0 && (!bestMs || *latencyMs < *bestMs)) {
            bestMs = latencyMs;
            best = id;
        }
    }
    return best;
}

} // namespace nuclearboat::sdk::domain
