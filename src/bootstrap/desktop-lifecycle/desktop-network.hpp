// M25 · M31 在平台线程创建并注销。只向当前 SDK 投递最新样本和后续变化。
// 验证 U25、B12、B13-4。不创建第二个观察者，不决定离线策略。
#pragma once

#include "desktop-events.hpp"
#include "network-observation.hpp"

#include <memory>
#include <utility>

namespace nuclearboat::bootstrap {
class DesktopNetwork final {
    using Observation = sdk::adapters::NetworkObservation;

public:
    explicit DesktopNetwork(Observation::Attach attach)
        : observation_(std::move(attach), [this](sdk::application::NetworkSample sample) {
              if (auto report = receiver_.lock())
                  (*report)(sample);
          }) {}

    [[nodiscard]] const sdk::application::NetworkStatusMonitor& monitor() const noexcept {
        return observation_;
    }

    // 采样与绑定在同一线程。只有宿主持有的订阅保留接收者，旧订阅释放不影响新实例。
    [[nodiscard]] contract::Subscription bind(Observation::Receive report) {
        if (!report)
            return {};
        auto receiver = std::make_shared<Observation::Receive>(std::move(report));
        receiver_ = receiver;
        if (const auto initial = observation_.latest())
            (*receiver)(*initial);
        return contract::Subscription{
            [receiver = std::move(receiver)]() mutable { receiver.reset(); }};
    }

private:
    std::weak_ptr<Observation::Receive> receiver_;
    Observation observation_;
};
} // namespace nuclearboat::bootstrap
