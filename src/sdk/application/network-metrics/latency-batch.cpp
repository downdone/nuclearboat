// M17 · 批次只产出测量事实，没有选择、重试或修改会话的能力。
// 验证　U17-4 至 U17-6
#include "latency-batch.hpp"
#include <atomic>
#include <set>
#include <utility>

namespace nuclearboat::sdk::application {
bool LatencyBatch::begin(ProbePlan plan) {
    if (plan_ || !plan.catalogRevision || !plan.batchId || plan.targets.empty() ||
        plan.timeout.count() <= 0 || plan.timeout > std::chrono::minutes(1) ||
        plan.method < ProbeMethod::Tcp || plan.method > ProbeMethod::Icmp ||
        plan.purpose < ProbePurpose::Manual || plan.purpose > ProbePurpose::Fallback)
        return false;
    if (plan.purpose == ProbePurpose::Manual ? plan.generation != 0 : plan.generation == 0)
        return false;
    if (plan.purpose != ProbePurpose::Manual && plan.method != ProbeMethod::Http)
        return false;
    if (plan.purpose == ProbePurpose::ActiveExit && plan.targets.size() != 1)
        return false;
    std::set<std::uint64_t> ids;
    for (const auto& target : plan.targets) {
        if (!target.nodeId || !ids.insert(target.nodeId).second)
            return false;
        if (plan.method != ProbeMethod::Http && (target.host.empty() || !target.port))
            return false;
    }
    plan_ = std::move(plan);
    cursor_ = 0;
    samples_.clear();
    return true;
}

void LatencyBatch::cancel() {
    plan_.reset();
    samples_.clear();
    for (auto& entry : slots_)
        entry.second.obsolete = true;
}

void LatencyBatch::invalidate(std::uint64_t revision, std::uint64_t generation) {
    if (plan_ && (plan_->catalogRevision != revision ||
                  (plan_->generation && plan_->generation != generation)))
        cancel();
}

std::optional<ProbeTask> LatencyBatch::next(Clock::time_point now) {
    if (!plan_ || cursor_ == plan_->targets.size() || slots_.size() >= limit)
        return {};
    auto target = std::move(plan_->targets[cursor_++]);
    ProbeIdentity id{std::to_string(target.nodeId),
                     plan_->catalogRevision,
                     plan_->batchId,
                     ++sequence_,
                     plan_->method,
                     plan_->purpose,
                     plan_->generation};
    const auto deadline = now + plan_->timeout;
    slots_.emplace(id.sampleId, Slot{id, deadline});
    return ProbeTask{std::move(id), std::move(target), deadline};
}

bool LatencyBatch::complete(const ProbeIdentity& dispatched, LatencyResult reply,
                            Clock::time_point now) {
    const auto slot = slots_.find(dispatched.sampleId);
    if (slot == slots_.end() || slot->second.identity != dispatched)
        return false;
    const auto owned = slot->second;
    slots_.erase(slot);
    if (owned.obsolete || !plan_)
        return false;
    if (reply.identity != dispatched || reply.latencyStatus < LatencyStatus::Success ||
        reply.latencyStatus > LatencyStatus::Unavailable ||
        (reply.latencyStatus == LatencyStatus::Success && !reply.latencyMs.value_or(0))) {
        reply = {dispatched, LatencyStatus::Failed, {}};
    } else if (now >= owned.deadline) {
        reply.latencyStatus = LatencyStatus::Timeout;
    }
    if (reply.latencyStatus != LatencyStatus::Success)
        reply.latencyMs.reset();
    samples_.push_back(std::move(reply));
    return true;
}

std::optional<std::vector<LatencyResult>> LatencyBatch::takeResults() {
    if (!plan_ || samples_.size() != plan_->targets.size())
        return {};
    plan_.reset();
    return std::exchange(samples_, {});
}

bool verifyActiveExitFailures(const ProbeService& probe, std::uint64_t generation,
                              std::uint64_t nodeId, std::uint64_t catalogRevision,
                              std::stop_token stop,
                              const std::function<LatencyBatch::Clock::time_point()>& now,
                              const std::function<bool()>& eligible) {
    if (!generation || !nodeId || !catalogRevision || probe.method != ProbeMethod::Http ||
        !probe.execute || !now || !eligible || probe.timeout.count() <= 0 ||
        probe.timeout > std::chrono::minutes(1) || stop.stop_requested() || !eligible())
        return false;
    using Clock = LatencyBatch::Clock;
    // 同一代可发生多次上游异常。每次探测发出新批次身份，不能重用上次核验的回包。
    static std::atomic_uint64_t sequence{};
    LatencyBatch batch;
    auto previous = Clock::time_point::min();
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto start = now();
        if (start < previous || start > Clock::time_point::max() - probe.timeout ||
            stop.stop_requested())
            return false;
        const auto batchId = sequence.fetch_add(1, std::memory_order_relaxed) + 1;
        if (!batch.begin({catalogRevision,
                          batchId,
                          ProbeMethod::Http,
                          {{nodeId}},
                          ProbePurpose::ActiveExit,
                          generation,
                          probe.timeout}))
            return false;
        const auto task = batch.next(start);
        if (!task || stop.stop_requested())
            return false;
        auto reply = probe.execute(*task, stop);
        const auto received = now();
        // 普通批次把错身份归为失败，迟到成功归为超时。核验不得用这种合成结果确认中断。
        if (stop.stop_requested() || received < start || received > task->deadline ||
            reply.identity != task->identity || reply.latencyMs ||
            (reply.latencyStatus != LatencyStatus::Failed &&
             reply.latencyStatus != LatencyStatus::Timeout) ||
            !batch.complete(task->identity, std::move(reply), received) || !batch.takeResults() ||
            !eligible())
            return false;
        previous = received;
    }
    return !stop.stop_requested();
}

std::optional<std::uint32_t>
probeFallbackNode(const ProbeService& probe, std::uint64_t node, std::uint64_t revision,
                  std::uint64_t generation, std::uint64_t target,
                  const std::function<LatencyBatch::Clock::time_point()>& now,
                  std::stop_token stop) {
    if (!node || !revision || !generation || !target || !now || !probe.execute ||
        stop.stop_requested() || probe.timeout.count() <= 0 ||
        probe.timeout > std::chrono::minutes(1) || probe.method != ProbeMethod::Http)
        return {};
    static std::atomic_uint64_t sequence{};
    const auto batch = ++sequence;
    const auto start = now();
    if (!batch || start > LatencyBatch::Clock::time_point::max() - probe.timeout)
        return {};
    const ProbeTask task{{std::to_string(node), revision, batch, 1, ProbeMethod::Http,
                          ProbePurpose::Fallback, generation, target},
                         {node},
                         start + probe.timeout};
    auto result = probe.execute(task, stop);
    const auto received = now();
    if (stop.stop_requested() || received < start || received >= task.deadline ||
        result.identity != task.identity || result.latencyStatus != LatencyStatus::Success ||
        !result.latencyMs.value_or(0))
        return {};
    return result.latencyMs;
}
} // namespace nuclearboat::sdk::application
