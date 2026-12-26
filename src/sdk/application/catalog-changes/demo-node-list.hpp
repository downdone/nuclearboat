// M16 · HOME-01、DATA-02、DATA-05 · 解析隔离演示清单，不持有真实节点或目录写入能力。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp
#pragma once

#include "demo-node-fields.hpp"

#include <optional>
#include <string_view>

namespace nuclearboat::sdk::application {

using domain::DemoNode;
using domain::DemoNodeList;

// 输入为授权文件或内置样例的完整 UTF-8 字节。任意一项无效即整批拒绝。
[[nodiscard]] std::optional<DemoNodeList> parseDemoNodeList(std::string_view bytes);

// 仅模拟接收，不能传入路径、地址或自定义内容。
[[nodiscard]] std::optional<DemoNodeList> demoListSample();

} // namespace nuclearboat::sdk::application
