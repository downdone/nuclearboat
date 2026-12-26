// M17 · sdk/application/network-metrics · 按代次差分累计流量，迟到或回退的计数不能产生下溢。
// 验证　tests/sdk/application/network-metrics/network-metrics.unit-tests.cpp
#pragma once

#include "ports/node-latency-probe.hpp"
#include "ports/traffic-sample-source.hpp"

#include <cstdint>
#include <optional>

namespace nuclearboat::sdk::application {

struct TrafficSample {
    std::uint64_t runtimeGeneration;
    std::uint64_t sampleId;
    std::uint64_t uploadBytes;
    std::uint64_t downloadBytes;
};

struct TrafficDelta {
    std::uint64_t runtimeGeneration;
    std::uint64_t sampleId;
    std::uint64_t uploadBytes;
    std::uint64_t downloadBytes;
};

struct TrafficRate {
    std::uint64_t uploadBytesPerSecond{}, downloadBytesPerSecond{};
    bool operator==(const TrafficRate&) const = default;
};

struct TrafficIncrement {
    std::uint64_t uploadBytes{}, downloadBytes{};
    bool gap{};
    bool operator==(const TrafficIncrement&) const = default;
};

// 统计独立于详情速率。空结果表示没有可提交的观察，零增量与缺口均有明确结果。
class TrafficCounter final {
public:
    static constexpr std::uint64_t maxIntervalMs = 90000;
    [[nodiscard]] std::optional<TrafficIncrement> observe(TimedTrafficSample sample) noexcept;

private:
    std::optional<TimedTrafficSample> baseline_;
};

// 每个详情订阅独立持有一份基准，不能改变累计统计的采样进度。
class TrafficRateMeter final {
public:
    static constexpr std::uint64_t maxIntervalMs = 5000;
    [[nodiscard]] std::optional<TrafficRate> observe(TimedTrafficSample sample) noexcept;

private:
    std::optional<TimedTrafficSample> baseline_;
};

class NetworkMetrics {
public:
    // 在同一实例按递增代次和代内采样序号调用。首次或重置样本只建立基准。
    [[nodiscard]] std::optional<TrafficDelta> observeTraffic(TrafficSample sample) noexcept;

private:
    std::optional<TrafficSample> baseline_;
};

} // namespace nuclearboat::sdk::application
