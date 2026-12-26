// M25 · Qt 宿主窗口与协议端口装配。SDK 和投递上下文由外层持有。验证见 B10 和宿主冒烟。
#pragma once

#include "desktop-lifecycle.hpp"
#include "desktop-ports.hpp"
#include "sdk-client.hpp"
#include "view-state.hpp"

namespace nuclearboat::bootstrap {

class DesktopBinding final {
public:
    // application 须比 SDK 和所有窗口长寿。退出由宿主在收到释放通知后决定。
    DesktopBinding(DesktopPorts ports, foundation::DiagnosticEventSink& diagnostics,
                   DesktopLifecycle::Dispatch begin, DesktopLifecycle::Task onReleased,
                   std::shared_ptr<ui::presentation::ImportFileSelection> files = {},
                   std::shared_ptr<ui::presentation::ExportFileSelection> exports = {});
    void show();
    [[nodiscard]] QWidget* window() const;
    [[nodiscard]] DesktopLifecycle::Phase phase() const noexcept;
    [[nodiscard]] bool synchronized() const noexcept;

private:
    void firstFrameReady();
    bool showRequested_{};
    bool firstFrameReady_{};
    bool synchronized_{};
    DesktopLifecycle lifecycle_;
    ui::presentation::ViewState view_;
    ui::presentation::SdkClient client_;
};

} // namespace nuclearboat::bootstrap
