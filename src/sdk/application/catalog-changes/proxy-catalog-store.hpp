// M16 · ProxyCatalogStore 只读核查端口。核查未明不能当作未提交。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp、B07
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace nuclearboat::sdk::application {

struct CatalogVersions {
    std::uint64_t catalogRevision;
    std::uint64_t runtimeRevision;
    bool operator==(const CatalogVersions&) const = default;
};

// 回执拥有原标识，检查对象和输入缓冲释放后仍可核对结果。
struct CatalogWrite {
    std::string changeId;
    CatalogVersions expected;
    CatalogVersions proposed;
    bool operator==(const CatalogWrite&) const = default;
};

enum class CommitState { Unknown, NotCommitted, Committed };
struct CommitReceipt {
    CatalogWrite write;
    CommitState state;
};

class ProxyCatalogStore {
public:
    virtual ~ProxyCatalogStore() = default;
    [[nodiscard]] virtual std::optional<CommitReceipt>
    inspectCommit(std::string_view changeId) const = 0;
};

} // namespace nuclearboat::sdk::application
