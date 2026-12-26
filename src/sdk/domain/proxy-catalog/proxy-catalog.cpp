// M18 · 校验配置名、节点字段与目录差异，拒绝隐式替换选中或实际出口。
// 验证　tests/sdk/domain/proxy-catalog/proxy-catalog.unit-tests.cpp
#include "proxy-catalog.hpp"
#include "demo-node-fields.hpp"
#include "subscription-nodes.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <string_view>
#include <unordered_set>

namespace nuclearboat::sdk::domain {
namespace {

bool digit(char c) {
    return c >= '0' && c <= '9';
}

bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool hexDigit(char c) {
    return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool validIpv4(std::string_view host) {
    for (int part = 0; part < 4; ++part) {
        const auto dot = host.find('.');
        const auto octet = host.substr(0, dot);
        if (octet.empty() || octet.size() > 3 || (octet.size() > 1 && octet.front() == '0') ||
            !std::ranges::all_of(octet, digit)) {
            return false;
        }
        unsigned value = 0;
        std::from_chars(octet.data(), octet.data() + octet.size(), value);
        if (value > 255 || (part == 3) != (dot == std::string_view::npos)) {
            return false;
        }
        if (part < 3) {
            host.remove_prefix(dot + 1);
        }
    }
    return true;
}

bool countIpv6Groups(std::string_view side, bool allowIpv4End, unsigned& groups) {
    if (side.empty()) {
        return true;
    }
    while (true) {
        const auto colon = side.find(':');
        const auto field = side.substr(0, colon);
        if (allowIpv4End && colon == std::string_view::npos && field.find('.') != field.npos) {
            groups += 2;
            return validIpv4(field);
        }
        if (field.empty() || field.size() > 4 || !std::ranges::all_of(field, hexDigit)) {
            return false;
        }
        ++groups;
        if (colon == std::string_view::npos) {
            return true;
        }
        side.remove_prefix(colon + 1);
    }
}

bool validHost(std::string_view host) {
    if (host.empty() || host.size() > 253) {
        return false;
    }
    if (host.find(':') != host.npos) {
        unsigned groups = 0;
        const auto compression = host.find("::");
        if (compression == host.npos) {
            return countIpv6Groups(host, true, groups) && groups == 8;
        }
        return countIpv6Groups(host.substr(0, compression), false, groups) &&
               countIpv6Groups(host.substr(compression + 2), true, groups) && groups < 8;
    }
    if (host.find_first_not_of("0123456789.") == host.npos) {
        return validIpv4(host);
    }
    // 避免将缩写、八进制或十六进制数字地址作为主机名交给不同解析器。
    bool numericAddress = true;
    while (true) {
        const auto dot = host.find('.');
        const auto label = host.substr(0, dot);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-' ||
            !std::ranges::all_of(label, [](char c) { return digit(c) || letter(c) || c == '-'; })) {
            return false;
        }
        const bool hex = label.size() > 2 && (label.starts_with("0x") || label.starts_with("0X")) &&
                         std::ranges::all_of(label.substr(2), hexDigit);
        numericAddress &= hex || std::ranges::all_of(label, digit);
        if (dot == host.npos) {
            return !numericAddress;
        }
        host.remove_prefix(dot + 1);
    }
}

// 调用者保证输入非空。认证字段允许空格和标点，但仍须能逐字节往返 UTF-8。
bool takeCodePoint(std::string_view& input, std::uint32_t& cp) noexcept {
    const auto first = static_cast<unsigned char>(input.front());
    input.remove_prefix(1);
    const unsigned tail = first < 0x80 ? 0 : first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    if ((first >= 0x80 && first < 0xc2) || first > 0xf4 || input.size() < tail) {
        return false;
    }
    cp = first & (tail ? 0x3fU >> tail : 0x7fU);
    for (unsigned i = 0; i < tail; ++i) {
        const auto byte = static_cast<unsigned char>(input[i]);
        if ((byte & 0xc0) != 0x80) {
            return false;
        }
        cp = (cp << 6) | (byte & 0x3f);
    }
    input.remove_prefix(tail);
    return !(tail == 2 && cp < 0x800) && !(tail == 3 && cp < 0x10000) &&
           !(cp >= 0xd800 && cp <= 0xdfff) && cp <= 0x10ffff;
}

bool labelControl(std::uint32_t cp) noexcept {
    return cp < 0x20 || (cp >= 0x7f && cp <= 0x9f) || (cp >= 0x200b && cp <= 0x200f) ||
           (cp >= 0x2028 && cp <= 0x202e) || (cp >= 0x2060 && cp <= 0x206f) || cp == 0xfeff;
}

bool validRemark(std::string_view remark) {
    if (remark.empty()) {
        return true;
    }
    if (remark.size() > 128 || remark.find_first_of("@\\<>") != remark.npos ||
        remark.find("://") != remark.npos || remark.starts_with("//")) {
        return false;
    }
    bool visible = false;
    while (!remark.empty()) {
        std::uint32_t cp;
        if (!takeCodePoint(remark, cp))
            return false;
        // 仅对公开标签额外拒绝控制字符及双向控制。
        if (labelControl(cp)) {
            return false;
        }
        visible |= cp != 0x20 && cp != 0xa0 && cp != 0x3000 && !(cp >= 0x2000 && cp <= 0x200a);
    }
    return visible;
}

using IdSet = std::unordered_set<std::string_view>;

bool indexNodes(std::span<const NodeId> nodes, IdSet& ids) {
    for (const auto& id : nodes) {
        if (id.value.empty() || !ids.insert(id.value).second) {
            return false;
        }
    }
    return true;
}

// 先按原始解码长度检查，避免用首尾空格绕过字段限制。仅在本文件中借用输入。
std::optional<std::string_view> checkedDisplayLabel(std::string_view text) noexcept {
    if (text.size() > maxDemoLabelBytes)
        return {};
    auto remaining = text;
    auto first = text.npos;
    std::size_t end = 0;
    while (!remaining.empty()) {
        const auto offset = text.size() - remaining.size();
        std::uint32_t cp;
        if (!takeCodePoint(remaining, cp) || labelControl(cp))
            return {};
        if (cp == 0x20 || cp == 0xa0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200a) ||
            cp == 0x202f || cp == 0x205f || cp == 0x3000)
            continue;
        if (first == text.npos)
            first = offset;
        end = text.size() - remaining.size();
    }
    return first == text.npos ? std::string_view{} : text.substr(first, end - first);
}

std::optional<std::string_view> checkedDemoName(std::string_view name, std::string_view protocol,
                                                std::string_view group) noexcept {
    if (protocol != "HTTP" && protocol != "SOCKS5" && protocol != "Trojan" &&
        protocol != "Shadowsocks" && protocol != "VLESS")
        return {};
    const auto trimmed = checkedDisplayLabel(name);
    if (!trimmed || trimmed->empty() || !checkedDisplayLabel(group))
        return {};
    return trimmed;
}

std::optional<std::string_view> checkedSubscriptionName(std::string_view input) noexcept {
    if (input.empty())
        return input;
    auto label = checkedDisplayLabel(input);
    if (!label || label->empty() || !validRemark(*label) ||
        label->find_first_of(":?=") != label->npos || sameSubscriptionName(*label, "Local") ||
        sameSubscriptionName(*label, "Local nodes") || *label == "本地" || *label == "本地节点" ||
        *label == "本地组" || sameSubscriptionName(label->substr(0, 7), "Bearer "))
        return {};
    for (std::size_t pos = 0; pos + 36 <= label->size(); ++pos)
        if (validVlessIdentity(label->substr(pos, 36)))
            return {};
    return label;
}

// 旧目录可能含有软连字符或阿拉伯字母标记。保留回读和更正入口，禁止新名称夹带。
std::optional<std::string_view> checkedNewSubscriptionName(std::string_view input) noexcept {
    const auto label = checkedSubscriptionName(input);
    if (!label || label->find("\u00ad") != label->npos || label->find("\u061c") != label->npos)
        return {};
    return label;
}

} // namespace

bool validSubscriptionOptions(std::string_view name, std::string_view filter,
                              std::uint32_t limit) noexcept {
    return limit > 0 && limit <= 500 && checkedNewSubscriptionName(name) &&
           checkedDisplayLabel(filter);
}

std::optional<std::string> subscriptionGroupName(std::string_view name) {
    const auto label = checkedNewSubscriptionName(name);
    if (!label)
        return {};
    return std::string{*label};
}

bool validStoredSubscriptionName(std::string_view name) noexcept {
    return !name.empty() && checkedSubscriptionName(name) == name;
}

bool subscriptionNameConflicts(std::string_view existing, std::string_view proposed) noexcept {
    if (proposed.empty())
        return false; // 未命名的候选稍后由 M16 分配编号。
    if (existing.find("\u00ad") == existing.npos && existing.find("\u061c") == existing.npos)
        return sameSubscriptionName(existing, proposed);
    // 去掉隐藏标记后，内部空格可能变成首尾空格。只规范化比较副本，不回写历史值。
    std::array<char, maxDemoLabelBytes> visible{};
    if (existing.size() > visible.size())
        return true;
    std::size_t length = 0;
    while (!existing.empty()) {
        if (existing.starts_with("\u00ad") || existing.starts_with("\u061c")) {
            existing.remove_prefix(2);
        } else {
            visible[length++] = existing.front();
            existing.remove_prefix(1);
        }
    }
    const auto label = checkedDisplayLabel({visible.data(), length});
    return !label || sameSubscriptionName(*label, proposed);
}

// 只确认显式覆盖名。空串由调用方解释为校验拨号地址（可以是 IP）。
bool validCertificateName(std::string_view name) noexcept {
    const auto dot = name.rfind('.');
    if (name.size() > 253 || dot == name.npos || !std::ranges::any_of(name.substr(dot + 1), letter))
        return false;
    while (true) {
        const auto end = name.find('.');
        const auto part = name.substr(0, end);
        if (part.empty() || part.size() > 63 || part.front() == '-' || part.back() == '-' ||
            !std::ranges::all_of(part,
                                 [](char ch) { return letter(ch) || digit(ch) || ch == '-'; }))
            return false;
        if (end == name.npos)
            return true;
        name.remove_prefix(end + 1);
    }
}

bool visibleManualRemark(std::string_view name) noexcept {
    if (name.empty())
        return true; // 空串触发按协议自动命名。
    const auto label = checkedDisplayLabel(name);
    return label && !label->empty() && label->find("\u00ad") == label->npos &&
           label->find("\u061c") == label->npos;
}

bool validSubscriptionNodeName(std::string_view name) noexcept {
    const auto label = checkedDisplayLabel(name);
    if (!label || label->empty() || !validRemark(*label))
        return false;
    for (std::size_t pos = 0; pos + 36 <= label->size(); ++pos)
        if (validVlessIdentity(label->substr(pos, 36)))
            return false;
    return true;
}

bool validRoutingDomain(std::string_view value) noexcept {
    // 规则仅接受域名。复用主机标签检查，另行排除数字地址与 IPv6。
    return value.find(':') == value.npos && std::ranges::any_of(value, letter) && validHost(value);
}

bool sameProfileName(std::string_view left, std::string_view right) noexcept {
    const auto fold = [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    };
    return std::ranges::equal(left, right, std::ranges::equal_to{}, fold, fold);
}

bool sameSubscriptionName(std::string_view left, std::string_view right) noexcept {
    // 与配置名、存储端 NOCASE 一致，只折叠 ASCII 字母。
    return sameProfileName(left, right);
}

std::optional<std::string> renamedSubscriptionGroup(std::string_view current,
                                                    std::string_view input) {
    const auto label = checkedNewSubscriptionName(input);
    if (!label || label->empty() || sameSubscriptionName(current, *label))
        return {};
    return std::string{*label};
}

std::optional<std::string> newProfileName(std::string_view input) {
    constexpr std::string_view suffix = ".conf";
    const auto label = checkedDisplayLabel(input);
    if (!label || label->find_first_of("/\\:\"<>|?*") != label->npos)
        return {};
    auto stem = *label;
    if (stem.size() >= suffix.size() &&
        sameProfileName(stem.substr(stem.size() - suffix.size()), suffix))
        stem.remove_suffix(suffix.size());
    // 再检查扩展名前的空格，避免空白文件名及对内置名的变体引用。
    const auto clean = checkedDisplayLabel(stem);
    if (!clean || clean->empty() || clean->back() == '.' || clean->size() + suffix.size() > 128)
        return {};
    auto name = std::string{*clean};
    name += suffix;
    if (sameProfileName(name, builtinProfileName))
        return {};
    return name;
}

bool validDemoNodeFields(std::string_view name, std::string_view protocol,
                         std::string_view group) noexcept {
    return checkedDemoName(name, protocol, group).has_value();
}

std::optional<DemoNode> localDemoNode(const DemoNode& source) {
    const auto name = checkedDemoName(source.name, source.protocol, source.group);
    if (!name)
        return {};
    return DemoNode{std::string(*name), source.protocol, {}};
}

bool validPasswordField(std::string_view value) noexcept {
    if (value.empty() || value.size() > 128 || value.find_first_of("\r\n\0", 0, 3) != value.npos ||
        value.starts_with("\xef\xbb\xbf"))
        return false;
    std::uint32_t cp;
    while (!value.empty())
        if (!takeCodePoint(value, cp))
            return false;
    return true;
}

bool validPasswordPair(std::string_view username, std::string_view password) noexcept {
    return (username.empty() && password.empty()) ||
           (validPasswordField(username) && validPasswordField(password) &&
            username.find(':') == username.npos);
}

bool validVlessIdentity(std::string_view uuid) noexcept {
    if (uuid.size() != 36)
        return false;
    bool nonzero = false;
    for (std::size_t index = 0; index < uuid.size(); ++index) {
        char c = uuid[index];
        if (index == 8 || index == 13 || index == 18 || index == 23) {
            if (c != '-')
                return false;
        } else {
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
                return false;
            nonzero |= c != '0';
        }
    }
    return nonzero;
}

bool validHttpNode(std::string_view host, int port, std::string_view remark) noexcept {
    return port >= 1 && port <= 65535 && validHost(host) && validRemark(remark);
}

CatalogDifference compareCatalog(const CatalogChange& change) {
    IdSet previous;
    IdSet candidate;
    const CatalogDifference conflict{ChangeRequirement::Conflict, {}, {}};
    if (!indexNodes(change.previous, previous) || !indexNodes(change.candidate, candidate)) {
        return conflict;
    }

    switch (change.action) {
    case CatalogAction::Refresh:
        if (candidate.empty()) {
            return conflict;
        }
        break;
    case CatalogAction::Delete:
        for (const auto& id : candidate) {
            if (!previous.contains(id)) {
                return conflict;
            }
        }
        break;
    case CatalogAction::Clear:
        if (!candidate.empty()) {
            return conflict;
        }
        break;
    default:
        return conflict;
    }
    if (change.action != CatalogAction::Refresh && !change.confirmed) {
        return {ChangeRequirement::NeedsConfirmation, {}, {}};
    }

    CatalogDifference result{ChangeRequirement::Ready, {}, {}};
    for (const auto& id : change.previous) {
        if (candidate.contains(id.value)) {
            result.retained.push_back(id);
            continue;
        }
        if (id == change.selectedNodeId || id == change.activeNodeId) {
            if (change.action == CatalogAction::Refresh) {
                return conflict;
            }
            result.requirement = ChangeRequirement::DisconnectFirst;
        }
        result.removed.push_back(id);
    }
    return result;
}

} // namespace nuclearboat::sdk::domain
