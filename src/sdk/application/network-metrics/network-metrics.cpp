// M17 · sdk/application/network-metrics · 按代次差分累计流量，迟到或回退的计数不能产生下溢。
// 验证　tests/sdk/application/network-metrics/network-metrics.unit-tests.cpp
#include "network-metrics.hpp"

#include <limits>

namespace nuclearboat::sdk::application {
namespace {
// 先算商和余数，避免累计字节接近上限时乘以 1000 溢出。余数小于采样间隔上限。
std::optional<std::uint64_t> bytesPerSecond(std::uint64_t bytes, std::uint64_t elapsedMs) noexcept {
    const auto whole = bytes / elapsedMs;
    const auto fraction = (bytes % elapsedMs) * 1000 / elapsedMs;
    if (whole > (std::numeric_limits<std::uint64_t>::max() - fraction) / 1000)
        return {};
    return whole * 1000 + fraction;
}
} // namespace

std::optional<TrafficIncrement> TrafficCounter::observe(TimedTrafficSample sample) noexcept {
    if (!sample.runtimeGeneration || !sample.sampleId)
        return {};
    constexpr TrafficIncrement gap{0, 0, true};
    if (!baseline_ || sample.runtimeGeneration > baseline_->runtimeGeneration) {
        baseline_ = sample;
        if (sample.gap)
            return gap;
        return {};
    }
    if (sample.runtimeGeneration < baseline_->runtimeGeneration ||
        sample.sampleId <= baseline_->sampleId)
        return {};

    const auto previous = *baseline_;
    baseline_ = sample;
    if (sample.gap)
        return gap;
    if (previous.gap)
        return {};
    if (sample.monotonicMs <= previous.monotonicMs) {
        // 单调时间不可信。仅记下序号防重，不能用它作为下一段的起点。
        baseline_->gap = true;
        return gap;
    }
    if (sample.sampleId - previous.sampleId != 1 ||
        sample.monotonicMs - previous.monotonicMs > maxIntervalMs ||
        sample.uploadBytes < previous.uploadBytes || sample.downloadBytes < previous.downloadBytes)
        return gap;
    return TrafficIncrement{sample.uploadBytes - previous.uploadBytes,
                            sample.downloadBytes - previous.downloadBytes};
}

std::optional<TrafficRate> TrafficRateMeter::observe(TimedTrafficSample sample) noexcept {
    if (!sample.runtimeGeneration || !sample.sampleId)
        return {};
    if (!baseline_ || sample.runtimeGeneration > baseline_->runtimeGeneration) {
        baseline_ = sample;
        return {};
    }
    if (sample.runtimeGeneration < baseline_->runtimeGeneration ||
        sample.sampleId <= baseline_->sampleId)
        return {};
    const auto previous = *baseline_;
    baseline_ = sample;
    if (sample.gap || previous.gap || sample.sampleId - previous.sampleId != 1 ||
        sample.uploadBytes < previous.uploadBytes || sample.downloadBytes < previous.downloadBytes)
        return {};
    if (sample.monotonicMs <= previous.monotonicMs) {
        // 时间戳无效时保留序号以去重，下一实采样本另建时间基准。
        baseline_->gap = true;
        return {};
    }
    const auto elapsed = sample.monotonicMs - previous.monotonicMs;
    if (elapsed > maxIntervalMs)
        return {};
    const auto up = bytesPerSecond(sample.uploadBytes - previous.uploadBytes, elapsed);
    const auto down = bytesPerSecond(sample.downloadBytes - previous.downloadBytes, elapsed);
    if (!up || !down)
        return {};
    return TrafficRate{*up, *down};
}

std::optional<TrafficDelta> NetworkMetrics::observeTraffic(TrafficSample sample) noexcept {
    if (!baseline_ || sample.runtimeGeneration > baseline_->runtimeGeneration) {
        baseline_ = sample;
        return std::nullopt;
    }
    if (sample.runtimeGeneration < baseline_->runtimeGeneration ||
        sample.sampleId <= baseline_->sampleId) {
        return std::nullopt;
    }
    const auto previous = *baseline_;
    baseline_ = sample;
    if (sample.uploadBytes < previous.uploadBytes ||
        sample.downloadBytes < previous.downloadBytes) {
        return std::nullopt;
    }
    return TrafficDelta{sample.runtimeGeneration, sample.sampleId,
                        sample.uploadBytes - previous.uploadBytes,
                        sample.downloadBytes - previous.downloadBytes};
}

} // namespace nuclearboat::sdk::application
