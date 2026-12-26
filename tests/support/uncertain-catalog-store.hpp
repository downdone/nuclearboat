// I6、E2E-01 · 注入同一变更首次回执丢失，只在下一次独立只读核查才有结论。
#pragma once

#include "ports/local-catalog-store.hpp"
#include <atomic>
#include <optional>
#include <string_view>

namespace nuclearboat::tests {
class UncertainCatalogStore final : public sdk::application::LocalCatalogStore {
public:
    explicit UncertainCatalogStore(bool committed) : committed_(committed) {}
    std::atomic_int writes{};
    mutable std::atomic_int inspections{};
    std::optional<sdk::application::LocalCatalog> readCatalog() override { return data_; }
    sdk::application::CommitState
    saveCatalog(const sdk::application::CatalogWrite& write,
                const sdk::application::LocalCatalog& candidate) override {
        ++writes;
        last_ = write;
        if (committed_)
            data_ = candidate;
        return sdk::application::CommitState::Unknown;
    }
    std::optional<sdk::application::CommitReceipt>
    inspectCommit(std::string_view id) const override {
        using namespace sdk::application;
        if (!last_ || last_->changeId != id || ++inspections < 2)
            return {};
        return CommitReceipt{*last_,
                             committed_ ? CommitState::Committed : CommitState::NotCommitted};
    }

private:
    bool committed_;
    sdk::application::LocalCatalog data_;
    std::optional<sdk::application::CatalogWrite> last_;
};
} // namespace nuclearboat::tests
