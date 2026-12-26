// M16 · sdk/application/catalog-changes · 按双版本准备目录变更，提交未明时只按原 changeId 核查。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp
#include "catalog-changes.hpp"

namespace nuclearboat::sdk::application {

CatalogPreparation prepareCatalogChange(CatalogVersions expected, CatalogVersions current,
                                        const domain::CatalogChange& change) {
    if (expected.catalogRevision != current.catalogRevision) {
        return RevisionConflict::Catalog;
    }
    if (expected.runtimeRevision != current.runtimeRevision) {
        return RevisionConflict::Runtime;
    }
    return domain::compareCatalog(change);
}

CommitState reconcileCommit(const ProxyCatalogStore& store, const CatalogWrite& write) {
    if (write.changeId.empty()) {
        return CommitState::Unknown;
    }
    const auto receipt = store.inspectCommit(write.changeId);
    if (!receipt || receipt->write != write) {
        return CommitState::Unknown;
    }
    return receipt->state;
}

} // namespace nuclearboat::sdk::application
