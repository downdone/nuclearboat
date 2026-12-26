// M18 · 校验配置名、节点字段与目录差异，拒绝隐式替换选中或实际出口。
// 验证　tests/sdk/domain/proxy-catalog/proxy-catalog.unit-tests.cpp
#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nuclearboat::sdk::domain {

inline constexpr std::string_view builtinProfileName = "default.conf";

// 配置名是公开标签，不解析为文件路径。ASCII 字母不区分大小写，保留其他 UTF-8 字节。
[[nodiscard]] bool sameProfileName(std::string_view left, std::string_view right) noexcept;
[[nodiscard]] std::optional<std::string> newProfileName(std::string_view input);
[[nodiscard]] bool validRoutingDomain(std::string_view value) noexcept;

// 按 UTF-8 字节限制成对凭证。双空表示匿名或编辑保留，交由目录判定。
// 认证字段保持字节原样。单密码协议不通过虚构用户名复用成对认证。
[[nodiscard]] bool validPasswordField(std::string_view value) noexcept;
[[nodiscard]] bool validPasswordPair(std::string_view username, std::string_view password) noexcept;
[[nodiscard]] bool validVlessIdentity(std::string_view uuid) noexcept;

// 判定手动节点共用字段，不解析 URL，不进行 DNS 查询。
[[nodiscard]] bool validCertificateName(std::string_view name) noexcept;
[[nodiscard]] bool visibleManualRemark(std::string_view name) noexcept;
[[nodiscard]] bool validHttpNode(std::string_view host, int port, std::string_view remark) noexcept;

struct NodeId {
    std::string value;
    bool operator==(const NodeId&) const = default;
};

enum class CatalogAction { Refresh, Delete, Clear };
enum class ChangeRequirement { Conflict, NeedsConfirmation, DisconnectFirst, Ready };

struct CatalogChange {
    CatalogAction action;
    bool confirmed;
    std::span<const NodeId> previous;
    std::span<const NodeId> candidate;
    std::optional<NodeId> selectedNodeId;
    std::optional<NodeId> activeNodeId;
};

struct CatalogDifference {
    ChangeRequirement requirement;
    std::vector<NodeId> retained;
    std::vector<NodeId> removed;
};

// 输入是同一范围的变更前后快照。结果拥有 ID 副本，调用后可释放候选缓冲。
[[nodiscard]] CatalogDifference compareCatalog(const CatalogChange& change);

} // namespace nuclearboat::sdk::domain
