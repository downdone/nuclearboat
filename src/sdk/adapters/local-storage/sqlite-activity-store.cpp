// M22 · 独立活动库只存结构化字段。按自增 ID 倒序读取，时间回拨不改变页边界。
// 验证　tests/sdk/adapters/local-storage/local-storage.unit-tests.cpp、B07-8
#include "sqlite-activity-store.hpp"
#include "sqlite-database-private.hpp"

#include <utility>

namespace nuclearboat::sdk::adapters {
namespace {

using namespace application;
using namespace sqlite_detail;

void initializeActivity(sqlite3* db) {
    require(scalar(db, "PRAGMA application_id") == 0 && scalar(db, "PRAGMA user_version") == 0 &&
            scalar(db, "SELECT count(*) FROM sqlite_master") == 0);
    // AUTOINCREMENT 在清理记录后仍保留已分配上界。两类记录共用同一编号空间。
    execute(db, R"sql(
        CREATE TABLE activity_entries(
            id INTEGER PRIMARY KEY AUTOINCREMENT CHECK(id>0),
            category INTEGER NOT NULL CHECK(category IN (0,1)),
            observed_at_utc_ms INTEGER NOT NULL CHECK(observed_at_utc_ms BETWEEN 1 AND 253402300799999),
            outcome INTEGER NOT NULL CHECK(outcome BETWEEN 0 AND 4),
            duration_ms INTEGER NOT NULL CHECK(duration_ms BETWEEN 0 AND 3600000)
        );
        CREATE INDEX activity_page ON activity_entries(category,id DESC);
        PRAGMA application_id=1312964913;
        PRAGMA user_version=1;
    )sql");
}

void checkActivitySchema(sqlite3* db) {
    // 独立校验应用标识与表，误传目录库、未来版本或破损文件均不能就地修复。
    require(scalar(db, "PRAGMA application_id") == 1312964913 &&
            scalar(db, "PRAGMA user_version") == 1 &&
            scalar(db, "SELECT count(*) FROM sqlite_master WHERE type='table' "
                       "AND name='activity_entries'") == 1 &&
            scalar(db, "SELECT count(*) FROM pragma_table_xinfo('activity_entries')") == 5 &&
            scalar(db, "SELECT count(*) FROM pragma_table_xinfo('activity_entries') "
                       "WHERE type='INTEGER' AND hidden=0 AND ((name='id' AND pk=1) OR "
                       "(name IN ('category','observed_at_utc_ms','outcome','duration_ms') "
                       "AND [notnull]=1 AND pk=0))") == 5 &&
            scalar(db, "SELECT count(*) FROM sqlite_master WHERE type='trigger'") == 0);
}

bool validPath(const std::filesystem::path& path) {
    return path.is_absolute() && !path.filename().empty() &&
           path.native().find(L'\0') == std::filesystem::path::string_type::npos;
}

} // namespace

SqliteActivityStore::SqliteActivityStore(std::filesystem::path databasePath)
    : databasePath_(std::move(databasePath)) {
}

std::optional<std::uint64_t> SqliteActivityStore::eraseThrough(ActivityCategory category,
                                                               std::uint64_t upper) {
    if (!validPath(databasePath_) || !upper || !std::in_range<sqlite3_int64>(upper) ||
        (category != ActivityCategory::Proxy && category != ActivityCategory::Dns))
        return {};
    try {
        // 授权来自已存在的记录。缺失文件不能通过新建空库伪造清理成功。
        DatabaseTransaction transaction(databasePath_, Access::Write);
        auto* db = transaction.db();
        checkActivitySchema(db);
        Statement erase(db, "DELETE FROM activity_entries WHERE category=? AND id<=?");
        erase.bind(1, static_cast<unsigned>(category));
        erase.bind(2, upper);
        require(!erase.next());
        const auto removed = scalar(db, "SELECT changes()");
        require(transaction.commit());
        return removed;
    } catch (const StorageFailure&) {
        return {};
    } catch (const std::filesystem::filesystem_error&) {
        return {};
    }
}

bool SqliteActivityStore::append(ActivityCategory category, const ActivityEntry& entry) {
    if (!validPath(databasePath_) || !validActivity(category, entry))
        return false;
    try {
        std::filesystem::create_directories(databasePath_.parent_path());
        const bool create = !std::filesystem::exists(databasePath_);
        DatabaseTransaction transaction(databasePath_, create ? Access::Create : Access::Write);
        auto* db = transaction.db();
        if (create)
            initializeActivity(db);
        checkActivitySchema(db);
        Statement insert(
            db, "INSERT INTO activity_entries(category,observed_at_utc_ms,outcome,duration_ms) "
                "VALUES(?,?,?,?)");
        insert.bind(1, static_cast<unsigned>(category));
        insert.bind(2, entry.observedAtUtcMs);
        insert.bind(3, static_cast<unsigned>(entry.outcome));
        insert.bind(4, entry.durationMs);
        require(!insert.next() && scalar(db, "SELECT changes()") == 1);
        return transaction.commit();
    } catch (const StorageFailure&) {
        return false;
    } catch (const std::filesystem::filesystem_error&) {
        return false;
    }
}

std::optional<std::vector<StoredActivity>>
SqliteActivityStore::read(ActivityCategory category, std::uint64_t beforeId, std::size_t limit) {
    if (!validPath(databasePath_) ||
        (category != ActivityCategory::Proxy && category != ActivityCategory::Dns) || !limit ||
        limit > 101)
        return {};
    try {
        std::vector<StoredActivity> result;
        if (!std::filesystem::exists(databasePath_))
            return result;
        DatabaseTransaction transaction(databasePath_, Access::Read);
        auto* db = transaction.db();
        checkActivitySchema(db);
        // 实际编号均为正的 SQLite 有符号整数。更大的无符号上界涵盖全部记录。
        const bool bounded = beforeId && std::in_range<sqlite3_int64>(beforeId);
        Statement rows(
            db, bounded ? "SELECT id,observed_at_utc_ms,outcome,duration_ms "
                          "FROM activity_entries WHERE category=?1 AND id<?3 "
                          "ORDER BY id DESC LIMIT ?2"
                        : "SELECT id,observed_at_utc_ms,outcome,duration_ms "
                          "FROM activity_entries WHERE category=?1 ORDER BY id DESC LIMIT ?2");
        rows.bind(1, static_cast<unsigned>(category));
        rows.bind(2, limit);
        if (bounded)
            rows.bind(3, beforeId);
        result.reserve(limit);
        while (rows.next()) {
            const auto id = rows.number(0);
            const auto outcome = rows.number(2);
            const auto duration = rows.number(3);
            require(id && outcome <= static_cast<unsigned>(ActivityOutcome::Failed) &&
                    std::in_range<std::uint32_t>(duration));
            const ActivityEntry entry{rows.number(1), static_cast<ActivityOutcome>(outcome),
                                      static_cast<std::uint32_t>(duration)};
            require(validActivity(category, entry));
            result.push_back({id, entry});
        }
        require(transaction.commit());
        return result;
    } catch (const StorageFailure&) {
        return {};
    } catch (const std::filesystem::filesystem_error&) {
        return {};
    }
}

} // namespace nuclearboat::sdk::adapters
