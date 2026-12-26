// M21 · 当前用户独立恢复记录。恢复锁不依赖业务数据库和启动资格。
// 验证 U21、B13。所有读取、替换和清理都要求持有同一文件锁。
#pragma once
#include "lease-transaction.hpp"
#include <filesystem>
#include <memory>

namespace nuclearboat::sdk::adapters {
class ProtectedJournal final : public RecoveryJournal {
public:
    explicit ProtectedJournal(std::filesystem::path directory);
    ~ProtectedJournal() override;
    // 监视进程全程持有。独立重启核查也必须先取得该资格，避免把结清误作进程退出。
    [[nodiscard]] std::shared_ptr<void> holdWatchSlot() const;
    [[nodiscard]] bool lock() override;
    void unlock() noexcept override;
    [[nodiscard]] bool load(std::optional<RecoveryRecord>& record) override;
    [[nodiscard]] bool save(const RecoveryRecord& record) override;
    [[nodiscard]] bool clearFinished(application::LeaseBinding binding);

private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace nuclearboat::sdk::adapters
