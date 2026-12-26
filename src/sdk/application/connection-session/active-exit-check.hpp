// M15 · 当前出口异常触发一次独立核验。只读事实，不授予停止或换线权限。
// 验证　U15-10、U17-6、I6-7、E2E-06。
#pragma once

#include "ports/network-status-monitor.hpp"
#include "ports/node-latency-probe.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <stop_token>

namespace nuclearboat::sdk::application {

struct ActiveExitFacts {
    std::uint64_t generation{}, activeNodeId{};
    bool processRunning{}, leaseHeld{};
};

// 工作线程只读这份装配。观察与回读须支持并发读取，执行端须遵守任务截止和停止令牌。
struct ActiveExitCheck {
    std::shared_ptr<const NetworkStatusMonitor> monitor{};
    std::function<ActiveExitFacts()> inspect{};
    ProbeService probe{};
    std::function<std::chrono::steady_clock::time_point()> now{std::chrono::steady_clock::now};
    ProbeService fallbackProbe{};
    std::uint64_t fallbackTargetId{};
    std::chrono::milliseconds fallbackMaxAge{30000};
};

[[nodiscard]] bool confirmExitInterruption(const ActiveExitCheck& check, std::uint64_t generation,
                                           std::uint64_t nodeId, std::uint64_t catalogRevision,
                                           std::stop_token stop) noexcept;
} // namespace nuclearboat::sdk::application
