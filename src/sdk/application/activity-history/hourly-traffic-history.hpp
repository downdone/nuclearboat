// M29 · 仅接受 M17 有序累计量。统计在采样源线程落库，查询在 M26 工作线程读取。验证 U29、I6。
#pragma once
#include "network-metrics.hpp"
#include "ports/traffic-store.hpp"
#include <functional>
#include <memory>
#include <mutex>
namespace nuclearboat::sdk::application {
struct TrafficWindow {
    std::uint64_t firstUtcHour{};
    int offsetHours{};
    std::uint64_t uploadBytes{}, downloadBytes{};
    std::vector<TrafficHour> points;
};
class HourlyTrafficHistory final {
public:
    using Clock = std::function<std::uint64_t()>;
    explicit HourlyTrafficHistory(std::shared_ptr<TrafficStore> store, Clock nowUtcMs = {},
                                  std::optional<int> offsetHours = {});
    [[nodiscard]] std::optional<TrafficWindow> summarize(bool sevenDays);
    void observe(TimedTrafficSample sample) noexcept;
    [[nodiscard]] std::optional<std::vector<TrafficHour>> hours(std::uint64_t first,
                                                                std::uint64_t end);
    [[nodiscard]] std::uint64_t nowUtcMs() const;

private:
    std::shared_ptr<TrafficStore> store_;
    Clock now_;
    std::optional<int> offsetHours_;
    std::mutex mutex_;
    TrafficCounter counter_;
    std::optional<std::uint64_t> stream_;
    bool missing_{};
};
} // namespace nuclearboat::sdk::application
