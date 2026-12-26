// M22 · 当前用户 DPAPI 绑定协议、端点、证书校验身份和节点 ID，禁止跨节点搬用。
// 验证 local-storage.unit-tests.cpp。失败不尝试其他保护方式，也不回传操作系统错误原文。
#define WIN32_LEAN_AND_MEAN
#include "node-authentication.hpp"
#include <array>
#include <cstring>
#include <string>
#include <windows.h>

// MinGW 的 wincrypt.h 会引入 dpapi.h，必须先定义 Win32 类型。
#include <wincrypt.h>

namespace nuclearboat::sdk::adapters {
using namespace application;
namespace {
// 直接读库与凭据回调都须检查身份。这里不规范化名字，以免不同输入共用一个绑定。
bool validCertificateName(std::string_view name) {
    if (name.size() > 253 || name.find('.') == name.npos)
        return false;
    constexpr std::string_view letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    for (;;) {
        const auto dot = name.find('.');
        const auto label = name.substr(0, dot);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-' ||
            label.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-") != label.npos)
            return false;
        if (dot == name.npos)
            return label.find_first_of(letters) != label.npos;
        name.remove_prefix(dot + 1);
    }
}
} // namespace

std::optional<StoredNodeProtocol> storedNodeProtocol(const LocalNode& node) {
    // TFO 不属于认证身份。VLESS 仅接受自己的传输选项，不能混用两种表示。
    if (node.vless && node.passwordTcpFastOpen)
        return {};
    if (!node.certificateName.empty() &&
        (node.subscriptionId || !validCertificateName(node.certificateName) ||
         !(node.passwordProtocol == LocalPasswordProtocol::TrojanTls ||
           (node.vless && node.vless->tls))))
        return {};
    switch (node.passwordProtocol) {
    case LocalPasswordProtocol::Http:
        return node.vless ? StoredNodeProtocol::Vless : StoredNodeProtocol::Http;
    case LocalPasswordProtocol::Socks5:
        if (!node.vless)
            return StoredNodeProtocol::Socks5;
        break;
    case LocalPasswordProtocol::ShadowsocksAes128Gcm:
        if (!node.vless && !node.subscriptionId)
            return StoredNodeProtocol::ShadowsocksAes128Gcm;
        break;
    case LocalPasswordProtocol::TrojanTls:
        if (!node.vless && !node.subscriptionId)
            return StoredNodeProtocol::TrojanTls;
        break;
    }
    return {};
}

namespace {
constexpr std::size_t maxField = 128;
struct SystemOutput {
    DATA_BLOB data{};
    ~SystemOutput() {
        if (data.pbData) {
            SecureZeroMemory(data.pbData, data.cbData);
            LocalFree(data.pbData);
        }
    }
};
struct Input {
    std::array<BYTE, 2 + maxField * 2> bytes{};
    ~Input() { SecureZeroMemory(bytes.data(), bytes.size()); }
};
std::optional<std::string> context(const LocalNode& node) {
    const auto protocol = storedNodeProtocol(node);
    if (!protocol || !node.id || node.host.empty() || node.host.size() > 253 || node.port < 1 ||
        node.port > 65535)
        return {};
    // 旧上下文逐字节保留。相同端点和 ID 也不能跨协议或算法借用凭据。
    const auto endpoint =
        std::to_string(node.id) + "/" + node.host + "/" + std::to_string(node.port);
    switch (*protocol) {
    case StoredNodeProtocol::Http:
        return "nuclearboat/http/1/" + endpoint;
    case StoredNodeProtocol::Vless:
        if (!node.certificateName.empty())
            return "nuclearboat/vless/2/" + endpoint + "/" + node.certificateName;
        return "nuclearboat/vless/1/" + endpoint;
    case StoredNodeProtocol::Socks5:
        return "nuclearboat/socks5/1/" + endpoint;
    case StoredNodeProtocol::ShadowsocksAes128Gcm:
        return "nuclearboat/shadowsocks/aes-128-gcm/tcp/1/" + endpoint;
    case StoredNodeProtocol::TrojanTls:
        if (!node.certificateName.empty())
            return "nuclearboat/trojan/tcp/tls/2/" + endpoint + "/" + node.certificateName;
        return "nuclearboat/trojan/tcp/tls/1/" + endpoint;
    }
    return {};
}
DATA_BLOB entropy(std::string& binding) {
    return {static_cast<DWORD>(binding.size()), reinterpret_cast<BYTE*>(binding.data())};
}
bool allowed(const LocalNode& target, std::string_view user, std::string_view password) {
    if (requiresSinglePassword(target.passwordProtocol))
        return user.empty() && !password.empty() && password.size() <= maxField &&
               password.find_first_of("\r\n\0", 0, 3) == password.npos &&
               !password.starts_with("\xef\xbb\xbf") &&
               MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, password.data(),
                                   static_cast<int>(password.size()), nullptr, 0) > 0;
    if (target.vless)
        return user.empty() && password.size() == 36 &&
               password.find_first_not_of("0123456789abcdefABCDEF-") == password.npos;
    return !user.empty() && user.size() <= maxField && !password.empty() &&
           password.size() <= maxField && user.find(':') == user.npos &&
           user.find_first_of("\r\n\0", 0, 3) == user.npos &&
           password.find_first_of("\r\n\0", 0, 3) == password.npos;
}
} // namespace

std::optional<ProtectedAuthentication> protectNodeAuthentication(const LocalNode& target,
                                                                 std::string_view user,
                                                                 std::string_view password) {
    auto binding = context(target);
    if (!binding || !allowed(target, user, password))
        return {};
    Input plain;
    plain.bytes[0] = 1;
    plain.bytes[1] = static_cast<BYTE>(user.size());
    if (!user.empty())
        std::memcpy(plain.bytes.data() + 2, user.data(), user.size());
    std::memcpy(plain.bytes.data() + 2 + user.size(), password.data(), password.size());
    DATA_BLOB input{static_cast<DWORD>(2 + user.size() + password.size()), plain.bytes.data()};
    auto extra = entropy(*binding);
    SystemOutput output;
    if (!CryptProtectData(&input, nullptr, &extra, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                          &output.data) ||
        !output.data.pbData || !output.data.cbData || output.data.cbData > maxProtectedBytes)
        return {};
    return ProtectedAuthentication(output.data.pbData, output.data.pbData + output.data.cbData);
}

bool readNodeAuthentication(const LocalNode& target, const NodeAuthenticationReader& read) {
    const auto& value = target.authentication;
    auto binding = context(target);
    if (!binding || value.empty() || value.size() > maxProtectedBytes || !read)
        return false;
    DATA_BLOB input{static_cast<DWORD>(value.size()), const_cast<BYTE*>(value.data())};
    auto extra = entropy(*binding);
    SystemOutput output;
    if (!CryptUnprotectData(&input, nullptr, &extra, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                            &output.data))
        return false;
    const auto size = output.data.cbData;
    const auto* bytes = output.data.pbData;
    // 单密码协议可只有一字节密码及两字节包头。其他协议仍由 allowed 检查各自形状。
    if (!bytes || size < 3 || bytes[0] != 1 || size <= 2u + bytes[1])
        return false;
    std::string_view pair(reinterpret_cast<const char*>(bytes + 2), size - 2);
    const auto user = pair.substr(0, bytes[1]);
    const auto password = pair.substr(bytes[1]);
    if (!allowed(target, user, password))
        return false;
    read(user, password);
    return true;
}
} // namespace nuclearboat::sdk::adapters
