// M16 · HOME-01、HOME-02 · 只读 HTTPS 来源。地址与用户代理按敏感输入处理。
// 验证 U16、U32、B07。每跳重新校验，失败时只交付错误类别，不交付部分内容。
#pragma once

#include <cstddef>
#include <stop_token>
#include <string>
#include <string_view>
#include <variant>

namespace nuclearboat::sdk::application {

inline constexpr std::size_t maxRemoteUrlBytes = 4096;
inline constexpr std::size_t maxRemoteUserAgentBytes = 256;
inline constexpr std::size_t maxRemoteBodyBytes = 1024 * 1024;

struct RemoteSource {
    std::string url;
    std::string userAgent{};
};

enum class RemoteReadFailure {
    InvalidInput,
    Unauthorized,
    Expired,
    TooLarge,
    Cancelled,
    Unavailable
};
using RemoteReadResult = std::variant<std::string, RemoteReadFailure>;

class RemoteSourceReader {
public:
    virtual ~RemoteSourceReader() = default;
    [[nodiscard]] virtual RemoteReadResult readRemote(const RemoteSource& source,
                                                      std::stop_token stop) = 0;
};

// M16 与 M32 共用输入上限。完整 URL 解析、TLS、重定向同源和总预算均由 M32 复核。
[[nodiscard]] inline bool validRemoteSource(std::string_view url,
                                            std::string_view userAgent) noexcept {
    constexpr std::string_view scheme = "https://";
    if (url.size() <= scheme.size() || url.size() > maxRemoteUrlBytes ||
        userAgent.size() > maxRemoteUserAgentBytes)
        return false;
    for (unsigned char c : userAgent)
        if (c < 0x20 || c > 0x7e)
            return false;
    for (std::size_t i = 0; i < scheme.size(); ++i) {
        const auto c = url[i];
        if ((c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) != scheme[i])
            return false;
    }
    url.remove_prefix(scheme.size());
    const auto authority = url.substr(0, url.find_first_of("/?"));
    if (authority.empty() || authority.find('@') != authority.npos ||
        url.find_first_of("#\\") != url.npos)
        return false;
    // 仅接受最短 UTF-8 标量编码。拒绝空格、C0、DEL、C1、代理项及越界码点。
    while (!url.empty()) {
        const auto first = static_cast<unsigned char>(url.front());
        url.remove_prefix(1);
        if (first <= 0x20 || first == 0x7f)
            return false;
        if (first < 0x80)
            continue;
        const std::size_t tail = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (first < 0xc2 || first > 0xf4 || url.size() < tail)
            return false;
        const auto second = static_cast<unsigned char>(url.front());
        if ((first == 0xc2 && second < 0xa0) || (first == 0xe0 && second < 0xa0) ||
            (first == 0xed && second >= 0xa0) || (first == 0xf0 && second < 0x90) ||
            (first == 0xf4 && second >= 0x90))
            return false;
        for (std::size_t i = 0; i < tail; ++i)
            if ((static_cast<unsigned char>(url[i]) & 0xc0) != 0x80)
                return false;
        url.remove_prefix(tail);
    }
    return true;
}

[[nodiscard]] inline bool validRemoteSource(const RemoteSource& source) noexcept {
    return validRemoteSource(source.url, source.userAgent);
}

} // namespace nuclearboat::sdk::application
