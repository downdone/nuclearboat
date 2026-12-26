// M15 · 显式代理只绑定本机监听，不获取系统代理写入权。验证 local_proxy。
#pragma once
#include "control-session.hpp"
#include "ports/local-catalog-store.hpp"
#include "ports/local-proxy-port.hpp"
#include "ports/session-start.hpp"
#include <functional>
#include <memory>
#include <mutex>
namespace nuclearboat::sdk::application {
class LocalProxySession final {
public:
    using Store = std::function<std::unique_ptr<LocalCatalogStore>()>;
    LocalProxySession(LocalProxyPort& runtime, const SystemProxyLease& lease, Store store)
        : runtime_(runtime), lease_(lease), store_(std::move(store)) {}
    ~LocalProxySession();
    SessionStartReceipt start(const SessionStartRequest& request);
    bool stop() noexcept;

private:
    bool release() noexcept;
    LocalProxyPort& runtime_;
    const SystemProxyLease& lease_;
    Store store_;
    std::unique_ptr<ControlSession> session_;
    std::mutex mutex_;
};
} // namespace nuclearboat::sdk::application
