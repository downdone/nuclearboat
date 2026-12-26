// M25 · Windows 唤醒及校时只通知决策队列复核截止点，窗口无恢复权限。
// 验证 B10，过滤器生命周期包含在 Qt 事件循环与 SDK 共有寿命内。
#pragma once
#include <QAbstractNativeEventFilter>
#include <QCoreApplication>
#include <functional>
#include <utility>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace nuclearboat::bootstrap {
class ResumeDeadlineFilter final : public QAbstractNativeEventFilter {
public:
    explicit ResumeDeadlineFilter(std::function<void()> notify) : notify_(std::move(notify)) {
        QCoreApplication::instance()->installNativeEventFilter(this);
    }
    ~ResumeDeadlineFilter() override {
        QCoreApplication::instance()->removeNativeEventFilter(this);
    }
    bool nativeEventFilter(const QByteArray& type, void* message, qintptr*) override {
        if (message && type == "windows_generic_MSG") {
            const auto& msg = *static_cast<const MSG*>(message);
            if (msg.message == WM_TIMECHANGE ||
                (msg.message == WM_POWERBROADCAST &&
                 (msg.wParam == PBT_APMRESUMEAUTOMATIC || msg.wParam == PBT_APMRESUMESUSPEND)))
                notify_();
        }
        return false;
    }

private:
    std::function<void()> notify_;
};
} // namespace nuclearboat::bootstrap
