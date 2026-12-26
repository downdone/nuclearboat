// M20 · 受管会话已确认的数值活动，缺失的来源保持关闭。验证 U20-5。
#pragma once

#include "ports/activity-store.hpp"
#include "ports/control-service-port.hpp"

#include <atomic>
#include <cstdint>
#include <memory>

namespace nuclearboat::sdk::adapters {

// 会话工作线程串行登记、记录和结束。只接受已确认结果，查询方可独立读取相应类别的可用性。
class ManagedActivitySource final : public application::ActivityLogSource {
public:
    explicit ManagedActivitySource(std::shared_ptr<application::ActivityStore> store) noexcept;
    [[nodiscard]] bool begin(const application::ControlServicePort& control,
                             std::uint64_t generation, bool proxyAvailable,
                             bool dnsAvailable) noexcept;
    [[nodiscard]] bool record(const application::ControlServicePort& control,
                              std::uint64_t generation, application::ActivityCategory category,
                              const application::ActivityEntry& confirmed);
    void end(std::uint64_t generation) noexcept;
    [[nodiscard]] bool available(application::ActivityCategory category) const noexcept override;

private:
    std::shared_ptr<application::ActivityStore> store_;
    application::ControlIdentity identity_{};
    std::atomic_bool proxyAvailable_{};
    std::atomic_bool dnsAvailable_{};
};

} // namespace nuclearboat::sdk::adapters
