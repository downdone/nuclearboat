// M33 私有 · 将一次解析、一次回显与时钟隔离，U33 不借用真实网络或修改系统权限。
// 验证　tests/sdk/adapters/endpoint-probe/endpoint-probe.unit-tests.cpp
#pragma once

#include "ports/node-latency-probe.hpp"

#include <QHostAddress>

#include <chrono>
#include <cstdint>
#include <functional>
#include <stop_token>

namespace nuclearboat::sdk::adapters::icmp {
using Clock = std::chrono::steady_clock;
using Deadline = Clock::time_point;

struct EchoReply {
    std::uint32_t status;
    bool fromTarget{};
    Clock::duration elapsed{};
};

struct Platform {
    std::function<QHostAddress(const QString&, Deadline, std::stop_token)> resolveFirst;
    std::function<EchoReply(const QHostAddress&, Deadline, std::stop_token)> sendOnce;
    std::function<Deadline()> now;
};

[[nodiscard]] application::LatencyResult measure(const application::ProbeTask& task,
                                                 std::stop_token stop, const Platform& platform);
} // namespace nuclearboat::sdk::adapters::icmp
