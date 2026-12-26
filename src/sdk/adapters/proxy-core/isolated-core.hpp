// M20 · 只执行版本锁指定的无监听短时检查。持有者必须存活至 M15 确认完成。
// 验证　U20、B07、B13。具体进程和 Job 句柄不越过本模块。
#pragma once
#include "ports/core-inspection-port.hpp"
#include <filesystem>
#include <memory>
#include <string_view>

namespace nuclearboat::sdk::adapters {
struct InspectionMetrics {
    unsigned created{}, reclaimed{}, inJob{};
    std::uint64_t versionMs{}, preflightMs{}, startupMs{}, reclaimMs{};
    unsigned inheritedHandles{};
    unsigned endpointTable{}, queryError{};
    bool ownEndpoint{}, parsedConfiguration{};
    bool standardInputClosed{}, environmentRestricted{};
};
class IsolatedCore final : public application::CoreInspectionPort {
public:
    explicit IsolatedCore(const std::filesystem::path& emptyRoot);
    ~IsolatedCore() override;
    IsolatedCore(const IsolatedCore&) = delete;
    IsolatedCore& operator=(const IsolatedCore&) = delete;
    [[nodiscard]] application::InspectionResult
    inspect(application::InspectionPurpose purpose) override;
    [[nodiscard]] std::optional<application::InspectionIdentity> active() const noexcept override;
    [[nodiscard]] bool noListeners(application::InspectionIdentity target) const noexcept override;
    [[nodiscard]] bool stop(application::InspectionStopPermit permit) noexcept override;
    [[nodiscard]] InspectionMetrics metrics() const noexcept;
    [[nodiscard]] static bool matchesPinnedImage(const std::filesystem::path& path);

private:
    friend class ManagedControl;
    friend class TrojanTestControl; // 仅由受控回环测试定义，生产候选不接受根证书输入。
    void bindCandidate(std::string_view text);
    [[nodiscard]] bool prepared() const noexcept;
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace nuclearboat::sdk::adapters
