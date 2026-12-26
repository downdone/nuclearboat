// M16 · DATA-02 · 当前 SDK 实例的隔离清单。预览、释放与确认只在目录队列串行执行。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp
#pragma once

#include "demo-list-merge.hpp"
#include "demo-node-list.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <unordered_map>

namespace nuclearboat::sdk::application {

using domain::DemoPolicy;
struct DemoPlan {
    std::uint64_t token;
    std::uint32_t count;
    std::uint32_t added;
    std::uint32_t overwritten;
    std::uint32_t skipped;
    std::uint32_t renamed; // 包含在新增数量中。
};

class DemoListCatalog {
public:
    using Time = std::chrono::steady_clock::time_point;
    DemoListCatalog() = default;
    DemoListCatalog(const DemoListCatalog&) = delete;
    DemoListCatalog& operator=(const DemoListCatalog&) = delete;

    // 保留本次策略计算出的完整结果，真实目录和当前清单均不因预览而改变。
    [[nodiscard]] std::optional<DemoPlan> preview(DemoNodeList input, DemoPolicy policy, Time now);
    [[nodiscard]] bool commit(std::uint64_t token, Time now);
    [[nodiscard]] bool discard(std::uint64_t token, Time now);
    void clearPreviews() noexcept;
    [[nodiscard]] const DemoNodeList& nodes() const noexcept { return nodes_; }

private:
    struct Candidate {
        DemoNodeList nodes;
        Time expires;
    };
    DemoNodeList nodes_;
    std::unordered_map<std::uint64_t, Candidate> previews_;
};

} // namespace nuclearboat::sdk::application
