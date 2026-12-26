// M17 · 单写者按用途冻结一批任务。回包身份必须等于发出的样本，取消不提前归还名额。
// 验证　network-metrics.unit-tests.cpp、B05
#pragma once
#include "ports/node-latency-probe.hpp"
#include <map>
#include <vector>

namespace nuclearboat::sdk::application {
struct ProbePlan {
    std::uint64_t catalogRevision;
    std::uint64_t batchId;
    ProbeMethod method;
    std::vector<ProbeTarget> targets;
    ProbePurpose purpose{ProbePurpose::Manual};
    std::uint64_t generation{};
    std::chrono::milliseconds timeout{3000};
};

class LatencyBatch {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::size_t limit = 4;
    [[nodiscard]] bool begin(ProbePlan plan);
    void cancel();
    void invalidate(std::uint64_t revision, std::uint64_t generation);
    [[nodiscard]] std::optional<ProbeTask> next(Clock::time_point now);
    // dispatched 来自执行者持有的原任务，不从外部回包推断归属。
    [[nodiscard]] bool complete(const ProbeIdentity& dispatched, LatencyResult reply,
                                Clock::time_point now);
    [[nodiscard]] std::optional<std::vector<LatencyResult>> takeResults();
    [[nodiscard]] std::size_t inFlight() const { return slots_.size(); }
    [[nodiscard]] bool active() const { return plan_.has_value(); }

private:
    struct Slot {
        ProbeIdentity identity;
        Clock::time_point deadline;
        bool obsolete{};
    };
    std::map<std::uint64_t, Slot> slots_;
    std::optional<ProbePlan> plan_;
    std::size_t cursor_{};
    std::uint64_t sequence_{};
    std::vector<LatencyResult> samples_;
};

// 回退只采纳当前授权的 HTTP 目标回执。外层按有效期决定是否再测。
[[nodiscard]] std::optional<std::uint32_t>
probeFallbackNode(const ProbeService& probe, std::uint64_t node, std::uint64_t revision,
                  std::uint64_t generation, std::uint64_t target,
                  const std::function<LatencyBatch::Clock::time_point()>& now,
                  std::stop_token stop);

// 每次仅派发一个已授权成员的 HTTP 任务。两次独立失败才提供证据，资格由 M15 复核。
[[nodiscard]] bool
verifyActiveExitFailures(const ProbeService& probe, std::uint64_t generation, std::uint64_t nodeId,
                         std::uint64_t catalogRevision, std::stop_token stop,
                         const std::function<LatencyBatch::Clock::time_point()>& now,
                         const std::function<bool()>& eligible);
} // namespace nuclearboat::sdk::application
