// M15 · 启动工作者独立读库，核对双版本；失败时沿用同一份停止许可路径。验证 local_proxy。
#include "local-proxy-session.hpp"
#include "offline-catalog.hpp"
namespace nuclearboat::sdk::application {
LocalProxySession::~LocalProxySession() {
    stop();
}
SessionStartReceipt LocalProxySession::start(const SessionStartRequest& request) {
    std::lock_guard lock(mutex_);
    if (session_ || request.stop.stop_requested() || !request.nodeId || !store_)
        return false;
    try {
        OfflineCatalog catalog(store_());
        if (!std::holds_alternative<OfflineSnapshot>(catalog.load()))
            return false;
        auto result = catalog.prepareRouting({request.catalogRevision, request.runtimeRevision},
                                             catalog.routing().revision);
        auto* plan = std::get_if<ManagedRoutePlan>(&result);
        if (!plan || plan->selectedId != request.nodeId || plan->routeMode != request.routeMode ||
            request.stop.stop_requested())
            return false;
        if (auto* service = runtime_.prepare(std::move(*plan), request.stop)) {
            session_ = std::make_unique<ControlSession>(*service, lease_);
            if (session_->start() == ControlResult::Ready && !request.stop.stop_requested() &&
                runtime_.publish(session_->generation()) && !request.stop.stop_requested())
                return SessionStartReceipt::verified(session_->generation(),
                                                     service->activeService().value().httpPort);
        }
    } catch (...) { /* 保留未决进程供 stop 复核 */
    }
    release();
    return false;
}
bool LocalProxySession::release() noexcept {
    runtime_.withdraw();
    if (session_ && !session_->release())
        return false;
    session_.reset();
    runtime_.discard();
    return true;
}
bool LocalProxySession::stop() noexcept {
    std::lock_guard lock(mutex_);
    return release();
}
} // namespace nuclearboat::sdk::application
