// M22 · 目录、偏好和活动库共用的 SQLite C API、受限语句与事务。无应用级表或版本。
// 验证　tests/sdk/adapters/local-storage/local-storage.unit-tests.cpp、B07
#pragma once

#include <sqlite3.h>
#include <windows.h>

#include <bit>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace nuclearboat::sdk::adapters::sqlite_detail {

// 仅在适配器内抛出，不传递数据库错误文本、路径或 SQL。
struct StorageFailure {};

inline void require(bool condition) {
    if (!condition) {
        throw StorageFailure{};
    }
}

struct ReleaseLibrary {
    void operator()(HMODULE module) const noexcept { FreeLibrary(module); }
};

// 编译期用匹配 C API 原型，运行时限制到 Windows 系统目录，拒绝路径上的同名 DLL。
class Sqlite final {
    std::unique_ptr<std::remove_pointer_t<HMODULE>, ReleaseLibrary> library_{
        LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)};

    template <class Function> Function resolve(const char* name) const {
        require(library_ != nullptr);
        auto address = GetProcAddress(library_.get(), name);
        require(address != nullptr);
        return std::bit_cast<Function>(address);
    }

public:
#define SQLITE_API_FUNCTION(name)                                                                  \
    const decltype(&sqlite3_##name) name = resolve<decltype(&sqlite3_##name)>("sqlite3_" #name)
    SQLITE_API_FUNCTION(open_v2);
    SQLITE_API_FUNCTION(close_v2);
    SQLITE_API_FUNCTION(busy_timeout);
    SQLITE_API_FUNCTION(limit);
    SQLITE_API_FUNCTION(exec);
    SQLITE_API_FUNCTION(get_autocommit);
    SQLITE_API_FUNCTION(extended_errcode);
    SQLITE_API_FUNCTION(prepare_v2);
    SQLITE_API_FUNCTION(finalize);
    SQLITE_API_FUNCTION(step);
    SQLITE_API_FUNCTION(bind_int64);
    SQLITE_API_FUNCTION(bind_text);
    SQLITE_API_FUNCTION(bind_blob);
    SQLITE_API_FUNCTION(column_blob);
    SQLITE_API_FUNCTION(column_type);
    SQLITE_API_FUNCTION(column_int64);
    SQLITE_API_FUNCTION(column_text);
    SQLITE_API_FUNCTION(column_bytes);
#undef SQLITE_API_FUNCTION
};

inline const Sqlite& api() {
    static const Sqlite instance;
    return instance;
}

class Statement final {
public:
    Statement(sqlite3* db, const char* sql) : statement_(nullptr, api().finalize) {
        sqlite3_stmt* prepared = nullptr;
        const int result = api().prepare_v2(db, sql, -1, &prepared, nullptr);
        statement_.reset(prepared);
        require(result == SQLITE_OK && prepared);
    }

    void bind(int index, std::uint64_t value) {
        require(value <= static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max()));
        require(api().bind_int64(statement_.get(), index, static_cast<sqlite3_int64>(value)) ==
                SQLITE_OK);
    }

    void bind(int index, std::string_view value, std::size_t limit = 253) {
        require(value.size() <= limit);
        require(api().bind_text(statement_.get(), index, value.data(),
                                static_cast<int>(value.size()), SQLITE_TRANSIENT) == SQLITE_OK);
    }

    void bindProtected(int index, const std::vector<std::uint8_t>& value, std::size_t limit) {
        require(!value.empty() && value.size() <= limit);
        require(api().bind_blob(statement_.get(), index, value.data(),
                                static_cast<int>(value.size()), SQLITE_TRANSIENT) == SQLITE_OK);
    }

    std::vector<std::uint8_t> protectedBytes(int column, std::size_t limit) const {
        if (isNull(column))
            return {};
        require(api().column_type(statement_.get(), column) == SQLITE_BLOB);
        const auto size = api().column_bytes(statement_.get(), column);
        require(size > 0 && static_cast<std::size_t>(size) <= limit);
        const auto* data =
            static_cast<const std::uint8_t*>(api().column_blob(statement_.get(), column));
        require(data != nullptr);
        return {data, data + size};
    }

    bool next() {
        const int result = api().step(statement_.get());
        require(result == SQLITE_ROW || result == SQLITE_DONE);
        return result == SQLITE_ROW;
    }

    bool isNull(int column) const {
        return api().column_type(statement_.get(), column) == SQLITE_NULL;
    }

    std::uint64_t number(int column) const {
        require(api().column_type(statement_.get(), column) == SQLITE_INTEGER);
        const auto value = api().column_int64(statement_.get(), column);
        require(value >= 0);
        return static_cast<std::uint64_t>(value);
    }

    std::string text(int column, int maxBytes) const {
        require(api().column_type(statement_.get(), column) == SQLITE_TEXT);
        const auto* data = api().column_text(statement_.get(), column);
        const int size = api().column_bytes(statement_.get(), column);
        require(data && size > 0 && size <= maxBytes);
        return {reinterpret_cast<const char*>(data), static_cast<std::size_t>(size)};
    }

private:
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement_;
};

inline std::uint64_t scalar(sqlite3* db, const char* sql) {
    Statement query(db, sql);
    require(query.next());
    const auto result = query.number(0);
    require(!query.next());
    return result;
}

inline void execute(sqlite3* db, const char* sql) {
    require(api().exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK);
}

enum class Access { Create, Read, Write };

class DatabaseTransaction final {
public:
    DatabaseTransaction(const std::filesystem::path& path, Access access)
        : connection_(nullptr, api().close_v2) {
        const bool create = access == Access::Create;
        require(path.is_absolute());
        const auto filename = path.u8string();
        require(filename.find(u8'\0') == filename.npos);
        sqlite3* handle = nullptr;
        const int flags =
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_PRIVATECACHE | (create ? SQLITE_OPEN_CREATE : 0);
        const int result =
            api().open_v2(reinterpret_cast<const char*>(filename.c_str()), &handle, flags, nullptr);
        connection_.reset(handle);
        require(result == SQLITE_OK && handle);
        require(api().busy_timeout(handle, 150) == SQLITE_OK);
        api().limit(handle, SQLITE_LIMIT_LENGTH, 65536);
        execute(handle, "PRAGMA trusted_schema=OFF; PRAGMA secure_delete=ON; PRAGMA "
                        "foreign_keys=ON; PRAGMA synchronous=FULL;");
        execute(handle, access != Access::Read ? "BEGIN IMMEDIATE" : "BEGIN");
    }

    ~DatabaseTransaction() {
        // 语句先于事务销毁。自动提交状态只用于确认是否仍有写入需要收尾。
        if (!api().get_autocommit(db())) {
            api().exec(db(), "ROLLBACK", nullptr, nullptr, nullptr);
        }
    }

    sqlite3* db() const noexcept { return connection_.get(); }

    bool commit() {
        if (api().exec(db(), "COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK) {
            return true;
        }
        // COMMIT 失败不代表 SQLite 已结束事务。离开当前作用域后由新读事务核验。
        const auto reason = api().extended_errcode(db());
        if ((reason & 0xff) == SQLITE_BUSY && !api().get_autocommit(db())) {
            api().exec(db(), "ROLLBACK", nullptr, nullptr, nullptr);
        }
        return false;
    }

private:
    std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> connection_;
};

} // namespace nuclearboat::sdk::adapters::sqlite_detail
