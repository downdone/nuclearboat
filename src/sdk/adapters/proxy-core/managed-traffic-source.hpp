// M20 · 仅按需发布已核实代次的累计字节，统计和详情共用来源。验证 U20-5。
#pragma once

#include "ports/control-service-port.hpp"
#include "ports/traffic-sample-source.hpp"

#include <cstdint>
#include <functional>
#include <memory>

namespace nuclearboat::sdk::adapters {

class ManagedTrafficSource final : public application::TrafficSampleSource {
public:
    ManagedTrafficSource();
    ManagedTrafficSource(const ManagedTrafficSource&) = delete;
    ManagedTrafficSource& operator=(const ManagedTrafficSource&) = delete;
    // 受管会话串行登记、按需求读取和结束，订阅方可独立释放句柄。
    [[nodiscard]] bool begin(const application::ControlServicePort& control,
                             std::uint64_t generation) noexcept;
    [[nodiscard]] bool requested(std::uint64_t generation) const noexcept;
    [[nodiscard]] bool record(const application::ControlServicePort& control,
                              application::TimedTrafficSample sample);
    void end(std::uint64_t generation) noexcept;
    [[nodiscard]] std::function<void()>
    subscribe(std::uint64_t generation,
              std::function<void(application::TimedTrafficSample)> receive) override;

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace nuclearboat::sdk::adapters
