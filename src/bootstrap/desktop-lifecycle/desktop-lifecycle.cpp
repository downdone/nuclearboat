// M25 · 启动只记录受限故障，一轮关闭只接受一次就绪回调。验证见 U25、I10、B14。
#include "desktop-lifecycle.hpp"

#include <utility>

namespace nuclearboat::bootstrap {

DesktopInitialization::DesktopInitialization(foundation::DiagnosticEventSink& diagnostics) noexcept
    : diagnostics_(diagnostics), started_(std::chrono::steady_clock::now()) {
}

void DesktopInitialization::recordFailure(foundation::ErrorCode cause) const noexcept {
    foundation::DiagnosticEvent event{1, {cause, foundation::FailureStage::Startup}};
    event.origin = foundation::DiagnosticOrigin::DesktopStartup;
    event.stamp(started_);
    diagnostics_.record(event);
}

void DesktopInitialization::startDiagnosticOutput(
    const std::function<void()>& open) const noexcept {
    try {
        open();
    } catch (...) {
        // 输出端是可选依赖。文件名、操作系统消息和异常原文均不得进入备用通道。
        recordFailure(foundation::ErrorCode::Unavailable);
    }
}

struct DesktopLifecycle::Round {
    Phase phase{Phase::Running};
    Task release;
};

DesktopLifecycle::DesktopLifecycle(foundation::DiagnosticEventSink& diagnostics, Dispatch begin,
                                   Dispatch post, Task release)
    : round_(std::make_shared<Round>(Round{Phase::Running, std::move(release)})),
      diagnostics_(diagnostics), begin_(std::move(begin)), post_(std::move(post)) {
}

DesktopLifecycle::Phase DesktopLifecycle::phase() const noexcept {
    return round_->phase;
}

void DesktopLifecycle::requestShutdown() {
    if (phase() != Phase::Running) {
        return;
    }
    round_->phase = Phase::Waiting;
    const auto started = std::chrono::steady_clock::now();
    try {
        begin_([weak = std::weak_ptr{round_}, post = post_] {
            post([weak] {
                auto round = weak.lock();
                if (round && round->phase == Phase::Waiting) {
                    round->phase = Phase::Released;
                    round->release();
                }
            });
        });
    } catch (...) {
        // 调用抛错不能证明未受理。保留等待状态，不重放或凭异常批准退出。
        foundation::DiagnosticEvent event{
            2, {foundation::ErrorCode::Internal, foundation::FailureStage::Shutdown}};
        event.origin = foundation::DiagnosticOrigin::DesktopShutdown;
        event.stamp(started);
        diagnostics_.record(event);
    }
}

} // namespace nuclearboat::bootstrap
