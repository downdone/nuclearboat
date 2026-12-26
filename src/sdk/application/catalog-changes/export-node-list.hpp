// M16 · 仅导出已确认版本的公开投影，不接收路径、凭据和完整存储记录。
// 验证 U16、B07。写出与可连接目录提交无关。
#pragma once
#include "error-codes.hpp"
#include "ports/export-node-list-port.hpp"
namespace nuclearboat::sdk::application {
[[nodiscard]] std::variant<ExportReceipt, foundation::ErrorCode>
exportNodeList(NodeListExportWriter& writer, AuthorizedExport request,
               std::span<const PublicExportNode> nodes, std::stop_token stop);
} // namespace nuclearboat::sdk::application
