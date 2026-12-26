// M22 · HTTP 与 SOCKS5 绑定成对凭据，VLESS 绑定 UUID，Shadowsocks 和 Trojan 各自绑定密码。
// 验证 U22-1、B07。明文视图仅在调用期间有效，解包后立即清理系统缓冲区。
#pragma once
#include "ports/local-catalog-store.hpp"
#include <cstdint>
#include <functional>

namespace nuclearboat::sdk::adapters {
// v7 和 v8 分别追加单密码协议，旧值固定。禁止根据是否有密文猜测协议。
enum class StoredNodeProtocol : std::uint64_t {
    Http = 0,
    Vless = 1,
    Socks5 = 2,
    ShadowsocksAes128Gcm = 3,
    TrojanTls = 4
};
[[nodiscard]] std::optional<StoredNodeProtocol>
storedNodeProtocol(const application::LocalNode& node);

[[nodiscard]] std::optional<application::ProtectedAuthentication>
protectNodeAuthentication(const application::LocalNode& target, std::string_view username,
                          std::string_view password);
using NodeAuthenticationReader = std::function<void(std::string_view, std::string_view)>;
[[nodiscard]] bool readNodeAuthentication(const application::LocalNode& target,
                                          const NodeAuthenticationReader& read);
} // namespace nuclearboat::sdk::adapters
