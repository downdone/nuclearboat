// M18 · 逐行读取单一 proxies 列表，拒绝嵌套、引用和未知字段。
// 验证 U18、U16-5。纯内存判定，不访问来源或外部资源。
#include "subscription-nodes.hpp"

#include "proxy-catalog.hpp"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace nuclearboat::sdk::domain {
namespace {

using Fields = std::map<std::string_view, std::string>;
constexpr std::string_view keys[]{"name", "type",    "server", "port", "username", "password",
                                  "uuid", "network", "tls",    "flow", "tfo",      "udp"};

std::string_view trim(std::string_view value) {
    const auto begin = value.find_first_not_of(' ');
    return begin == value.npos ? std::string_view{}
                               : value.substr(begin, value.find_last_not_of(' ') - begin + 1);
}

// 标量只支持普通文本、单引号内的双写单引号，以及双引号内的反斜杠和双引号转义。
// 只在引号外分隔行内映射，避免把凭据里的逗号拆成额外字段。
std::optional<std::string> scalar(std::string_view& text, bool flow) {
    if (text.empty())
        return {};
    const auto quote = text.front();
    if (quote != '"' && quote != '\'') {
        const auto split = flow ? text.find(',') : text.npos;
        const auto value = trim(text.substr(0, split));
        if (value.empty() || std::string_view{"&*!|>#%@\x60"}.find(value.front()) != text.npos ||
            value.find_first_of("{}[]") != value.npos || value.find(": ") != value.npos ||
            value.find(" #") != value.npos || value.starts_with("- ") || value.starts_with("? ") ||
            value.ends_with(':') || value == "~" || value == "null" || value == "Null" ||
            value == "NULL" || value.size() > 253)
            return {};
        text = split == text.npos ? std::string_view{} : text.substr(split);
        return std::string{value};
    }
    text.remove_prefix(1);
    std::string value;
    while (!text.empty() && value.size() <= 253) {
        const auto ch = text.front();
        text.remove_prefix(1);
        if (ch == quote) {
            if (quote != '\'' || !text.starts_with('\'')) {
                if (value.empty() || value.size() > 253)
                    return {};
                return value;
            }
            text.remove_prefix(1);
        } else if (quote == '"' && ch == '\\') {
            if (!text.starts_with('"') && !text.starts_with('\\'))
                return {};
            value += text.front();
            text.remove_prefix(1);
            continue;
        }
        value += ch;
    }
    return {};
}

bool fieldsFromLine(std::string_view text, Fields& fields, bool flow) {
    if (flow) {
        if (!text.ends_with('}'))
            return false;
        text = trim(text.substr(1, text.size() - 2));
    }
    while (!text.empty()) {
        const auto colon = text.find(':');
        if (colon == text.npos || !text.substr(colon + 1).starts_with(' '))
            return false;
        const auto key = trim(text.substr(0, colon));
        if (std::ranges::find(keys, key) == std::end(keys) || fields.contains(key))
            return false;
        text = trim(text.substr(colon + 1));
        auto value = scalar(text, flow);
        if (!value)
            return false;
        fields.emplace(key, std::move(*value));
        text = trim(text);
        if (text.empty())
            return true;
        if (!flow || !text.starts_with(','))
            return false;
        text = trim(text.substr(1));
    }
    return false;
}

std::optional<SubscriptionNode> nodeFromFields(Fields& fields) {
    for (auto key : {"name", "type", "server", "port"})
        if (!fields.contains(key))
            return {};
    auto& port = fields.at("port");
    int number{};
    const auto [end, ec] = std::from_chars(port.data(), port.data() + port.size(), number);
    if (ec != std::errc{} || end != port.data() + port.size() || port.starts_with('0') ||
        !validHttpNode(fields.at("server"), number, {}) ||
        !validSubscriptionNodeName(fields.at("name")))
        return {};
    // M20 只编制 TCP 入口。遇到未支持的传输选项不得静默降级。
    if (fields.contains("udp") && fields.at("udp") != "false")
        return {};
    const auto& type = fields.at("type");
    SubscriptionNode node{};
    node.name = std::move(fields.at("name"));
    node.host = std::move(fields.at("server"));
    node.port = number;
    if (type == "http" || type == "socks5") {
        if (fields.contains("uuid") || fields.contains("network") || fields.contains("flow") ||
            fields.contains("tfo") || (fields.contains("tls") && fields.at("tls") != "false") ||
            fields.contains("username") != fields.contains("password"))
            return {};
        node.protocol = type == "http" ? SubscriptionProtocol::Http : SubscriptionProtocol::Socks5;
        if (fields.contains("username")) {
            node.username = std::move(fields.at("username"));
            node.password = std::move(fields.at("password"));
            if (!validPasswordPair(node.username, node.password) ||
                node.name.find(node.password) != node.name.npos)
                return {};
        }
        return node;
    }
    if (type != "vless" || fields.contains("username") || fields.contains("password") ||
        !fields.contains("uuid") || !validVlessIdentity(fields.at("uuid")) ||
        (fields.contains("network") && fields.at("network") != "tcp"))
        return {};
    for (auto key : {"tls", "tfo"})
        if (fields.contains(key) && fields.at(key) != "true" && fields.at(key) != "false")
            return {};
    node.protocol = SubscriptionProtocol::Vless;
    node.password = std::move(fields.at("uuid"));
    node.tls = fields.contains("tls") && fields.at("tls") == "true";
    node.tcpFastOpen = fields.contains("tfo") && fields.at("tfo") == "true";
    node.vision = fields.contains("flow");
    if (node.vision && (!node.tls || fields.at("flow") != "xtls-rprx-vision"))
        return {};
    return node;
}

} // namespace

std::optional<std::vector<std::uint64_t>>
retainedSubscriptionIds(std::span<const SubscriptionMember> previous,
                        std::span<const SubscriptionNode> next, std::uint64_t selectedId,
                        std::uint64_t activeId) {
    if (previous.empty() || next.empty() || previous.size() > 500 || next.size() > 500)
        return {};
    const auto lower = [](std::string_view value) {
        std::string result(value);
        for (auto& c : result)
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c + ('a' - 'A'));
        return result;
    };
    using Identity = std::tuple<SubscriptionProtocol, std::string, int, std::string>;
    const auto key = [&](SubscriptionProtocol protocol, std::string_view host, int port,
                         std::string_view account) -> Identity {
        // DNS 和 UUID 不区分 ASCII 大小写，用户名按原字节区分。
        return {protocol, lower(host), port,
                protocol == SubscriptionProtocol::Vless ? lower(account) : std::string(account)};
    };
    std::map<Identity, std::uint64_t> known;
    std::set<std::uint64_t> unresolved;
    for (const auto& node : previous) {
        if (!node.id || !unresolved.insert(node.id).second ||
            !known.emplace(key(node.protocol, node.host, node.port, node.account), node.id).second)
            return {};
    }
    std::set<Identity> seen;
    std::vector<std::uint64_t> retained;
    retained.reserve(next.size());
    for (const auto& node : next) {
        const auto& account =
            node.protocol == SubscriptionProtocol::Vless ? node.password : node.username;
        const auto [identity, unique] =
            seen.insert(key(node.protocol, node.host, node.port, account));
        if (!unique)
            return {};
        const auto found = known.find(*identity);
        const auto id = found == known.end() ? 0 : found->second;
        unresolved.erase(id);
        retained.push_back(id);
    }
    if (unresolved.contains(selectedId) || unresolved.contains(activeId))
        return {};
    return retained;
}

std::optional<std::vector<SubscriptionNode>> parseSubscriptionNodes(std::string_view body,
                                                                    std::stop_token stop) {
    if (body.size() > 1024 * 1024 || stop.stop_requested())
        return {};
    if (body.starts_with("\xef\xbb\xbf"))
        body.remove_prefix(3);
    std::vector<SubscriptionNode> nodes;
    Fields fields;
    bool root{};
    bool flow{};
    std::optional<std::size_t> listIndent;
    const auto finish = [&] {
        if (nodes.size() >= 500)
            return false;
        auto node = nodeFromFields(fields);
        if (!node)
            return false;
        nodes.push_back(std::move(*node));
        fields.clear();
        return true;
    };
    while (!body.empty()) {
        if (stop.stop_requested())
            return {};
        const auto newline = body.find('\n');
        auto line = body.substr(0, newline);
        if (newline != body.npos) {
            body.remove_prefix(newline + 1);
            if (line.ends_with('\r'))
                line.remove_suffix(1);
        } else {
            body = {};
        }
        if (line.find_first_of("\t\r\0", 0, 3) != line.npos)
            return {};
        const auto indent = line.find_first_not_of(' ');
        if (indent == line.npos)
            continue;
        line = trim(line);
        if (!root) {
            if (indent != 0 || line != "proxies:")
                return {};
            root = true;
            continue;
        }
        if (line.starts_with("- ")) {
            if (listIndent && (indent != *listIndent || !finish()))
                return {};
            listIndent = indent;
            line = trim(line.substr(2));
            flow = line.starts_with('{');
        } else if (!listIndent || flow || indent != *listIndent + 2) {
            return {};
        }
        if (!fieldsFromLine(line, fields, flow))
            return {};
    }
    if (!listIndent || !finish() || stop.stop_requested())
        return {};
    return nodes;
}

std::optional<std::vector<SubscriptionNode>> parseSubscriptionFeed(std::string_view body,
                                                                   std::stop_token stop) {
    if (body.size() > 1024 * 1024 || stop.stop_requested() || body.find('\0') != body.npos)
        return {};
    if (body.starts_with("\xef\xbb\xbf"))
        body.remove_prefix(3);
    std::string proxies;
    bool inside = false;
    while (!body.empty()) {
        if (stop.stop_requested())
            return {};
        auto end = body.find('\n');
        auto line = body.substr(0, end);
        body = end == body.npos ? std::string_view{} : body.substr(end + 1);
        if (line.ends_with('\r'))
            line.remove_suffix(1);
        const auto text = trim(line);
        if (text.empty() || text.starts_with('#'))
            continue;
        if (text == "---" || text == "...") {
            if (!proxies.empty())
                return {};
            continue;
        }
        // 只识别简单顶层键。不解释 YAML 引用、脚本、端口、规则或远端资源。
        if (!line.starts_with(' ') && !line.starts_with("- ")) {
            auto colon = text.find(':');
            auto key = trim(text.substr(0, colon));
            if (!colon || colon == text.npos || key.empty() ||
                key.find_first_not_of(
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") != key.npos)
                return {};
            inside = key == "proxies";
            if (inside) {
                if (!proxies.empty() || !trim(text.substr(colon + 1)).empty())
                    return {};
                proxies = "proxies:\n";
            }
        } else if (inside) {
            proxies.append(line);
            proxies += '\n';
        }
    }
    return parseSubscriptionNodes(proxies, stop);
}
} // namespace nuclearboat::sdk::domain
