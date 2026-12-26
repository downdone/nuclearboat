// M25 · 宿主只等待应用层的本轮退出确认。窗口和内核的寿命不能彼此替代。
// 验证　tests/bootstrap/desktop-lifecycle/desktop-lifecycle.unit-tests.cpp、B12、B14
#pragma once

#include "diagnostics.hpp"

#include <chrono>
#include <functional>
#include <memory>

namespace nuclearboat::bootstrap {

// 一轮宿主启动共用原始关联标识。输出端尚未就绪时只记录到预先建立的受限缓冲。
class DesktopInitialization final {
public:
    explicit DesktopInitialization(foundation::DiagnosticEventSink& diagnostics) noexcept;
    void startDiagnosticOutput(const std::function<void()>& open) const noexcept;
    void recordFailure(foundation::ErrorCode cause) const noexcept;

private:
    foundation::DiagnosticEventSink& diagnostics_;
    std::chrono::steady_clock::time_point started_;
};

class DesktopLifecycle final {
public:
    using Task = std::function<void()>;
    using Dispatch = std::function<void(Task)>;
    enum class Phase { Running, Waiting, Released };

    // begin 向应用发出意图，post 只投递到宿主串行队列。二者都不得借用短寿命窗口。
    DesktopLifecycle(foundation::DiagnosticEventSink& diagnostics, Dispatch begin, Dispatch post,
                     Task release);
    DesktopLifecycle(const DesktopLifecycle&) = delete;
    DesktopLifecycle& operator=(const DesktopLifecycle&) = delete;

    void requestShutdown();
    [[nodiscard]] Phase phase() const noexcept;

private:
    struct Round;
    std::shared_ptr<Round> round_;
    foundation::DiagnosticEventSink& diagnostics_;
    Dispatch begin_;
    Dispatch post_;
};

} // namespace nuclearboat::bootstrap
