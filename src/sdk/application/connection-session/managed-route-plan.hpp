// M15 → M20 · 已确认版本内的代理成员及有序受限规则。没有自由格式配置或显示名。
// 验证 U15、U20 与 B06。认证提供方在构造候选时同步调用一次，不能保留接收者。
#pragma once

#include "ports/control-mode.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nuclearboat::sdk::application {
struct ManagedVlessOptions {
    bool tls{true};
    bool vision{};
    bool multiplex{};
    bool tcpFastOpen{};
    bool xudp{};
    bool operator==(const ManagedVlessOptions&) const = default;
};

enum class ManagedPasswordProtocol { Http, Socks5, ShadowsocksAes128Gcm, TrojanTls };
struct ManagedProxyMember {
    std::uint64_t id;
    std::string host;
    int port;
    std::vector<std::uint8_t> authentication{};
    std::optional<ManagedVlessOptions> vless{};
    ManagedPasswordProtocol passwordProtocol{ManagedPasswordProtocol::Http};
    std::string certificateName{}; // 仅替换本成员的 TLS 身份，不能改写拨号地址。
    bool passwordTcpFastOpen{};    // VLESS 继续使用自身选项，两个来源互斥。
    bool operator==(const ManagedProxyMember&) const = default;
};

struct ManagedRoutePlan {
    std::uint64_t catalogRevision;
    std::uint64_t runtimeRevision;
    std::uint64_t builtinRevision;
    std::uint64_t selectedId;
    std::vector<ManagedProxyMember> members;
    std::uint64_t activeProfileId{1};
    std::string routingRules{"MATCH,PROXY\n"};
    ControlMode routeMode{ControlMode::Rule};
    // 仅限既有代次的重载。重启总是使用用户选择，直连没有回退出口。
    std::optional<std::uint64_t> fallbackNodeId{};
    [[nodiscard]] std::uint64_t selectorId() const noexcept {
        return fallbackNodeId.value_or(selectedId);
    }
    bool operator==(const ManagedRoutePlan&) const = default;
};

using ReceiveNodeCredentials = std::function<void(std::string_view, std::string_view)>;
using ReadMemberCredentials =
    std::function<bool(const ManagedProxyMember&, const ReceiveNodeCredentials&)>;
} // namespace nuclearboat::sdk::application
