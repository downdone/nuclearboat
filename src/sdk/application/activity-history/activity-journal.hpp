// M29 · 每一页只读取已允许的活动，游标按 SDK 实例与类别隔离。验证 U29、B07。
#pragma once
#include "ports/activity-store.hpp"
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <variant>
namespace nuclearboat::sdk::application {
enum class ActivityError { Invalid, Unavailable };
struct ActivityPage {
    bool available{};
    std::vector<ActivityEntry> entries{};
    std::uint64_t nextCursor{};
    std::uint64_t clearToken{};
};
class ActivityJournal final {
public:
    using Clock = std::chrono::steady_clock;
    void revoke(std::uint64_t instance, ActivityCategory category, std::uint64_t token) noexcept;
    using ClearResult = std::variant<std::uint64_t, ActivityError>;
    [[nodiscard]] ClearResult clear(std::uint64_t instance, ActivityCategory category,
                                    std::uint64_t token);
    ActivityJournal(std::shared_ptr<ActivityStore> store, std::shared_ptr<ActivityLogSource> source,
                    bool canClear = false, std::function<Clock::time_point()> now = Clock::now);
    using PageResult = std::variant<ActivityPage, ActivityError>;
    // 只在 M26 串行工作线程访问。旧游标固定上界，新增活动不挤入正在阅读的页。
    [[nodiscard]] PageResult page(std::uint64_t instance, ActivityCategory category,
                                  std::uint64_t cursor, std::uint32_t size);

private:
    struct Range {
        std::uint64_t instance;
        ActivityCategory category;
        std::uint64_t before;
        std::uint64_t upper;
        std::uint32_t size;
    };
    std::shared_ptr<ActivityStore> store_;
    std::shared_ptr<ActivityLogSource> source_;
    std::map<std::uint64_t, Range> cursors_;
    struct Grant {
        Range range;
        Clock::time_point expires;
    };
    bool canClear_;
    std::function<Clock::time_point()> now_;
    std::map<std::uint64_t, Grant> grants_;
};
} // namespace nuclearboat::sdk::application
