// M25 · B11 只向窗口注入三项能力。禁止从这里访问 SDK 实现或绑定不兼容版本。
// 验证　tests/boundaries/B11-bootstrap-to-contract.integration-tests.cpp
#pragma once

#include "desktop-commands.hpp"
#include "desktop-events.hpp"
#include "desktop-lifecycle.hpp"
#include "desktop-queries.hpp"

#include <concepts>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <utility>

namespace nuclearboat::bootstrap {

struct DesktopPorts {
    contract::DesktopCommands& commands;
    contract::DesktopQueries& queries;
    contract::DesktopEvents& events;

    [[nodiscard]] static std::optional<DesktopPorts> bind(contract::ProtocolVersion version,
                                                          contract::DesktopCommands& writes,
                                                          contract::DesktopQueries& reads,
                                                          contract::DesktopEvents& updates) {
        if (!version.supported()) {
            return std::nullopt;
        }
        return DesktopPorts{writes, reads, updates};
    }
};

// 只在尚未接管的启动阶段使用。窗口先于端口提供者析构，版本不符时不创建窗口。
// 工厂按值交付独占对象，受控替身与离线宿主共用装配次序，均无需向窗口交付完整服务。
template <typename OpenControl, typename BindWindow, typename RunLoop,
          typename Observe = std::nullptr_t>
[[nodiscard]] int runDesktopHost(const DesktopInitialization& startup,
                                 contract::ProtocolVersion version, OpenControl openControl,
                                 BindWindow bindWindow, RunLoop runLoop,
                                 Observe observe = {}) noexcept {
    try {
        auto control = openControl();
        const auto ports = DesktopPorts::bind(version, control, control, control);
        if (!ports) {
            startup.recordFailure(foundation::ErrorCode::Unsupported);
            return EXIT_FAILURE;
        }
        // 首次观察先于窗口请求快照。窗口构造失败或消息循环抛出时，同样先解绑再析构 SDK。
        contract::Subscription registration;
        if constexpr (std::invocable<Observe&, decltype(control)&>)
            registration = observe(control);
        auto window = bindWindow(*ports, [&control](DesktopLifecycle::Task ready) {
            control.beginDesktopShutdown(std::move(ready));
        });
        window.show();
        // 宿主可以在循环中投递平台通知，不将该入口传给窗口。
        if constexpr (std::invocable<RunLoop&, decltype(control)&>)
            return runLoop(control);
        else
            return runLoop();
    } catch (...) {
        startup.recordFailure(foundation::ErrorCode::Internal);
        return EXIT_FAILURE;
    }
}

} // namespace nuclearboat::bootstrap
