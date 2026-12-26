// M22 · sdk/adapters/local-storage · 从已取得的读事务证据核查提交结论，旧快照缺记录不代表未提交。
// 验证　tests/sdk/adapters/local-storage/local-storage.unit-tests.cpp
#include "local-storage.hpp"

#include <utility>

namespace nuclearboat::sdk::adapters {

LocalCommitInspection::LocalCommitInspection(CommitObservation observation)
    : observation_(std::move(observation)) {
}

std::optional<application::CommitReceipt>
LocalCommitInspection::inspectCommit(std::string_view changeId) const {
    if (changeId.empty() || changeId != observation_.changeId) {
        return std::nullopt;
    }
    const auto& fact = observation_;
    application::CommitReceipt receipt{{fact.changeId, fact.expected, fact.proposed},
                                       application::CommitState::Unknown};
    if (!fact.writerSettled || !fact.freshSnapshot || !fact.observedVersions) {
        return receipt;
    }
    if (fact.receiptPresent && fact.observedVersions == fact.proposed) {
        receipt.state = application::CommitState::Committed;
    } else if (!fact.receiptPresent && fact.observedVersions == fact.expected) {
        receipt.state = application::CommitState::NotCommitted;
    }
    return receipt;
}

} // namespace nuclearboat::sdk::adapters
