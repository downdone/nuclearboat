// M29 · 只允许产品活动的数值事实。无字符串、域名、地址或诊断缓冲引用。验证 U29、U22、B07。
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>
namespace nuclearboat::sdk::application {
enum class ActivityCategory { Proxy, Dns };
enum class ActivityOutcome { Proxied, Direct, Rejected, Resolved, Failed };
struct ActivityEntry {
    std::uint64_t observedAtUtcMs{};
    ActivityOutcome outcome{};
    std::uint32_t durationMs{};
    bool operator==(const ActivityEntry&) const = default;
};
struct StoredActivity {
    std::uint64_t id{};
    ActivityEntry entry{};
    bool operator==(const StoredActivity&) const = default;
};
[[nodiscard]] inline bool validActivity(ActivityCategory category,
                                        const ActivityEntry& entry) noexcept {
    if (!entry.observedAtUtcMs || entry.observedAtUtcMs > 253402300799999ULL ||
        entry.durationMs > 3600000)
        return false;
    using enum ActivityOutcome;
    if (category == ActivityCategory::Dns)
        return entry.outcome == Resolved || entry.outcome == Failed;
    return category == ActivityCategory::Proxy &&
           (entry.outcome == Proxied || entry.outcome == Direct || entry.outcome == Rejected ||
            entry.outcome == Failed);
}
class ActivityLogSource {
public:
    virtual ~ActivityLogSource() = default;
    [[nodiscard]] virtual bool available(ActivityCategory category) const noexcept = 0;
};
class ActivityStore {
public:
    virtual ~ActivityStore() = default;
    // 仅在持久化提交后返回实际删除数。只读实现默认拒绝。
    [[nodiscard]] virtual std::optional<std::uint64_t> eraseThrough(ActivityCategory,
                                                                    std::uint64_t) {
        return {};
    }
    virtual bool append(ActivityCategory, const ActivityEntry&) = 0;
    // 最大 101 行，第 101 行只用于判断是否还有下一页。0 表示从最新开始。
    [[nodiscard]] virtual std::optional<std::vector<StoredActivity>>
    read(ActivityCategory, std::uint64_t beforeId, std::size_t limit) = 0;
};
} // namespace nuclearboat::sdk::application
