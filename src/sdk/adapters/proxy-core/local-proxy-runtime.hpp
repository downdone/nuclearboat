// M20 · 本机 HTTP 服务的本代控制与流量。所有写操作串行，采样和测速不占用写锁。验证 local_proxy。
#pragma once
#include "managed-traffic-source.hpp"
#include "ports/local-proxy-port.hpp"
#include "ports/node-latency-probe.hpp"
#include "ports/online-reload-port.hpp"
#include "ports/online-selection-port.hpp"
#include <memory>
namespace nuclearboat::sdk::adapters {
class LocalProxyRuntime final : public application::LocalProxyPort,
                                public application::OnlineSelectionPort,
                                public application::OnlineReloadPort {
public:
    using CheckEndpoint = std::function<bool(std::string_view, std::uint16_t, std::stop_token)>;
    explicit LocalProxyRuntime(application::ReadMemberCredentials read, CheckEndpoint check,
                               std::uint16_t httpPort = 7890);
    ~LocalProxyRuntime() override;
    application::ControlServicePort* prepare(application::ManagedRoutePlan plan,
                                             std::stop_token stop = {}) override;
    bool publish(std::uint64_t generation) override;
    void withdraw() noexcept override;
    void discard() noexcept override;
    application::OnlineRouteFacts inspectSelection(std::stop_token stop) override;
    bool preflightSelection(const application::OnlineSelection& change,
                            std::stop_token stop) override;
    bool writeSelection(const application::OnlineSelection& change, std::stop_token stop) override;
    application::OnlineReloadFacts inspectReload(std::stop_token stop) override;
    bool preflightReload(application::LeaseBinding binding,
                         const application::ManagedRoutePlan& plan, std::stop_token stop) override;
    bool writeReload(application::LeaseBinding binding,
                     const application::ManagedRoutePlan& expected,
                     const application::ManagedRoutePlan& replacement,
                     std::stop_token stop) override;
    std::shared_ptr<ManagedTrafficSource> traffic() const;
    // 只在失去本代监听归属时返回代次。空闲时不请求流量。
    std::uint64_t poll(std::stop_token stop);
    application::LatencyResult measure(const application::ProbeTask& task, std::stop_token stop);

private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace nuclearboat::sdk::adapters
