// M16 · DATA-02 · 仅在目录队列上核销当前演示清单的候选，不调用持久化端口。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp
#include "demo-list-catalog.hpp"

#include <random>
#include <utility>

namespace nuclearboat::sdk::application {
namespace {

constexpr auto previewLifetime = std::chrono::minutes(5);
constexpr std::uint64_t demoTokenBit = std::uint64_t{2} << 62;

std::optional<std::uint64_t> issueDemoToken() {
    try {
        // 高两位 10 用于演示组，11 留给远程订阅。
        std::random_device random;
        return std::uniform_int_distribution<std::uint64_t>{demoTokenBit,
                                                            (std::uint64_t{3} << 62) - 1}(random);
    } catch (...) {
        return {};
    }
}

} // namespace

std::optional<DemoPlan> DemoListCatalog::preview(DemoNodeList input, DemoPolicy policy, Time now) {
    std::erase_if(previews_, [now](const auto& entry) { return entry.second.expires <= now; });
    if (previews_.size() >= 8 || now > Time::max() - previewLifetime)
        return {};
    auto merged = domain::mergeDemoList(nodes_, input, policy);
    if (!merged)
        return {};
    const auto token = issueDemoToken();
    if (!token)
        return {};
    Candidate candidate{std::move(merged->nodes), now + previewLifetime};
    if (!previews_.emplace(*token, std::move(candidate)).second)
        return {};
    return DemoPlan{*token,          static_cast<std::uint32_t>(input.size()),
                    merged->added,   merged->overwritten,
                    merged->skipped, merged->renamed};
}

bool DemoListCatalog::commit(std::uint64_t token, Time now) {
    auto entry = previews_.extract(token);
    if (!entry || entry.mapped().expires <= now)
        return false;
    auto& next = entry.mapped().nodes;
    if (nodes_ != next) {
        nodes_.swap(next);
        // 当前实例只有这里改变演示组，直接失效全部旧版本预览。无变化时只核销本次。
        clearPreviews();
    }
    return true;
}

bool DemoListCatalog::discard(std::uint64_t token, Time now) {
    const auto entry = previews_.extract(token);
    return entry && entry.mapped().expires > now;
}

void DemoListCatalog::clearPreviews() noexcept {
    previews_.clear();
}

} // namespace nuclearboat::sdk::application
