// M15 · 一次暂停绑定冻结的用户选择与停止顺序。验证 U15、U26、E2E-14。
#pragma once
#include "ports/session-start.hpp"
#include <chrono>
#include <functional>
#include <optional>
namespace nuclearboat::sdk::application {
using PauseClock = std::function<std::uint64_t()>;
struct ScheduledResume {
    std::uint64_t pauseId{}, resumeAtUtc{};
    SessionStartRequest start{};
};

// 只有决策执行者能修改，宿主时钟变化只唤醒等待，不携带启动权限。
class PauseSchedule final {
public:
    explicit PauseSchedule(PauseClock clock);
    [[nodiscard]] std::optional<ScheduledResume> arm(SessionStartRequest start);
    [[nodiscard]] std::optional<std::chrono::milliseconds> remaining() const;
    [[nodiscard]] std::optional<ScheduledResume> takeDue();
    [[nodiscard]] std::optional<ScheduledResume> takeMatching(std::uint64_t pauseId);
    void cancel() noexcept { scheduled_.reset(); }

private:
    [[nodiscard]] std::uint64_t now() const;
    PauseClock clock_;
    std::optional<ScheduledResume> scheduled_;
};
} // namespace nuclearboat::sdk::application
