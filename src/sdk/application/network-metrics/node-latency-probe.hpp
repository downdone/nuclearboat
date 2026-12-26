// M17 · 端点测量结果按任务交付。无代理凭据，不授予换线能力。
// 验证　tests/sdk/application/network-metrics/network-metrics.unit-tests.cpp、B07
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>

namespace nuclearboat::sdk::application {

enum class ProbeMethod { Tcp, Http, Icmp };
enum class ProbePurpose { Manual, Selection, ActiveExit, Fallback };
enum class LatencyStatus { Success, Timeout, Cancelled, Failed, Unavailable };

struct ProbeIdentity {
    std::string nodeId;
    std::uint64_t catalogRevision;
    std::uint64_t batchId;
    std::uint64_t sampleId;
    ProbeMethod method;
    ProbePurpose purpose{ProbePurpose::Manual};
    std::uint64_t generation{};
    std::uint64_t probeTargetId{}; // 只有回退需要复核获授权的探针目标。
    bool operator==(const ProbeIdentity&) const = default;
};

struct LatencyResult {
    ProbeIdentity identity;
    LatencyStatus latencyStatus;
    std::optional<std::uint32_t> latencyMs;
};

// 仅在应用内部为本次任务授权。控制面 HTTP 只需已载入成员的标识。
struct ProbeTarget {
    std::uint64_t nodeId;
    std::string host{};
    std::uint16_t port{};
};
struct ProbeTask {
    ProbeIdentity identity;
    ProbeTarget target;
    std::chrono::steady_clock::time_point deadline;
};
struct ProbeService {
    using Executor = std::function<LatencyResult(const ProbeTask&, std::stop_token)>;
    ProbeMethod method{ProbeMethod::Http};
    Executor execute;
    std::chrono::milliseconds timeout{3000};
    bool allowWhileConnected{};
};

// 装配时冻结方法与执行端的对应关系。工作者只读任务身份，不能重读偏好或尝试另一种方法。
struct ProbeExecutors {
    ProbeService::Executor tcp{}, http{}, icmp{};

    [[nodiscard]] LatencyResult operator()(const ProbeTask& task, std::stop_token stop) const {
        if (stop.stop_requested())
            return {task.identity, LatencyStatus::Cancelled, {}};
        const auto& id = task.identity;
        switch (id.method) {
        case ProbeMethod::Tcp:
            if (tcp && id.purpose == ProbePurpose::Manual)
                return tcp(task, stop);
            break;
        case ProbeMethod::Http:
            if (http)
                return http(task, stop);
            break;
        case ProbeMethod::Icmp:
            if (icmp && id.purpose == ProbePurpose::Manual)
                return icmp(task, stop);
            break;
        }
        return {id, LatencyStatus::Unavailable, {}};
    }
};

// 单次测量的结果通道。无结果与失败必须区分。
class NodeLatencyProbe {
public:
    virtual ~NodeLatencyProbe() = default;
    [[nodiscard]] virtual std::optional<LatencyResult> takeResult() = 0;
};

} // namespace nuclearboat::sdk::application
