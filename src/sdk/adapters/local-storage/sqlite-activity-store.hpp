// M22 · 独立 SQLite 活动库。构造不访问文件，M29 在串行工作线程上调用。
// 验证　tests/sdk/adapters/local-storage/local-storage.unit-tests.cpp、B07-8
#pragma once

#include "ports/activity-store.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace nuclearboat::sdk::adapters {

class SqliteActivityStore final : public application::ActivityStore {
public:
    explicit SqliteActivityStore(std::filesystem::path databasePath);
    [[nodiscard]] bool append(application::ActivityCategory category,
                              const application::ActivityEntry& entry) override;
    [[nodiscard]] std::optional<std::vector<application::StoredActivity>>
    read(application::ActivityCategory category, std::uint64_t beforeId,
         std::size_t limit) override;
    [[nodiscard]] std::optional<std::uint64_t> eraseThrough(application::ActivityCategory category,
                                                            std::uint64_t upper) override;

private:
    std::filesystem::path databasePath_;
};

} // namespace nuclearboat::sdk::adapters
