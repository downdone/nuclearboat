// M15 → M20 · 仅显式 HTTP 入口。先冻结计划，确认监听后才开放读写，停止前先撤销能力。验证 B07。
#pragma once
#include "control-service-port.hpp"
#include "managed-route-plan.hpp"
#include <stop_token>
namespace nuclearboat::sdk::application {
class LocalProxyPort {
public:
    virtual ~LocalProxyPort() = default;
    virtual ControlServicePort* prepare(ManagedRoutePlan plan, std::stop_token stop) = 0;
    virtual bool publish(std::uint64_t generation) = 0;
    virtual void withdraw() noexcept = 0;
    virtual void discard() noexcept = 0;
};
} // namespace nuclearboat::sdk::application
