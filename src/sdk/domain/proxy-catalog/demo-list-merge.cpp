// M18 · DATA-02 · 仅合并值副本，同批后续项可观察前一项的结果。
// 验证　tests/sdk/domain/proxy-catalog/proxy-catalog.unit-tests.cpp
#include "demo-list-merge.hpp"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <utility>

namespace nuclearboat::sdk::domain {
namespace {

using NameIndex = std::unordered_map<std::string, std::size_t>;

std::string availableName(const std::string& name, const NameIndex& names) {
    // 每个尾缀对应不同候选，至多检查已占用数量加一项。
    for (std::size_t number = 2;; ++number) {
        const auto suffix = " (" + std::to_string(number) + ")";
        auto length = maxDemoLabelBytes - suffix.size();
        // name 已通过 UTF-8 校验，后退至首个被截字符的起点。
        while (length < name.size() && (static_cast<unsigned char>(name[length]) & 0xc0) == 0x80)
            --length;
        auto candidate = name.substr(0, length) + suffix;
        if (!names.contains(candidate))
            return candidate;
    }
}

} // namespace

std::optional<DemoMerge> mergeDemoList(const DemoNodeList& current, const DemoNodeList& incoming,
                                       DemoPolicy policy) {
    if (incoming.empty() || incoming.size() > maxDemoNodes || current.size() > maxDemoNodes ||
        (policy != DemoPolicy::Skip && policy != DemoPolicy::Overwrite &&
         policy != DemoPolicy::Rename))
        return {};
    DemoMerge result;
    NameIndex names;
    for (const auto& node : current) {
        if (localDemoNode(node) != node || !names.emplace(node.name, result.nodes.size()).second)
            return {};
        result.nodes.push_back(node);
    }
    for (const auto& source : incoming) {
        auto node = localDemoNode(source);
        if (!node)
            return {};
        const auto match = names.find(node->name);
        if (match != names.end()) {
            if (policy == DemoPolicy::Skip) {
                ++result.skipped;
                continue;
            }
            if (policy == DemoPolicy::Overwrite) {
                result.nodes[match->second].protocol = std::move(node->protocol);
                ++result.overwritten;
                continue;
            }
            node->name = availableName(node->name, names);
            ++result.renamed;
        }
        if (result.nodes.size() == maxDemoNodes)
            return {};
        names.emplace(node->name, result.nodes.size());
        result.nodes.push_back(std::move(*node));
        ++result.added;
    }
    return result;
}

} // namespace nuclearboat::sdk::domain
