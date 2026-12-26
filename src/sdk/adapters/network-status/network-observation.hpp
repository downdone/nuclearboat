// M31 · 一次订阅独占采样水位和注销能力。采样和注销在同一平台线程，SDK 可跨线程只读。
// 验证　U31-1～3、B07-7、B13-4。没有执行回退、切线或主动探测的接口。
#pragma once
#include "ports/network-status-monitor.hpp"

#include <functional>
#include <memory>

namespace nuclearboat::sdk::adapters {
class NetworkObservation final : public application::NetworkStatusMonitor {
public:
    using Receive = std::function<void(application::NetworkSample)>;
    using Detach = std::function<void()>;
    // 成功返回前提供首次状态。旧来源可保留回调，不能借此延长观察对象的寿命。
    using Attach = std::function<Detach(Receive)>;
    explicit NetworkObservation(Attach attach, Receive change = {});
    ~NetworkObservation() override;
    NetworkObservation(const NetworkObservation&) = delete;
    NetworkObservation& operator=(const NetworkObservation&) = delete;
    [[nodiscard]] std::optional<application::NetworkSample> latest() const noexcept override;
    void cancel() noexcept;

private:
    struct State;
    std::shared_ptr<State> state_;
    Detach detach_;
};

[[nodiscard]] NetworkObservation::Detach
observePlatformNetwork(NetworkObservation::Receive receive);
} // namespace nuclearboat::sdk::adapters
