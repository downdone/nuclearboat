// M16 · DATA-03 清单导出与回读共用 M18 的字段限制，拒绝漏项、超量及损坏的回执。
// 验证 U16、B07、E2E-22。适配器异常内容禁止进入公开事件。
#include "export-node-list.hpp"
#include "demo-node-fields.hpp"
namespace nuclearboat::sdk::application {
using foundation::ErrorCode;
std::variant<ExportReceipt, ErrorCode> exportNodeList(NodeListExportWriter& writer,
                                                      AuthorizedExport request,
                                                      std::span<const PublicExportNode> nodes,
                                                      std::stop_token stop) {
    if (!request.valid() || nodes.empty() || nodes.size() > domain::maxDemoNodes)
        return ErrorCode::InvalidInput;
    for (const auto& node : nodes)
        if (node.group.empty() ||
            !domain::validDemoNodeFields(node.name, node.protocol, node.group))
            return ErrorCode::InvalidInput;
    try {
        // 已取消时也由写端领取并核销授权。替换完成后只认适配器的最终回执。
        const auto result = writer.writeNodeList(request, nodes, stop);
        if (const auto* receipt = std::get_if<ExportReceipt>(&result)) {
            if (receipt->count != nodes.size() || !receipt->bytes || receipt->bytes > 1024 * 1024)
                return ErrorCode::Unconfirmed;
            return *receipt;
        }
        switch (std::get<ExportFailure>(result)) {
        case ExportFailure::Expired:
            return ErrorCode::RequestExpired;
        case ExportFailure::Cancelled:
            return ErrorCode::Cancelled;
        case ExportFailure::Unavailable:
            return ErrorCode::Unavailable;
        case ExportFailure::InvalidInput:
        case ExportFailure::TooLarge:
        case ExportFailure::Unauthorized:
            return ErrorCode::InvalidInput;
        }
    } catch (...) {
        // 未知写出结果绝不自动重试，也不触发业务数据库的提交补查。
        return ErrorCode::Unconfirmed;
    }
    return ErrorCode::Internal;
}
} // namespace nuclearboat::sdk::application
