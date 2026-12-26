// M26 · 只处理可丢弃的速率样本。代次变更与退订均撤销旧源，验证 U26、I6、D07.4。
#pragma once

#include "desktop-events.hpp"
#include "ports/traffic-sample-source.hpp"

#include <memory>
#include <mutex>
#include <vector>

namespace nuclearboat::sdk::application {
class HourlyTrafficHistory;
class ConnectionTelemetry final {
public:
    explicit ConnectionTelemetry(std::shared_ptr<TrafficSampleSource> source,
                                 std::shared_ptr<HourlyTrafficHistory> history = {});
    [[nodiscard]] auto history() const { return history_; }
    ~ConnectionTelemetry();
    void setGeneration(contract::RuntimeGeneration generation) noexcept;
    [[nodiscard]] contract::Subscription
    subscribe(contract::SubscribeToTelemetry request,
              std::function<void(contract::ConnectionRateSample)> receive);

private:
    struct Listener;
    std::shared_ptr<TrafficSampleSource> source_;
    std::shared_ptr<HourlyTrafficHistory> history_;
    std::shared_ptr<int> demand_;
    contract::Subscription statistics_;
    std::mutex mutex_;
    contract::RuntimeGeneration current_{};
    std::vector<std::weak_ptr<Listener>> listeners_;
};
} // namespace nuclearboat::sdk::application
