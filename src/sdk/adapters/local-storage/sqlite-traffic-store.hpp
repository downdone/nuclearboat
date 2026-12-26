// M22 · 独立小时流量库，统计增量与当前流的采样水位一并提交。验证 U22、I8、B07-8。
#pragma once

#include "ports/traffic-store.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace nuclearboat::sdk::adapters {

class SqliteTrafficStore final : public application::TrafficStore {
public:
    explicit SqliteTrafficStore(std::filesystem::path databasePath);
    [[nodiscard]] std::optional<std::uint64_t> beginStream() override;
    [[nodiscard]] bool accumulate(const application::TrafficWrite& write) override;
    [[nodiscard]] std::optional<std::vector<application::TrafficHour>>
    readHours(std::uint64_t first, std::uint64_t end) override;

private:
    std::filesystem::path databasePath_;
};

} // namespace nuclearboat::sdk::adapters
