// M22 · sdk/adapters/local-storage · 从已取得的读事务证据核查提交结论，旧快照缺记录不代表未提交。
// 验证　tests/sdk/adapters/local-storage/local-storage.unit-tests.cpp
#pragma once

#include "ports/proxy-catalog-store.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace nuclearboat::sdk::adapters {

// 按次传入独立读事务的观察值。读取失败时不提供 observedVersions。
// writerSettled 表示该 changeId 已确认不会再出现迟到提交。
struct CommitObservation {
    std::string changeId;
    application::CatalogVersions expected;
    application::CatalogVersions proposed;
    std::optional<application::CatalogVersions> observedVersions;
    bool writerSettled = false;
    bool freshSnapshot = false;
    bool receiptPresent = false;
};

class LocalCommitInspection final : public application::ProxyCatalogStore {
public:
    explicit LocalCommitInspection(CommitObservation observation);
    [[nodiscard]] std::optional<application::CommitReceipt>
    inspectCommit(std::string_view changeId) const override;

private:
    CommitObservation observation_;
};

} // namespace nuclearboat::sdk::adapters
