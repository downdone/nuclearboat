// M16 · DATA-03 写出权限只绑定本次目标。M22 只接收三个公开字段，不持有真实目录。
// 验证 U16、U22、B07。写入成功只在原子替换后成立，晚到的取消不能改变写出结果。
#pragma once
#include <cstdint>
#include <span>
#include <stop_token>
#include <string>
#include <variant>
namespace nuclearboat::sdk::application {
struct WriteToken {
    std::uint64_t value;
    bool operator==(const WriteToken&) const = default;
};
struct AuthorizedExport {
    WriteToken token;
    std::uint64_t instance;
    [[nodiscard]] bool valid() const noexcept { return token.value && instance; }
};
struct PublicExportNode {
    std::string name, protocol, group;
    bool operator==(const PublicExportNode&) const = default;
};
struct ExportReceipt {
    std::uint32_t count;
    std::uint64_t bytes;
    bool operator==(const ExportReceipt&) const = default;
};
enum class ExportFailure { Unauthorized, Expired, TooLarge, Cancelled, Unavailable, InvalidInput };
using ExportOutcome = std::variant<ExportReceipt, ExportFailure>;
class NodeListExportWriter {
public:
    virtual ~NodeListExportWriter() = default;
    [[nodiscard]] virtual ExportOutcome writeNodeList(AuthorizedExport request,
                                                      std::span<const PublicExportNode> nodes,
                                                      std::stop_token stop) = 0;
};
} // namespace nuclearboat::sdk::application
