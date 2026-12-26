// M15 · ProxyCorePort 只读进程状态。Idle 还须确认没有尚未收敛的写入。
// 验证　tests/sdk/application/connection-session/connection-session.unit-tests.cpp、B07
#pragma once

namespace nuclearboat::sdk::application {

enum class CoreState { Unknown, Busy, Idle };

class ProxyCorePort {
public:
    virtual ~ProxyCorePort() = default;
    [[nodiscard]] virtual CoreState inspectCore() const noexcept = 0;
};

} // namespace nuclearboat::sdk::application
