// M16 · HOME-01、DATA-02、DATA-05 · 文件与内置样例只接受字符串字段组成的扁平 JSON 对象数组。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp
#include "demo-node-list.hpp"
#include "demo-node-fields.hpp"

#include <charconv>
#include <cstdint>
#include <system_error>
#include <utility>

namespace nuclearboat::sdk::application {
namespace {

// 仅用于已检查代理对的 JSON 转义。原始字节与转义结果最终统一由 M18 验证。
void appendUtf8(std::string& text, std::uint32_t cp) {
    auto continuation = [&](unsigned shift) {
        text.push_back(static_cast<char>(0x80 | ((cp >> shift) & 0x3f)));
    };
    if (cp < 0x80) {
        text.push_back(static_cast<char>(cp));
        return;
    }
    if (cp < 0x800) {
        text.push_back(static_cast<char>(0xc0 | (cp >> 6)));
    } else if (cp < 0x10000) {
        text.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        continuation(6);
    } else {
        text.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        continuation(12);
        continuation(6);
    }
    continuation(0);
}

class DemoNodeListParser {
public:
    explicit DemoNodeListParser(std::string_view bytes) : remaining_(bytes) {}

    std::optional<DemoNodeList> parse() {
        if (!take('['))
            return {};
        DemoNodeList nodes;
        do {
            if (nodes.size() == domain::maxDemoNodes)
                return {};
            auto node = readNode();
            if (!node)
                return {};
            nodes.push_back(std::move(*node));
        } while (take(','));
        if (!take(']'))
            return {};
        skipSpace();
        if (!remaining_.empty())
            return {};
        return nodes;
    }

private:
    void skipSpace() {
        while (!remaining_.empty()) {
            const auto c = remaining_.front();
            if (c != ' ' && c != '\r' && c != '\n' && c != '\t')
                return;
            remaining_.remove_prefix(1);
        }
    }

    bool take(char expected) {
        skipSpace();
        if (!remaining_.starts_with(expected))
            return false;
        remaining_.remove_prefix(1);
        return true;
    }

    bool readHexQuad(std::uint32_t& value) {
        if (remaining_.size() < 4)
            return false;
        const auto end = remaining_.data() + 4;
        const auto result = std::from_chars(remaining_.data(), end, value, 16);
        if (result.ec != std::errc{} || result.ptr != end)
            return false;
        remaining_.remove_prefix(4);
        return true;
    }

    bool readEscape(std::string& text) {
        if (remaining_.empty())
            return false;
        const auto escape = remaining_.front();
        remaining_.remove_prefix(1);
        if (escape == '"' || escape == '\\' || escape == '/') {
            text.push_back(escape);
            return true;
        }
        // \b、\f、\n、\r、\t 解码后均为清单禁止的控制字符。
        std::uint32_t cp;
        if (escape != 'u' || !readHexQuad(cp) || (cp >= 0xdc00 && cp <= 0xdfff))
            return false;
        if (cp >= 0xd800 && cp <= 0xdbff) {
            if (!remaining_.starts_with("\\u"))
                return false;
            remaining_.remove_prefix(2);
            std::uint32_t low;
            if (!readHexQuad(low) || low < 0xdc00 || low > 0xdfff)
                return false;
            cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
        }
        appendUtf8(text, cp);
        return true;
    }

    bool readString(std::string& text) {
        if (!take('"'))
            return false;
        while (!remaining_.empty()) {
            const auto c = remaining_.front();
            remaining_.remove_prefix(1);
            if (c == '"')
                return true;
            if (c == '\\') {
                if (!readEscape(text))
                    return false;
            } else {
                text.push_back(c);
            }
            // 也限制未闭合字符串和未知键，不能按文件长度分配单个字段。
            if (text.size() > domain::maxDemoLabelBytes)
                return false;
        }
        return false;
    }

    std::optional<DemoNode> readNode() {
        if (!take('{'))
            return {};
        std::optional<std::string> name, protocol, group;
        do {
            std::string key;
            if (!readString(key) || !take(':'))
                return {};
            // 按解码后的键判重。空字符串同样占用字段，不能重复赋值。
            std::optional<std::string>* field;
            if (key == "name")
                field = &name;
            else if (key == "protocol")
                field = &protocol;
            else if (key == "group")
                field = &group;
            else
                return {};
            if (field->has_value() || !readString(field->emplace()))
                return {};
        } while (take(','));
        if (!take('}') || !name || !protocol)
            return {};
        DemoNode node{std::move(*name), std::move(*protocol), std::move(group).value_or("")};
        if (!domain::validDemoNodeFields(node.name, node.protocol, node.group))
            return {};
        return node;
    }

    std::string_view remaining_;
};

} // namespace

std::optional<DemoNodeList> parseDemoNodeList(std::string_view bytes) {
    if (bytes.size() > 1024 * 1024)
        return {};
    return DemoNodeListParser(bytes).parse();
}

std::optional<DemoNodeList> demoListSample() {
    constexpr std::string_view sample = R"([
        {"name":"Local 01","protocol":"SOCKS5"},
        {"name":"Local 02","protocol":"HTTP"}
    ])";
    return parseDemoNodeList(sample);
}

} // namespace nuclearboat::sdk::application
