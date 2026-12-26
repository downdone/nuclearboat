// M25 · 持有单实例资格直到业务资源全部释放。核查结果由 M15 提供。
// 验证　U25-2、U25-5、I10-1、B12-3。模板允许无 Qt 应用对象的隔离工厂测试。
#pragma once
#include <type_traits>
#include <utility>

namespace nuclearboat::bootstrap {
enum class StartupBlock { AlreadyRunning, LockUnavailable, RecoveryRequired };

template <class Acquire, class Inspect, class Start, class Reject>
[[nodiscard]] int runAfterLeaseInspection(Acquire acquire, Inspect inspect, Start start,
                                          Reject reject) {
    auto owner = acquire();
    if (!owner)
        return reject(owner.busy() ? StartupBlock::AlreadyRunning : StartupBlock::LockUnavailable);
    if (!inspect(owner))
        return reject(StartupBlock::RecoveryRequired);
    // 即使 start 构造中途抛出，也先由其栈帧释放业务资源，最后才释放实例资格。
    if constexpr (std::is_invocable_v<Start, const decltype(owner)&>)
        return start(std::as_const(owner));
    else
        return start();
}
} // namespace nuclearboat::bootstrap
