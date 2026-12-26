// M22 · D17.1 · 与目录共用 SQLite 事务实现，偏好仅按自身版本提交和回读。
// 验证　tests/sdk/adapters/local-storage/local-storage.unit-tests.cpp、B07-8
#pragma once

#include "ports/preference-store.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>

namespace nuclearboat::sdk::adapters {

// 在目录工作线程先完成 readCatalog()。偏好端口无权创建数据库或迁移目录。
class SqlitePreferenceStore final : public application::PreferenceStore {
public:
    explicit SqlitePreferenceStore(std::filesystem::path databasePath);
    [[nodiscard]] std::optional<application::PreferenceSnapshot> readPreferences() override;
    [[nodiscard]] std::optional<application::PreferenceSnapshot>
    savePreferences(std::uint64_t expectedRevision,
                    const application::PreferenceSnapshot& candidate) override;

private:
    std::filesystem::path databasePath_;
};

} // namespace nuclearboat::sdk::adapters
