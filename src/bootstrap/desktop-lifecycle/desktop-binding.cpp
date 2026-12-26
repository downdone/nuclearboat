// M25 · 只在 QApplication 的事件队列中传递呈现值。关闭确认先于允许关窗。验证见 B10。
#include "desktop-binding.hpp"

#include <QCoreApplication>
#include <QMetaObject>

#include <utility>

namespace nuclearboat::bootstrap {
namespace {

// 投递地址不随窗口重建而变化。主入口在销毁 QApplication 前已等待 SDK 工作者退出。
DesktopLifecycle::Dispatch guiQueue() {
    return [app = QCoreApplication::instance()](DesktopLifecycle::Task task) {
        QMetaObject::invokeMethod(app, std::move(task), Qt::QueuedConnection);
    };
}
} // namespace

DesktopBinding::DesktopBinding(DesktopPorts ports, foundation::DiagnosticEventSink& diagnostics,
                               DesktopLifecycle::Dispatch begin, DesktopLifecycle::Task onReleased,
                               std::shared_ptr<ui::presentation::ImportFileSelection> files,
                               std::shared_ptr<ui::presentation::ExportFileSelection> exports)
    : lifecycle_(diagnostics, std::move(begin), guiQueue(),
                 [this, done = std::move(onReleased)] {
                     view_.allowClose();
                     done();
                 }),
      view_([this] {
          lifecycle_.requestShutdown();
          client_.beginShutdown();
      }),
      client_(ports.commands, ports.queries, ports.events, guiQueue()) {
    view_.setCloseRetry([this] {
        if (lifecycle_.phase() == DesktopLifecycle::Phase::Waiting) {
            // 未核清时仅请求安全停止及只读复核，在途停止由 M12 合并。
            client_.retryShutdown();
        }
    });
    view_.bindCatalog(client_.catalogActions(std::move(files), std::move(exports)));
    client_.observeCatalog([this](ui::presentation::CatalogView value) {
        view_.presentCatalog(std::move(value));
        if (synchronized_)
            firstFrameReady();
    });
    client_.start([this](ui::presentation::ConnectionView state) {
        synchronized_ = state.sync == ui::presentation::SyncState::Ready;
        view_.setDisconnectedConfirmed(synchronized_ && state.confirmedOff);
        if (lifecycle_.phase() == DesktopLifecycle::Phase::Waiting)
            view_.setCloseFailure(state.needsCloseRetry());
        if (state.sync == ui::presentation::SyncState::Incompatible ||
            state.sync == ui::presentation::SyncState::Unavailable)
            firstFrameReady();
    });
}

void DesktopBinding::firstFrameReady() {
    if (firstFrameReady_)
        return;
    firstFrameReady_ = true;
    if (showRequested_)
        view_.show();
}

void DesktopBinding::show() {
    // 先应用首份偏好再绘制，避免冷启动闪现另一种语言。同步失败仍展示可关闭的窗口。
    showRequested_ = true;
    if (firstFrameReady_)
        view_.show();
}

QWidget* DesktopBinding::window() const {
    return view_.window();
}

DesktopLifecycle::Phase DesktopBinding::phase() const noexcept {
    return lifecycle_.phase();
}

bool DesktopBinding::synchronized() const noexcept {
    return synchronized_;
}

} // namespace nuclearboat::bootstrap
