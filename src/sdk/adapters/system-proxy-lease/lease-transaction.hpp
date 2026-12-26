// M21 · 默认连接的独占写入和恢复。记录锁与宿主单实例锁不同，锁内禁止等待守护应答。
// 验证 U21、B07、B09。存储与默认连接端口必须独立于普通配置库。
#pragma once
#include "default-connection.hpp"
#include "diagnostics.hpp"
#include "ports/lease-recovery-port.hpp"
#include "system-proxy-lease.hpp"

namespace nuclearboat::sdk::adapters {
struct RecoveryRecord {
    application::LeaseBinding binding;
    DefaultConnection original, planned;
    LeasePhase phase{LeasePhase::Prepared};
    bool externalChange{};
    bool watchReleaseAllowed{};
    bool operator==(const RecoveryRecord&) const = default;
};
[[nodiscard]] bool validRecoveryRecord(const RecoveryRecord& record);
class RecoveryJournal {
public:
    virtual ~RecoveryJournal() = default;
    [[nodiscard]] virtual bool lock() = 0;
    virtual void unlock() noexcept = 0;
    // 读取失败与记录不存在必须分开，写入成功须已持久化。
    [[nodiscard]] virtual bool load(std::optional<RecoveryRecord>& record) = 0;
    [[nodiscard]] virtual bool save(const RecoveryRecord& record) = 0;
};
class ConnectionSettings {
public:
    virtual ~ConnectionSettings() = default;
    [[nodiscard]] virtual std::optional<DefaultConnection> read() = 0;
    // 即使写入返回失败也可能已有部分副作用。
    [[nodiscard]] virtual bool write(const DefaultConnection& value) = 0;
    [[nodiscard]] virtual bool notifyRefresh() = 0;
};
class GuardReadiness {
public:
    virtual ~GuardReadiness() = default;
    [[nodiscard]] virtual bool prepare(application::LeaseBinding binding) = 0;
    [[nodiscard]] virtual bool alive(application::LeaseBinding binding) const noexcept = 0;
};
[[nodiscard]] application::EndpointReference referenceToService(const DefaultConnection& value,
                                                                application::LeaseBinding binding);
class LeaseTransaction final : public application::LeaseRecoveryPort {
public:
    LeaseTransaction(RecoveryJournal& journal, ConnectionSettings& settings, GuardReadiness* guard,
                     foundation::DiagnosticEventSink* diagnostics = nullptr) noexcept
        : journal_(journal), settings_(settings), guard_(guard), diagnostics_(diagnostics) {}
    [[nodiscard]] application::Acquisition acquire(application::LeaseBinding binding,
                                                   std::stop_token stop = {}) override;
    [[nodiscard]] application::ReturnFacts restore(application::LeaseBinding binding) override;
    [[nodiscard]] application::ReturnFacts
    inspectReturn(application::LeaseBinding binding) override;

private:
    [[nodiscard]] application::ReturnFacts examine(application::LeaseBinding binding,
                                                   bool restoring);
    // 写前退出时持久化可能再次失败，同一宿主仍必须保留禁止还原的事实。
    std::optional<application::LeaseBinding> withdrawn_;
    RecoveryJournal& journal_;
    ConnectionSettings& settings_;
    GuardReadiness* guard_;
    foundation::DiagnosticEventSink* diagnostics_;
};
} // namespace nuclearboat::sdk::adapters
