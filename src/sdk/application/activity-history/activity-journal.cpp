// M29 · 不接受外部原始行号，也不从诊断日志补造缺失数据。验证 U29。
#include "activity-journal.hpp"
#include <atomic>
#include <utility>
namespace nuclearboat::sdk::application {
ActivityJournal::ActivityJournal(std::shared_ptr<ActivityStore> store,
                                 std::shared_ptr<ActivityLogSource> source, bool canClear,
                                 std::function<Clock::time_point()> now)
    : store_(std::move(store)), source_(std::move(source)), canClear_(canClear),
      now_(std::move(now)) {
}
ActivityJournal::PageResult ActivityJournal::page(std::uint64_t instance, ActivityCategory category,
                                                  std::uint64_t cursor, std::uint32_t size) {
    if (!instance || !size || size > 100 ||
        (category != ActivityCategory::Dns && category != ActivityCategory::Proxy))
        return ActivityError::Invalid;
    Range range{instance, category, 0, 0, size};
    if (cursor) {
        auto item = cursors_.find(cursor);
        if (item == cursors_.end() || item->second.instance != instance ||
            item->second.category != category || item->second.size != size)
            return ActivityError::Invalid;
        range = item->second;
    }
    if (!source_ || !source_->available(category))
        return ActivityPage{};
    if (!store_)
        return ActivityError::Unavailable;
    const auto rows = store_->read(category, range.before, size + 1);
    if (!rows || rows->size() > size + 1)
        return ActivityError::Unavailable;
    ActivityPage page{true};
    auto previous = range.before;
    for (const auto& row : *rows) {
        if (!row.id || (previous && row.id >= previous) || !validActivity(category, row.entry))
            return ActivityError::Unavailable;
        if (!range.upper)
            range.upper = row.id;
        if (page.entries.size() == size) {
            static std::atomic_uint64_t sequence{};
            if (cursors_.size() >= 128)
                cursors_.erase(cursors_.begin());
            range.before = previous;
            page.nextCursor = ++sequence;
            cursors_.emplace(page.nextCursor, range);
            break;
        }
        previous = row.id;
        page.entries.push_back(row.entry);
    }
    if (canClear_ && now_ && !page.entries.empty()) {
        static std::atomic_uint64_t tokenSequence{};
        if (grants_.size() >= 128)
            grants_.erase(grants_.begin());
        page.clearToken = ++tokenSequence;
        grants_.emplace(page.clearToken, Grant{range, now_() + std::chrono::minutes(1)});
    }
    return page;
}

void ActivityJournal::revoke(std::uint64_t instance, ActivityCategory category,
                             std::uint64_t token) noexcept {
    const auto it = grants_.find(token);
    if (it != grants_.end() && it->second.range.instance == instance &&
        it->second.range.category == category)
        grants_.erase(it);
}

ActivityJournal::ClearResult
ActivityJournal::clear(std::uint64_t instance, ActivityCategory category, std::uint64_t token) {
    const auto grant = grants_.find(token);
    if (grant == grants_.end() || grant->second.range.instance != instance ||
        grant->second.range.category != category)
        return ActivityError::Invalid;
    // 匹配授权只消费一次。写失败必须重新读取并确认，不能拿旧上界自动重试。
    const auto permission = grant->second;
    grants_.erase(grant);
    if (now_() >= permission.expires)
        return ActivityError::Invalid;
    if (!source_->available(category))
        return ActivityError::Unavailable;
    const auto count = store_->eraseThrough(category, permission.range.upper);
    if (!count)
        return ActivityError::Unavailable;
    std::erase_if(grants_,
                  [category](const auto& item) { return item.second.range.category == category; });
    std::erase_if(cursors_,
                  [category](const auto& item) { return item.second.category == category; });
    return *count;
}
} // namespace nuclearboat::sdk::application
