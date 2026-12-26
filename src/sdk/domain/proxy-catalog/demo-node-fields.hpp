// M18 · HOME-01、DATA-02 · 纯判定演示清单字段，不以协议名称判定真实连接能力。
// 验证　tests/sdk/domain/proxy-catalog/proxy-catalog.unit-tests.cpp
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nuclearboat::sdk::domain {

inline constexpr std::size_t maxDemoLabelBytes = 128;
inline constexpr std::size_t maxDemoNodes = 500;

struct DemoNode {
    std::string name;
    std::string protocol;
    std::string group; // 文件中只说明来源，隔离的本地组一律留空。
    bool operator==(const DemoNode&) const = default;
};
using DemoNodeList = std::vector<DemoNode>;

// 字段已经解开 JSON 转义。空 group 表示没有来源，不能据此创建或关联订阅。
[[nodiscard]] bool validDemoNodeFields(std::string_view name, std::string_view protocol,
                                       std::string_view group) noexcept;

// 从经校验的原字段生成独立本地项，清除来源并按 Unicode 空格修剪显示名称。
[[nodiscard]] std::optional<DemoNode> localDemoNode(const DemoNode& source);

} // namespace nuclearboat::sdk::domain
