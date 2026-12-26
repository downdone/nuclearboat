// M21 · 只读当前用户默认 WinINet 连接，完整值不得离开设置适配层进入 SDK 事件或诊断。
// 验证 U21 与 managed_forwarding。无法读取时必须交付未知。
#pragma once
#include <cstdint>
#include <optional>
#include <string>

namespace nuclearboat::sdk::adapters {
struct DefaultConnection {
    std::uint32_t flags{};
    std::wstring address;
    std::wstring bypass;
    std::wstring autoConfigUrl;
    bool operator==(const DefaultConnection&) const = default;
};
[[nodiscard]] std::optional<DefaultConnection> readDefaultConnection();
} // namespace nuclearboat::sdk::adapters
