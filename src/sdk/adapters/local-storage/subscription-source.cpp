// M22 · D10.3 使用当前用户 DPAPI 将完整来源及过滤选项绑定到订阅 ID。
// 验证 U22-1、U22-7。明文仅在受限视图和临时缓冲区内使用，所有出口清零缓冲区。
#define WIN32_LEAN_AND_MEAN
#include "subscription-source.hpp"
#include "ports/remote-source-port.hpp"
#include "sqlite-catalog-store.hpp"

#include <array>
#include <cstring>
#include <limits>
#include <string>
#include <windows.h>

// MinGW 的 wincrypt.h 依赖 Windows 的基础类型。
#include <wincrypt.h>

namespace nuclearboat::sdk::adapters {
using namespace application;
namespace {

// 一个版本字节，随后按小端序写入三个字节长度和一个节点上限，各占两字节。
constexpr std::size_t headerSize = 9;
constexpr std::size_t maxFilterBytes = 128;
struct PlainSource {
    std::array<BYTE, headerSize + maxRemoteUrlBytes + maxRemoteUserAgentBytes + maxFilterBytes>
        bytes{};
    ~PlainSource() { SecureZeroMemory(bytes.data(), bytes.size()); }
};
struct SystemOutput {
    DATA_BLOB data{};
    ~SystemOutput() {
        if (data.pbData) {
            SecureZeroMemory(data.pbData, data.cbData);
            LocalFree(data.pbData);
        }
    }
};

bool validId(std::uint64_t id) {
    return id > 1 && id <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
}

bool validFields(std::string_view url, std::string_view agent, std::string_view filter,
                 std::uint32_t limit) {
    if (!validRemoteSource(url, agent) || limit == 0 || limit > maxLocalNodes ||
        filter.size() > maxFilterBytes)
        return false;
    if (filter.empty())
        return true;
    for (unsigned char c : filter)
        if (c < 0x20 || c == 0x7f)
            return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, filter.data(),
                               static_cast<int>(filter.size()), nullptr, 0) > 0;
}

// 与节点认证使用不同的用途前缀。组名将来允许修改，不能作为稳定身份的一部分。
struct Binding {
    explicit Binding(std::uint64_t id)
        : bytes("nuclearboat/subscription/1/" + std::to_string(id)) {}
    std::string bytes;
    DATA_BLOB data{static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE*>(bytes.data())};
};

} // namespace

std::optional<ProtectedAuthentication>
SqliteCatalogStore::protectSubscriptionSource(std::uint64_t id, std::string_view url,
                                              std::string_view userAgent, std::string_view filter,
                                              std::uint32_t limit) {
    if (!validId(id) || !validFields(url, userAgent, filter, limit))
        return {};
    PlainSource plain;
    const auto put = [&](std::size_t offset, std::size_t value) {
        plain.bytes[offset] = static_cast<BYTE>(value);
        plain.bytes[offset + 1] = static_cast<BYTE>(value >> 8);
    };
    plain.bytes[0] = 1;
    put(1, url.size());
    put(3, userAgent.size());
    put(5, filter.size());
    put(7, limit);
    auto size = headerSize;
    for (auto field : {url, userAgent, filter}) {
        if (!field.empty())
            std::memcpy(plain.bytes.data() + size, field.data(), field.size());
        size += field.size();
    }
    DATA_BLOB input{static_cast<DWORD>(size), plain.bytes.data()};
    Binding binding(id);
    SystemOutput output;
    if (!CryptProtectData(&input, nullptr, &binding.data, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output.data) ||
        !output.data.pbData || !output.data.cbData || output.data.cbData > maxProtectedSourceBytes)
        return {};
    return ProtectedAuthentication(output.data.pbData, output.data.pbData + output.data.cbData);
}

bool readSubscriptionSource(const LocalSubscription& subscription,
                            const SubscriptionSourceReader& read) {
    const auto& value = subscription.protectedSource;
    if (!read || !validId(subscription.id) || value.empty() ||
        value.size() > maxProtectedSourceBytes)
        return false;
    DATA_BLOB input{static_cast<DWORD>(value.size()), const_cast<BYTE*>(value.data())};
    Binding binding(subscription.id);
    SystemOutput output;
    if (!CryptUnprotectData(&input, nullptr, &binding.data, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output.data))
        return false;
    const auto* data = output.data.pbData;
    const auto size = output.data.cbData;
    if (!data || size < headerSize || data[0] != 1)
        return false;
    const auto get = [&](std::size_t offset) -> std::uint32_t {
        return data[offset] | (data[offset + 1] << 8);
    };
    const auto addressSize = get(1);
    const auto agentSize = get(3);
    const auto filterSize = get(5);
    const auto limit = get(7);
    if (headerSize + addressSize + agentSize + filterSize != size)
        return false;
    const std::string_view fields(reinterpret_cast<const char*>(data + headerSize),
                                  size - headerSize);
    const auto url = fields.substr(0, addressSize);
    const auto userAgent = fields.substr(addressSize, agentSize);
    const auto filter = fields.substr(addressSize + agentSize);
    if (!validFields(url, userAgent, filter, limit))
        return false;
    read(url, userAgent, filter, limit);
    return true;
}

} // namespace nuclearboat::sdk::adapters
