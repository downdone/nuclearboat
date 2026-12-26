// M18 · 订阅只接受 proxies 下的平面节点，完整校验成功后才允许过滤。
// 验证 U18、U16-5。认证字段仅交给 M16 立即保护，不进入摘要和错误。
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace nuclearboat::sdk::domain {

enum class SubscriptionProtocol { Http, Socks5, Vless };

struct SubscriptionNode {
    std::string name;
    SubscriptionProtocol protocol;
    std::string host;
    int port;
    std::string username;
    std::string password; // VLESS 在此传递 UUID。
    bool tls{};
    bool vision{};
    bool tcpFastOpen{};
};

// 限同一来源，账户只用于本次比对。凭据、可变名称和成员顺序都不是持久 ID。
struct SubscriptionMember {
    std::uint64_t id;
    SubscriptionProtocol protocol;
    std::string_view host;
    int port;
    std::string account;
};

// 按输入顺序返回原 ID，零代表新成员。身份歧义或本组丢失受保护引用时拒绝整批。
[[nodiscard]] std::optional<std::vector<std::uint64_t>>
retainedSubscriptionIds(std::span<const SubscriptionMember> previous,
                        std::span<const SubscriptionNode> next, std::uint64_t selectedId,
                        std::uint64_t activeId);

[[nodiscard]] bool validSubscriptionOptions(std::string_view name, std::string_view filter,
                                            std::uint32_t limit) noexcept;
// 空名称留给 M16 按当前目录生成，不从远程链接提取。
[[nodiscard]] std::optional<std::string> subscriptionGroupName(std::string_view name);
// 旧库允许回读曾经合规的名称。判定新名称冲突时只对旧名称去除隐藏标记。
[[nodiscard]] bool validStoredSubscriptionName(std::string_view name) noexcept;
[[nodiscard]] bool subscriptionNameConflicts(std::string_view existing,
                                             std::string_view proposed) noexcept;
[[nodiscard]] bool sameSubscriptionName(std::string_view left, std::string_view right) noexcept;
// 重命名必须得到不同的非空规范名称，不能触发新增订阅的自动编号。
[[nodiscard]] std::optional<std::string> renamedSubscriptionGroup(std::string_view current,
                                                                  std::string_view input);
[[nodiscard]] bool validSubscriptionNodeName(std::string_view name) noexcept;
[[nodiscard]] std::optional<std::vector<SubscriptionNode>>
parseSubscriptionNodes(std::string_view body, std::stop_token stop = {});

// 下载来源可包含其他 Clash 配置节，只有唯一的顶层 proxies 序列可作为输入。
[[nodiscard]] std::optional<std::vector<SubscriptionNode>>
parseSubscriptionFeed(std::string_view body, std::stop_token stop = {});
} // namespace nuclearboat::sdk::domain
