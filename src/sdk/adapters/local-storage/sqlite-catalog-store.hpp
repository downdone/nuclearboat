// M22 · Windows 业务库。构造不访问文件，所有读写与关闭都在目录工作线程内完成。
// 验证　tests/sdk/adapters/local-storage/local-storage.unit-tests.cpp、B07
#pragma once

#include "ports/local-catalog-store.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

namespace nuclearboat::sdk::adapters {

class SqliteCatalogStore final : public application::LocalCatalogStore {
public:
    explicit SqliteCatalogStore(std::filesystem::path databasePath);
    [[nodiscard]] std::optional<application::ProtectedAuthentication>
    protectAuthentication(const application::LocalNode& target, std::string_view user,
                          std::string_view password) override;
    [[nodiscard]] std::optional<application::ProtectedAuthentication>
    protectSubscriptionSource(std::uint64_t id, std::string_view url, std::string_view userAgent,
                              std::string_view filter, std::uint32_t limit) override;
    [[nodiscard]] bool
    withSubscriptionSource(const application::LocalSubscription& source,
                           const application::SubscriptionSourceReceiver& receive) override;
    [[nodiscard]] bool
    withSubscriptionAccount(const application::LocalNode& node,
                            const std::function<void(std::string_view)>& receive) override;
    [[nodiscard]] std::optional<application::LocalCatalog> readCatalog() override;
    [[nodiscard]] application::CommitState
    saveCatalog(const application::CatalogWrite& write,
                const application::LocalCatalog& candidate) override;
    [[nodiscard]] std::optional<application::CommitReceipt>
    inspectCommit(std::string_view changeId) const override;

private:
    std::filesystem::path databasePath_;
    std::optional<application::CatalogWrite> lastAttempt_;
};

} // namespace nuclearboat::sdk::adapters
