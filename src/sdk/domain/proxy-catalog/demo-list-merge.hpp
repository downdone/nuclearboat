// M18 · DATA-02 · 按输入顺序计算演示清单同名策略，不能从真实目录查找身份。
// 验证　tests/sdk/domain/proxy-catalog/proxy-catalog.unit-tests.cpp
#pragma once

#include "demo-node-fields.hpp"

#include <cstdint>
#include <optional>

namespace nuclearboat::sdk::domain {

enum class DemoPolicy { Skip, Overwrite, Rename };
struct DemoMerge {
    DemoNodeList nodes;
    std::uint32_t added{};
    std::uint32_t overwritten{};
    std::uint32_t skipped{};
    std::uint32_t renamed{};
};

// 当前清单须为名称唯一的本地组，来源分组不参与同名判定。失败不产生部分结果。
[[nodiscard]] std::optional<DemoMerge> mergeDemoList(const DemoNodeList& current,
                                                     const DemoNodeList& incoming,
                                                     DemoPolicy policy = DemoPolicy::Skip);

} // namespace nuclearboat::sdk::domain
