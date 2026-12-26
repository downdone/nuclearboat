// M15 · 仅供独立工作线程调用。核查每个进程后先收尾，再进行下一步。
// 验证　U15、B07。核查失败保留 M20 的所有权，调用者只能重试释放。
#include "core-inspection.hpp"
#include "connection-session.hpp"

namespace nuclearboat::sdk::application {
bool CoreInspection::release() noexcept {
    const auto target = port_.active();
    if (!target)
        return true;
    if (!target->id || !port_.noListeners(*target) || !ConnectionSession::canStartDesktop(lease_))
        return false;
    InspectionStopPermit permit(*target);
    // 移交前再读，身份或归还依据有变就销毁本次许可。
    if (port_.active() != target || !port_.noListeners(*target) ||
        !ConnectionSession::canStartDesktop(lease_))
        return false;
    if (port_.active() != target)
        return false;
    return port_.stop(std::move(permit)) && !port_.active();
}
InspectionResult CoreInspection::attempt(InspectionPurpose purpose) {
    // 前一次自然退出后也可能出现恢复记录，不能复用首次检查的放行结果。
    if (port_.active() || !ConnectionSession::canStartDesktop(lease_))
        return InspectionResult::PendingRecovery;
    const auto result = port_.inspect(purpose);
    return release() ? result : InspectionResult::PendingRecovery;
}
InspectionResult CoreInspection::prepare() {
    const auto version = attempt(InspectionPurpose::Version);
    return version == InspectionResult::Passed ? attempt(InspectionPurpose::Preflight) : version;
}
InspectionResult CoreInspection::run() {
    const auto checked = prepare();
    return checked == InspectionResult::Passed ? attempt(InspectionPurpose::IsolatedStartup)
                                               : checked;
}
} // namespace nuclearboat::sdk::application
