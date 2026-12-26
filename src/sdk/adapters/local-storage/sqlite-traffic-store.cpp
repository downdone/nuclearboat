// M22 · 统计以独立 SQLite 文件持久化。小时合计与最新写入同一事务，原样重投不再累加。
// 验证　tests/sdk/adapters/local-storage/local-storage.unit-tests.cpp、I8-5、B07-8
#include "sqlite-traffic-store.hpp"
#include "sqlite-database-private.hpp"

#include <limits>
#include <utility>

namespace nuclearboat::sdk::adapters {
namespace {

using namespace application;
using namespace sqlite_detail;

bool validPath(const std::filesystem::path& path) {
    return path.is_absolute() && !path.filename().empty() &&
           path.native().find(L'\0') == std::filesystem::path::string_type::npos;
}

bool validHour(const TrafficHour& hour) {
    return std::in_range<sqlite3_int64>(hour.utcHour) &&
           (hour.measured || (hour.gap && !hour.uploadBytes && !hour.downloadBytes));
}

void initializeTraffic(sqlite3* db) {
    require(scalar(db, "PRAGMA application_id") == 0 && scalar(db, "PRAGMA user_version") == 0 &&
            scalar(db, "SELECT count(*) FROM sqlite_master") == 0);
    execute(db, R"sql(
        CREATE TABLE traffic_state(
            singleton INTEGER PRIMARY KEY CHECK(singleton=1),
            stream_id INTEGER NOT NULL CHECK(stream_id>0),
            generation_hi INTEGER NOT NULL, generation_lo INTEGER NOT NULL,
            sample_hi INTEGER NOT NULL, sample_lo INTEGER NOT NULL,
            utc_hour INTEGER NOT NULL, upload_hi INTEGER NOT NULL, upload_lo INTEGER NOT NULL,
            download_hi INTEGER NOT NULL, download_lo INTEGER NOT NULL,
            gap INTEGER NOT NULL, measured INTEGER NOT NULL
        );
        CREATE TABLE traffic_hours(
            utc_hour INTEGER PRIMARY KEY CHECK(utc_hour>=0),
            upload_hi INTEGER NOT NULL, upload_lo INTEGER NOT NULL,
            download_hi INTEGER NOT NULL, download_lo INTEGER NOT NULL,
            gap INTEGER NOT NULL CHECK(gap IN (0,1)),
            measured INTEGER NOT NULL CHECK(measured IN (0,1))
        );
        PRAGMA application_id=1312969777;
        PRAGMA user_version=1;
    )sql");
}

// SQLite 的 INTEGER 有符号。拆分两个非负 32 位整数，避免大计数转成浮点或有符号溢出。
void bindUnsigned(Statement& row, int index, std::uint64_t value) {
    row.bind(index, value >> 32);
    row.bind(index + 1, value & 0xffffffffu);
}

std::uint64_t readUnsigned(const Statement& row, int column) {
    const auto high = row.number(column);
    const auto low = row.number(column + 1);
    require(std::in_range<std::uint32_t>(high) && std::in_range<std::uint32_t>(low));
    return (high << 32) | low;
}

void bindHour(Statement& row, int index, const TrafficHour& hour) {
    row.bind(index, hour.utcHour);
    bindUnsigned(row, index + 1, hour.uploadBytes);
    bindUnsigned(row, index + 3, hour.downloadBytes);
    row.bind(index + 5, hour.gap);
    row.bind(index + 6, hour.measured);
}

TrafficHour readHour(const Statement& row, int column) {
    const auto gap = row.number(column + 5);
    const auto measured = row.number(column + 6);
    require(gap <= 1 && measured <= 1);
    return {row.number(column), readUnsigned(row, column + 1), readUnsigned(row, column + 3),
            gap != 0, measured != 0};
}

std::optional<TrafficHour> findHour(sqlite3* db, std::uint64_t hour) {
    Statement query(db, "SELECT utc_hour,upload_hi,upload_lo,download_hi,download_lo,gap,measured "
                        "FROM traffic_hours WHERE utc_hour=?");
    query.bind(1, hour);
    if (!query.next())
        return {};
    auto value = readHour(query, 0);
    require(validHour(value) && !query.next());
    return value;
}

TrafficWrite watermark(sqlite3* db) {
    require(scalar(db, "PRAGMA application_id") == 1312969777 &&
            scalar(db, "PRAGMA user_version") == 1 &&
            scalar(db, "SELECT count(*) FROM sqlite_master WHERE type='table' "
                       "AND name IN ('traffic_state','traffic_hours')") == 2 &&
            scalar(db, "SELECT count(*) FROM sqlite_master WHERE type='trigger'") == 0);
    Statement row(db, "SELECT stream_id,generation_hi,generation_lo,sample_hi,sample_lo,utc_hour,"
                      "upload_hi,upload_lo,download_hi,download_lo,gap,measured "
                      "FROM traffic_state WHERE singleton=1");
    require(row.next());
    const TrafficWrite last{row.number(0), readUnsigned(row, 1), readUnsigned(row, 3),
                            readHour(row, 5)};
    require(last.streamId && !row.next());
    if (!last.runtimeGeneration) {
        require(!last.sampleId && last.hour == TrafficHour{});
    } else {
        // 不能对丢失或损坏的小时仅凭孤立水位返回原写入成功。
        require(last.sampleId && validHour(last.hour));
        const auto total = findHour(db, last.hour.utcHour);
        require(total && total->uploadBytes >= last.hour.uploadBytes &&
                total->downloadBytes >= last.hour.downloadBytes && (!last.hour.gap || total->gap) &&
                (!last.hour.measured || total->measured));
    }
    return last;
}

void saveWatermark(sqlite3* db, const TrafficWrite& write) {
    Statement state(db, "INSERT OR REPLACE INTO traffic_state VALUES(1,?,?,?,?,?,?,?,?,?,?,?,?)");
    state.bind(1, write.streamId);
    bindUnsigned(state, 2, write.runtimeGeneration);
    bindUnsigned(state, 4, write.sampleId);
    bindHour(state, 6, write.hour);
    require(!state.next() && watermark(db) == write);
}

} // namespace

SqliteTrafficStore::SqliteTrafficStore(std::filesystem::path databasePath)
    : databasePath_(std::move(databasePath)) {
}

std::optional<std::uint64_t> SqliteTrafficStore::beginStream() {
    if (!validPath(databasePath_))
        return {};
    try {
        std::filesystem::create_directories(databasePath_.parent_path());
        const bool create = !std::filesystem::exists(databasePath_);
        DatabaseTransaction transaction(databasePath_, create ? Access::Create : Access::Write);
        auto* db = transaction.db();
        if (create)
            initializeTraffic(db);
        const auto id = create ? 1 : watermark(db).streamId + 1;
        saveWatermark(db, TrafficWrite{id});
        require(transaction.commit());
        return id;
    } catch (const StorageFailure&) {
        return {};
    } catch (const std::filesystem::filesystem_error&) {
        return {};
    }
}

bool SqliteTrafficStore::accumulate(const TrafficWrite& write) {
    if (!validPath(databasePath_) || !write.streamId || !write.runtimeGeneration ||
        !write.sampleId || !validHour(write.hour))
        return false;
    try {
        DatabaseTransaction transaction(databasePath_, Access::Write);
        auto* db = transaction.db();
        const auto last = watermark(db);
        if (last == write)
            return transaction.commit();
        if (last.streamId != write.streamId || write.runtimeGeneration < last.runtimeGeneration ||
            (last.runtimeGeneration == write.runtimeGeneration && write.sampleId <= last.sampleId))
            return false;

        auto total = write.hour;
        if (const auto prior = findHour(db, total.utcHour)) {
            constexpr auto maxBytes = std::numeric_limits<std::uint64_t>::max();
            require(total.uploadBytes <= maxBytes - prior->uploadBytes &&
                    total.downloadBytes <= maxBytes - prior->downloadBytes);
            total.uploadBytes += prior->uploadBytes;
            total.downloadBytes += prior->downloadBytes;
            total.gap |= prior->gap;
            total.measured |= prior->measured;
        }
        Statement replace(db, "INSERT OR REPLACE INTO traffic_hours VALUES(?,?,?,?,?,?,?)");
        bindHour(replace, 1, total);
        require(!replace.next() && findHour(db, total.utcHour) == total);
        saveWatermark(db, write);
        return transaction.commit();
    } catch (const StorageFailure&) {
        return false;
    } catch (const std::filesystem::filesystem_error&) {
        return false;
    }
}

std::optional<std::vector<TrafficHour>> SqliteTrafficStore::readHours(std::uint64_t first,
                                                                      std::uint64_t end) {
    if (!validPath(databasePath_) || first >= end || end - first > 168 ||
        !std::in_range<sqlite3_int64>(end - 1))
        return {};
    try {
        std::vector<TrafficHour> result;
        if (!std::filesystem::exists(databasePath_))
            return result;
        DatabaseTransaction transaction(databasePath_, Access::Read);
        auto* db = transaction.db();
        watermark(db);
        Statement rows(db,
                       "SELECT utc_hour,upload_hi,upload_lo,download_hi,download_lo,gap,measured "
                       "FROM traffic_hours WHERE utc_hour BETWEEN ? AND ? ORDER BY utc_hour");
        rows.bind(1, first);
        rows.bind(2, end - 1);
        while (rows.next()) {
            auto hour = readHour(rows, 0);
            require(validHour(hour) && hour.utcHour >= first && hour.utcHour < end &&
                    (result.empty() || hour.utcHour > result.back().utcHour));
            result.push_back(hour);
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
