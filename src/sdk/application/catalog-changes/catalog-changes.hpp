// M16 · sdk/application/catalog-changes · 按双版本准备目录变更，提交未明时只按原 changeId 核查。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp
#pragma once

#include "ports/proxy-catalog-store.hpp"
#include "proxy-catalog.hpp"

#include <variant>

namespace nuclearboat::sdk::application {

enum class RevisionConflict { Catalog, Runtime };
using CatalogPreparation = std::variant<domain::CatalogDifference, RevisionConflict>;

// 同时核对版本。仅交付准备结果，不能自行改变所选节点或启动写入。
[[nodiscard]] CatalogPreparation prepareCatalogChange(CatalogVersions expected,
                                                      CatalogVersions current,
                                                      const domain::CatalogChange& change);

// 仅核查已发出的写入。不接受目标或提交前版本不同的回执。
[[nodiscard]] CommitState reconcileCommit(const ProxyCatalogStore& store,
                                          const CatalogWrite& write);

} // namespace nuclearboat::sdk::application
