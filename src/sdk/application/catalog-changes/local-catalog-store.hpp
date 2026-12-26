// M16 · 节点与自建配置的存储端口。节点只携带受保护的认证材料。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp、B07
#pragma once

#include "ports/control-mode.hpp"
#include "ports/proxy-catalog-store.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nuclearboat::sdk::application {

inline constexpr std::size_t maxLocalNodes = 500;
// 每次目录修订最多发出一整批 ID。刷新删去前置节点后，不能再以现有序号约束旧 ID。
[[nodiscard]] inline constexpr std::uint64_t maxIssuedNodeId(std::uint64_t revision) noexcept {
    constexpr auto limit = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (!revision)
        return 0;
    return revision - 1 > (limit - 1) / maxLocalNodes
               ? limit
               : 1 + (revision - 1) * maxLocalNodes;
}
inline constexpr std::size_t maxLocalProfiles = 64;
// 最大可显示时间 9999-12-31 23:59:59 UTC。
inline constexpr std::uint64_t maxProfileUpdatedAtUtc = 253402300799ULL;

using ProtectedAuthentication = std::vector<std::uint8_t>;
inline constexpr std::size_t maxProtectedBytes = 4096;
inline constexpr std::size_t maxProtectedSourceBytes = 8192;

struct LocalSubscription {
    std::uint64_t id;
    std::string name;
    std::uint64_t updatedAtUtc;
    ProtectedAuthentication protectedSource;
    bool operator==(const LocalSubscription&) const = default;
};

struct LocalVlessOptions {
    bool tls{true};
    bool vision{};
    bool multiplex{};
    bool tcpFastOpen{};
    bool xudp{};
    bool operator==(const LocalVlessOptions&) const = default;
};

// 显式组合保证未知加密方法不会被解释为另一种协议。
enum class LocalPasswordProtocol { Http, Socks5, ShadowsocksAes128Gcm, TrojanTls };

[[nodiscard]] constexpr bool requiresSinglePassword(LocalPasswordProtocol protocol) noexcept {
    return protocol == LocalPasswordProtocol::ShadowsocksAes128Gcm ||
           protocol == LocalPasswordProtocol::TrojanTls;
}

[[nodiscard]] constexpr const char* passwordProtocolName(LocalPasswordProtocol protocol) noexcept {
    switch (protocol) {
    case LocalPasswordProtocol::Http:
        return "HTTP";
    case LocalPasswordProtocol::Socks5:
        return "SOCKS5";
    case LocalPasswordProtocol::ShadowsocksAes128Gcm:
        return "Shadowsocks";
    case LocalPasswordProtocol::TrojanTls:
        return "Trojan";
    }
    return "";
}
struct LocalNode {
    std::uint64_t id;
    std::string host;
    int port;
    std::string name;
    bool favorite = false;
    ProtectedAuthentication authentication{};
    std::optional<LocalVlessOptions> vless{};
    LocalPasswordProtocol passwordProtocol{LocalPasswordProtocol::Http};
    std::uint64_t subscriptionId{}; // 零表示本地节点。
    std::string certificateName{};  // 空串按连接地址校验。身份是认证材料绑定的一部分。
    bool passwordTcpFastOpen{};     // VLESS 继续使用自身选项，两个来源互斥。
    bool operator==(const LocalNode&) const = default;
};

struct LocalNodeEdit {
    std::uint64_t id;
    std::uint64_t revision;
    bool favorite;
};

// 内置规则由 M15 投影，存储只保留用户创建的规则。更新时间为 UTC 秒。
struct LocalRoutingProfile {
    std::uint64_t id;
    std::string name;
    std::string rules;
    std::uint64_t updatedAtUtc;
    bool operator==(const LocalRoutingProfile&) const = default;
};

struct LocalCatalog {
    CatalogVersions versions{1, 1};
    std::vector<LocalNode> nodes;
    std::optional<std::uint64_t> selected;
    std::vector<LocalRoutingProfile> profiles{};
    std::vector<LocalSubscription> subscriptions{};
    std::uint64_t activeProfileId{1};
    std::uint64_t defaultProfileId{1};
    ControlMode routeMode{ControlMode::Rule};
    // SQLite v15 起保留删除水位。后续追加不得复用批量导入后淘汰的 ID。
    std::uint64_t highestRemovedNodeId{};
    std::optional<std::size_t> selectedScene{};
    std::array<ControlMode, 3> sceneModes{};
    bool fallbackEnabled{};
    std::optional<std::uint64_t> fallbackGroupId{};
    bool operator==(const LocalCatalog&) const = default;
};

// 单节点 ID 通常已由清空后的目录版本覆盖。批量导入可超出此界，须另存水位。
// M16 和 M22 都从写入前的快照推导，禁止调用方自行抬高或丢弃水位。
[[nodiscard]] inline std::uint64_t clearedNodeWatermark(const LocalCatalog& before) noexcept {
    auto watermark = before.highestRemovedNodeId;
    for (const auto& node : before.nodes) {
        if (node.id > before.versions.catalogRevision + 1 && node.id > watermark)
            watermark = node.id;
    }
    return watermark;
}

// 组 1 对应本地节点。省略组表示当前所选所在组，关闭策略不得残留显式授权范围。
[[nodiscard]] inline bool validFallbackScope(const LocalCatalog& data) noexcept {
    if (!data.fallbackEnabled)
        return !data.fallbackGroupId;
    if (!data.selected)
        return false;
    if (!data.fallbackGroupId)
        return true;
    for (const auto& node : data.nodes) {
        const auto group = node.subscriptionId ? node.subscriptionId : 1;
        if (*data.fallbackGroupId == group)
            return true;
    }
    return false;
}

[[nodiscard]] inline bool fallbackPolicyChanged(const LocalCatalog& before,
                                                const LocalCatalog& after) noexcept {
    return before.fallbackEnabled != after.fallbackEnabled ||
           before.fallbackGroupId != after.fallbackGroupId;
}

// 端口两端都核对生效模式，不能把越界索引或不一致的场景映射当作普通模式打开。
[[nodiscard]] inline bool validRouteState(const LocalCatalog& data) noexcept {
    for (const auto mode : data.sceneModes)
        if (!validControlMode(mode))
            return false;
    return validControlMode(data.routeMode) &&
           (!data.selectedScene || (*data.selectedScene < data.sceneModes.size() &&
                                    data.sceneModes[*data.selectedScene] == data.routeMode));
}

[[nodiscard]] inline bool routeStateChanged(const LocalCatalog& before,
                                            const LocalCatalog& after) noexcept {
    return before.routeMode != after.routeMode || before.selectedScene != after.selectedScene ||
           before.sceneModes != after.sceneModes;
}

// 一次命令只允许选择策略或修改一个场景。非当前映射不得夹带生效模式变化。
[[nodiscard]] inline bool validRouteChange(const LocalCatalog& before,
                                           const LocalCatalog& after) noexcept {
    if (!validRouteState(after))
        return false;
    std::size_t changes{};
    for (std::size_t i = 0; i < after.sceneModes.size(); ++i) {
        if (before.sceneModes[i] == after.sceneModes[i])
            continue;
        if (++changes > 1 || before.selectedScene != after.selectedScene ||
            (after.selectedScene != i && before.routeMode != after.routeMode))
            return false;
    }
    return true;
}

using SubscriptionSourceReceiver =
    std::function<void(std::string_view url, std::string_view userAgent, std::string_view filter,
                       std::uint32_t limit)>;

// 单一串行工作者独占。读取失败不能当作空目录。写入未明仅核查同一 changeId。
class LocalCatalogStore : public ProxyCatalogStore {
public:
    // 未装配保护能力时，带认证输入必须失败，不能静默保存为无认证节点。
    [[nodiscard]] virtual std::optional<ProtectedAuthentication>
    protectAuthentication(const LocalNode&, std::string_view, std::string_view) {
        return {};
    }
    [[nodiscard]] virtual std::optional<ProtectedAuthentication>
    protectSubscriptionSource(std::uint64_t, std::string_view, std::string_view, std::string_view,
                              std::uint32_t) {
        return {};
    }
    // 仅在本次回调中提供解包视图，HTTP 和 SOCKS5 只交付用户名，VLESS 以 UUID 为账户。
    [[nodiscard]] virtual bool withSubscriptionSource(const LocalSubscription&,
                                                      const SubscriptionSourceReceiver&) {
        return false;
    }
    [[nodiscard]] virtual bool
    withSubscriptionAccount(const LocalNode&, const std::function<void(std::string_view)>&) {
        return false;
    }
    [[nodiscard]] virtual std::optional<LocalCatalog> readCatalog() = 0;
    [[nodiscard]] virtual CommitState saveCatalog(const CatalogWrite& write,
                                                  const LocalCatalog& candidate) = 0;
};

} // namespace nuclearboat::sdk::application
