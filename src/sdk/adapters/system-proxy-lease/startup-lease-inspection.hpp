// M21 · 桌面与独立守护使用同一个每用户互斥文件。实例析构前不得释放资格。
// 验证　U21-7、B13-5。只核查独立记录，不接触普通数据库或系统设置。
#pragma once

#include "ports/lease-recovery-port.hpp"
#include <functional>

#include <filesystem>
#include <memory>

namespace nuclearboat::sdk::adapters {
[[nodiscard]] std::filesystem::path currentUserDataRoot();

class ConnectionSettings;
class StartupLeaseInspection final : public application::PreviousLeaseRecovery {
public:
    explicit StartupLeaseInspection(const std::filesystem::path& root);
    using PreviousServiceEnded = std::function<bool(application::LeaseBinding)>;
    StartupLeaseInspection(const std::filesystem::path& root, ConnectionSettings& settings,
                           PreviousServiceEnded ended);
    [[nodiscard]] bool reconcilePrevious() override;
    ~StartupLeaseInspection() override;
    StartupLeaseInspection(const StartupLeaseInspection&) = delete;
    StartupLeaseInspection& operator=(const StartupLeaseInspection&) = delete;
    [[nodiscard]] explicit operator bool() const noexcept;
    [[nodiscard]] bool busy() const noexcept;
    [[nodiscard]] application::LeaseFacts inspectLease() const noexcept override;

private:
    struct Ownership;
    std::unique_ptr<Ownership> ownership_;
};
// 隔离核查宿主只装配此只读对象，没有设置写入者，HTTP 入口只供显式代理使用。
// 不得用于装配具有系统接管能力的正式会话。
class ReadOnlyControlLease final : public application::SystemProxyLease {
public:
    explicit ReadOnlyControlLease(const std::filesystem::path& root) : prior_(root) {}
    explicit operator bool() const noexcept { return static_cast<bool>(prior_); }
    bool busy() const noexcept { return prior_.busy(); }
    [[nodiscard]] application::LeaseFacts inspectLease() const noexcept override;

private:
    StartupLeaseInspection prior_;
};
} // namespace nuclearboat::sdk::adapters
