// M15 · UTC 毫秒可跨休眠；等待和到期决策分离，时钟提前或重复唤醒均重新核查。
// 验证 connection-session.unit-tests.cpp、desktop-pause-connection.e2e-tests.cpp。
#include "pause-schedule.hpp"
#include <algorithm>
#include <limits>
#include <utility>

namespace nuclearboat::sdk::application {
namespace {
constexpr std::uint64_t fiveMinutesMs = 300000;
}
PauseSchedule::PauseSchedule(PauseClock clock) : clock_(std::move(clock)) {
}
std::uint64_t PauseSchedule::now() const {
    if (clock_)
        return clock_();
    using namespace std::chrono;
    const auto ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    return ms > 0 ? static_cast<std::uint64_t>(ms) : 0;
}
std::optional<ScheduledResume> PauseSchedule::arm(SessionStartRequest start) {
    if (scheduled_ || !start.requestId || !start.ingressSequence || !start.nodeId ||
        !start.catalogRevision || !start.runtimeRevision)
        return {};
    const auto tick = now();
    if (tick > std::numeric_limits<std::uint64_t>::max() - fiveMinutesMs)
        return {};
    scheduled_ = ScheduledResume{start.ingressSequence, tick + fiveMinutesMs, start};
    return scheduled_;
}
std::optional<std::chrono::milliseconds> PauseSchedule::remaining() const {
    if (!scheduled_)
        return {};
    const auto tick = now();
    const auto deadline = scheduled_->resumeAtUtc;
    return std::chrono::milliseconds{tick >= deadline ? 0
                                                      : std::min(deadline - tick, fiveMinutesMs)};
}
std::optional<ScheduledResume> PauseSchedule::takeDue() {
    if (scheduled_ && now() >= scheduled_->resumeAtUtc)
        return std::exchange(scheduled_, {});
    return {};
}
std::optional<ScheduledResume> PauseSchedule::takeMatching(std::uint64_t pauseId) {
    if (scheduled_ && scheduled_->pauseId == pauseId)
        return std::exchange(scheduled_, {});
    return {};
}
} // namespace nuclearboat::sdk::application
