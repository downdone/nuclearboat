// U22 · 隔离核验脱敏清单原子写出，以及临时 SQLite 文件的写入、回滚、版本与回执。
// 只访问每个用例的 QTemporaryDir，按同目录 unit-cases 分支核对，CTest 运行。
#include "local-storage.hpp"
#include "node-authentication.hpp"
#include "ports/import-source-port.hpp"
#include "selected-export-files.hpp"
#include "sqlite-activity-store.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"
#include "sqlite-traffic-store.hpp"
#include "subscription-source.hpp"
#include <QDir>
#include <QElapsedTimer>
#include <QProcess>
#include <cstdlib>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <sqlite3.h>
#include <windows.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

using namespace nuclearboat::sdk::adapters;
using namespace nuclearboat::sdk::application;

namespace {

using ExportClock = std::chrono::steady_clock;
using ExportRows = std::vector<PublicExportNode>;
static_assert(!std::is_convertible_v<FileToken, WriteToken>);

struct ExportFixture {
    QTemporaryDir directory;
    std::filesystem::path path;

    bool prepare() {
        if (!directory.isValid())
            return false;
        path = directory.filePath("清单.json").toStdWString();
        return write("original");
    }

    bool write(const QByteArray& bytes) const {
        QFile file(QString::fromStdWString(path.native()));
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
    }

    QByteArray read() const {
        QFile file(QString::fromStdWString(path.native()));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    }

    bool clean() const {
        const auto files = QDir(directory.path()).entryList(QDir::Files | QDir::Hidden);
        return files == QStringList{"清单.json"};
    }

    std::optional<WriteToken> authorize(SelectedExportFiles& files) const {
        return files.authorize(path, 7, ExportClock::now() + std::chrono::seconds(60));
    }
};

// 按实际批量分配规则构造三个节点，覆盖两类认证和匿名 SOCKS5。只在隔离临时库使用。
bool appendTestGroup(SqliteCatalogStore& store, LocalCatalog& candidate, std::string name) {
    auto id = std::max(candidate.versions.catalogRevision, candidate.highestRemovedNodeId);
    if (!candidate.nodes.empty())
        id = std::max(id, candidate.nodes.back().id);
    const auto group = ++candidate.versions.catalogRevision;
    auto source =
        store.protectSubscriptionSource(group, "https://fixture.invalid/feed", "", "", 500);
    if (!source)
        return false;
    candidate.subscriptions.push_back({group, std::move(name), 1700000000, std::move(*source)});
    if (candidate.nodes.empty()) {
        ++candidate.versions.runtimeRevision;
        candidate.selected = id + 1;
    }
    LocalNode http{++id, "http.invalid", 8080, "A"};
    http.subscriptionId = group;
    auto pair = store.protectAuthentication(http, "demo", "fixture-password");
    if (!pair)
        return false;
    http.authentication = std::move(*pair);
    candidate.nodes.push_back(std::move(http));
    LocalNode socks{++id, "socks.invalid", 1080, "B"};
    socks.passwordProtocol = LocalPasswordProtocol::Socks5;
    socks.subscriptionId = group;
    candidate.nodes.push_back(std::move(socks));
    LocalNode vless{++id, "vless.invalid", 443, "C"};
    vless.vless = LocalVlessOptions{};
    vless.subscriptionId = group;
    auto identity = store.protectAuthentication(vless, "", "11111111-2222-3333-4444-555555555555");
    if (!identity)
        return false;
    vless.authentication = std::move(*identity);
    candidate.nodes.push_back(std::move(vless));
    return true;
}

// 测试只用系统 C API 保持一个独立连接，不向生产端口暴露数据库对象。
class SecondConnection final {
    std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> library_{
        LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), FreeLibrary};
    template <class Function> Function function(const char* name) {
        return std::bit_cast<Function>(GetProcAddress(library_.get(), name));
    }
    std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> connection_{
        nullptr, function<decltype(&sqlite3_close_v2)>("sqlite3_close_v2")};

public:
    explicit SecondConnection(const std::filesystem::path& file) {
        auto open = function<decltype(&sqlite3_open16)>("sqlite3_open16");
        sqlite3* handle = nullptr;
        if (open && connection_.get_deleter()) {
            open(file.c_str(), &handle);
        }
        connection_.reset(handle);
    }

    int integer(const char* sql) {
        auto exec = function<decltype(&sqlite3_exec)>("sqlite3_exec");
        int value = -1;
        auto receive = [](void* out, int n, char** row, char**) {
            if (n == 1 && row[0])
                *static_cast<int*>(out) = std::atoi(row[0]);
            return 0;
        };
        return connection_ && exec &&
                       exec(connection_.get(), sql, receive, &value, nullptr) == SQLITE_OK
                   ? value
                   : -1;
    }
    bool run(const char* sql) {
        auto exec = function<decltype(&sqlite3_exec)>("sqlite3_exec");
        return connection_ && exec &&
               exec(connection_.get(), sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    }

    // 仅在没有 SOCKS5 的临时夹具中构造旧表，保留原选择、回执、偏好和认证。
    bool prepareVersionThreeFixture() {
        return run("ALTER TABLE http_nodes DROP COLUMN protocol; PRAGMA user_version=3");
    }
};

// 只在子测试内注册原生 SQLite 钩子。让正式存储走完整写路径，不给生产适配器留故障开关。
bool simulateDiskFull{};
int interruptTransaction(sqlite3* db, char**, const sqlite3_api_routines*) {
    const auto module = GetModuleHandleW(L"winsqlite3.dll");
    auto sql = std::bit_cast<decltype(&sqlite3_exec)>(GetProcAddress(module, "sqlite3_exec"));
    auto commit = std::bit_cast<decltype(&sqlite3_commit_hook)>(
        GetProcAddress(module, "sqlite3_commit_hook"));
    if (!sql || !commit)
        return SQLITE_ERROR;
    if (simulateDiskFull)
        return sql(db, "PRAGMA max_page_count=1", nullptr, nullptr, nullptr);
    if (sql(db, "PRAGMA cache_size=1", nullptr, nullptr, nullptr) != SQLITE_OK)
        return SQLITE_ERROR;
    commit(db, [](void*) -> int { std::_Exit(71); }, nullptr);
    return SQLITE_OK;
}
int interruptedChild(const QString& mode) {
    const auto root = std::filesystem::current_path();
    if (!std::filesystem::is_regular_file(root / L"nuclearboat-catalog-fixture") ||
        !std::filesystem::is_regular_file(root / L"copy.sqlite"))
        return 80;
    const auto module = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module)
        return 81;
    auto install = std::bit_cast<decltype(&sqlite3_auto_extension)>(
        GetProcAddress(module, "sqlite3_auto_extension"));
    if (!install || install(std::bit_cast<void (*)()>(&interruptTransaction)) != SQLITE_OK)
        return 82;
    SqliteCatalogStore store(root / L"copy.sqlite");
    if (mode == "write") {
        (void)store.saveCatalog({"not-committed", {2, 2}, {3, 3}}, {{3, 3}, {}, {}});
        return 83;
    }
    simulateDiskFull = mode == "full";
    if (simulateDiskFull) {
        const auto exec =
            std::bit_cast<decltype(&sqlite3_exec)>(GetProcAddress(module, "sqlite3_exec"));
        const auto open =
            std::bit_cast<decltype(&sqlite3_open16)>(GetProcAddress(module, "sqlite3_open16"));
        const auto close =
            std::bit_cast<decltype(&sqlite3_close_v2)>(GetProcAddress(module, "sqlite3_close_v2"));
        sqlite3* db = nullptr;
        if (!exec || !open || !close || open((root / L"copy.sqlite").c_str(), &db) != SQLITE_OK)
            return 84;
        const auto code =
            exec(db, "CREATE TABLE exhaustion(value BLOB)", nullptr, nullptr, nullptr);
        close(db);
        if (code != SQLITE_FULL)
            return 85;
    }
    auto result = store.readCatalog();
    return simulateDiskFull && !result ? 72 : 86;
}
} // namespace

class LocalStorageTests : public QObject {
    Q_OBJECT
private slots:
    void trafficKeepsHoursAcrossStreamsAndDeduplicatesTheLastReceipt() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path path = directory.filePath("统计/流量.sqlite").toStdWString();
        SqliteTrafficStore store(path);
        const auto empty = store.readHours(0, 168);
        QVERIFY(empty && empty->empty() && !std::filesystem::exists(path));
        QVERIFY(!store.readHours(0, 169) && !store.readHours(4, 4) && !store.readHours(5, 4));
        const auto stream = store.beginStream();
        QVERIFY(stream && *stream);
        const TrafficWrite first{*stream, 5, 2, {95, 50, 3, false, true}};
        QVERIFY(store.accumulate(first));
        SqliteTrafficStore reopened(path);
        // 上次提交已落盘，但交付方没有收到回执。相同样本只有完整内容一致才可确认。
        QVERIFY(reopened.accumulate(first));
        auto conflict = first;
        ++conflict.hour.downloadBytes;
        QVERIFY(!reopened.accumulate(conflict));
        conflict = first;
        ++conflict.hour.utcHour;
        QVERIFY(!reopened.accumulate(conflict));
        conflict = first;
        conflict.hour.gap = true;
        QVERIFY(!reopened.accumulate(conflict));
        QVERIFY(!reopened.accumulate({*stream, 5, 1, first.hour}));
        QVERIFY(!reopened.accumulate({*stream, 4, 99, first.hour}));
        QVERIFY(reopened.accumulate({*stream, 5, 3, {95, 0, 0, true, false}}));
        QVERIFY(reopened.accumulate({*stream, 6, 1, {96, 0, 0, true, false}}));
        QVERIFY(reopened.accumulate({*stream, 6, 2, {92, 0, 0, false, true}}));
        const auto next = store.beginStream();
        QVERIFY(next && *next == *stream + 1);
        QVERIFY(!reopened.accumulate({*stream, 7, 1, first.hour}));
        QVERIFY(!reopened.accumulate({*next + 1, 1, 1, first.hour}));
        const TrafficWrite fresh{*next, 1, 1, {95, 7, 8, false, true}};
        QVERIFY(store.accumulate(fresh) && reopened.accumulate(fresh));
        const std::vector<TrafficHour> expected{
            {92, 0, 0, false, true}, {95, 57, 11, true, true}, {96, 0, 0, true, false}};
        QVERIFY(SqliteTrafficStore(path).readHours(92, 97) == expected);
        const auto bounded = reopened.readHours(93, 96);
        QVERIFY(bounded && bounded->size() == 1 && bounded->front() == expected[1]);
    }

    void trafficOverflowAndBusyCommitCannotMoveTheWatermark() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path path = directory.filePath("traffic.sqlite").toStdWString();
        SqliteTrafficStore store(path);
        const auto stream = store.beginStream();
        QVERIFY(stream);
        const TrafficWrite first{
            *stream, UINT64_MAX, UINT64_MAX - 1, {0, UINT64_MAX - 1, UINT64_MAX - 1, false, true}};
        QVERIFY(store.accumulate(first));
        TrafficWrite next{*stream, UINT64_MAX, UINT64_MAX, {0, 2, 1, false, true}};
        QVERIFY(!store.accumulate(next));
        next.hour.uploadBytes = 1;
        next.hour.downloadBytes = 2;
        QVERIFY(!store.accumulate(next));
        next.hour.downloadBytes = 1;
        SecondConnection db(path);
        QVERIFY(db.run("PRAGMA journal_mode=DELETE; BEGIN; SELECT * FROM traffic_hours"));
        QVERIFY(!store.accumulate(next));
        QVERIFY(!store.beginStream());
        QVERIFY(db.run("ROLLBACK"));
        SqliteTrafficStore reopened(path);
        QVERIFY(reopened.accumulate(first));
        const auto unchanged = reopened.readHours(0, 1);
        QVERIFY(unchanged && unchanged->size() == 1 && unchanged->front() == first.hour);
        QVERIFY(reopened.accumulate(next));
        QVERIFY(store.accumulate(next));
        const auto hours = store.readHours(0, 1);
        QVERIFY(hours && hours->size() == 1 && hours->front().uploadBytes == UINT64_MAX &&
                hours->front().downloadBytes == UINT64_MAX);
    }

    void trafficRejectsInvalidSamplesAndDamagedReceipts() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path path = directory.filePath("traffic.sqlite").toStdWString();
        SqliteTrafficStore store(path);
        const TrafficHour valid{17, 3, 4, true, true};
        QVERIFY(!store.accumulate({1, 1, 1, valid}) && !std::filesystem::exists(path));
        const auto stream = store.beginStream();
        QVERIFY(stream);
        QVERIFY(!store.accumulate({0, 1, 1, valid}));
        QVERIFY(!store.accumulate({*stream, 0, 1, valid}));
        QVERIFY(!store.accumulate({*stream, 1, 0, valid}));
        QVERIFY(!store.accumulate({*stream, 1, 1, {17, 0, 0, false, false}}));
        QVERIFY(!store.accumulate({*stream, 1, 1, {17, 0, 9, true, false}}));
        const TrafficWrite write{*stream, 1, 1, valid};
        QVERIFY(store.accumulate(write));
        SecondConnection db(path);
        QVERIFY(db.run("PRAGMA user_version=2"));
        QVERIFY(!store.readHours(17, 18) && !store.beginStream() && !store.accumulate(write));
        QVERIFY(db.run("PRAGMA user_version=1; UPDATE traffic_hours SET upload_hi=4294967296"));
        QVERIFY(!store.readHours(17, 18) && !store.accumulate(write));
        QVERIFY(db.run("DELETE FROM traffic_hours"));
        QVERIFY(!store.accumulate(write) && !store.beginStream());
        QCOMPARE(db.integer("SELECT count(*) FROM traffic_hours"), 0);
    }

    void activityClearCommitsAnInclusiveCategoryBoundAndPreservesIssuedIds() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path path =
            directory.filePath("clear-activity.sqlite").toStdWString();
        SqliteActivityStore store(path);
        constexpr auto proxy = ActivityCategory::Proxy;
        constexpr auto dns = ActivityCategory::Dns;
        const ActivityEntry first{1700000000000, ActivityOutcome::Direct, 31};
        const ActivityEntry lookup{1700000000000, ActivityOutcome::Resolved, 8};
        const ActivityEntry later{1699999999000, ActivityOutcome::Proxied, 2};
        QVERIFY(!store.eraseThrough(proxy, 1) && !std::filesystem::exists(path));
        QVERIFY(store.append(proxy, first) && store.append(dns, lookup) &&
                store.append(proxy, first));
        const auto page = store.read(proxy, 0, 1);
        QVERIFY(page && page->size() == 1 && page->front().id == 3);
        const auto upper = page->front().id;
        QVERIFY(store.append(proxy, later) && store.append(dns, lookup));
        QVERIFY(!store.eraseThrough(static_cast<ActivityCategory>(88), upper));
        QVERIFY(!store.eraseThrough(proxy, 0));
        QVERIFY(!store.eraseThrough(proxy, UINT64_MAX));
        SecondConnection db(path);
        // 保持读锁，让 DELETE 能执行，但 COMMIT 不能拿到排他锁。
        QVERIFY(db.run("PRAGMA journal_mode=DELETE; BEGIN; SELECT * FROM activity_entries"));
        QVERIFY(!store.eraseThrough(proxy, upper));
        QVERIFY(db.run("ROLLBACK"));
        QCOMPARE(db.integer("SELECT count(*) FROM activity_entries"), 5);
        QVERIFY(store.eraseThrough(proxy, upper) == 2);
        SqliteActivityStore reopened(path);
        QVERIFY(reopened.eraseThrough(proxy, upper) == 0);
        const auto remaining = reopened.read(proxy, 0, 10);
        QVERIFY(remaining && remaining->size() == 1 && remaining->front().id == 4 &&
                remaining->front().entry == later);
        const auto unaffected = reopened.read(dns, 0, 10);
        QVERIFY(unaffected && unaffected->size() == 2 && unaffected->front().id == 5 &&
                unaffected->back().id == 2);
        QVERIFY(reopened.eraseThrough(dns, 2) == 1);
        QVERIFY(reopened.eraseThrough(dns, 5) == 1);
        QVERIFY(reopened.eraseThrough(proxy, 4) == 1);
        QCOMPARE(db.integer("SELECT count(*) FROM activity_entries"), 0);
        QVERIFY(reopened.append(proxy, later));
        const auto after = store.read(proxy, 0, 10);
        QVERIFY(after && after->size() == 1 && after->front().id == 6);
    }

    void activityReadDoesNotCreateAndRejectsInvalidInputs() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path path = directory.filePath("活动/日志.sqlite").toStdWString();
        SqliteActivityStore store(path);
        const auto empty = store.read(ActivityCategory::Proxy, 0, 101);
        QVERIFY(empty && empty->empty());
        QVERIFY(!store.read(ActivityCategory::Proxy, 0, 0));
        QVERIFY(!store.read(ActivityCategory::Dns, 0, 102));
        QVERIFY(!store.read(static_cast<ActivityCategory>(99), 0, 1));
        const ActivityEntry entry{1700000000000, ActivityOutcome::Direct, 31};
        QVERIFY(!store.append(static_cast<ActivityCategory>(99), entry));
        QVERIFY(!store.append(ActivityCategory::Dns, entry));
        QVERIFY(!store.append(ActivityCategory::Dns, {0, ActivityOutcome::Resolved, 31}));
        QVERIFY(
            !store.append(ActivityCategory::Proxy, {1700000000000, ActivityOutcome::Resolved, 31}));
        QVERIFY(!store.append(ActivityCategory::Proxy,
                              {1700000000000, static_cast<ActivityOutcome>(99), 31}));
        QVERIFY(
            !store.append(ActivityCategory::Proxy, {253402300800000, ActivityOutcome::Direct, 31}));
        QVERIFY(!store.append(ActivityCategory::Proxy,
                              {1700000000000, ActivityOutcome::Direct, 3600001}));
        QVERIFY(!std::filesystem::exists(path.parent_path()));
        QVERIFY(!SqliteActivityStore("relative.sqlite").read(ActivityCategory::Proxy, 0, 1));
        QVERIFY(!SqliteActivityStore(directory.path().toStdWString())
                     .append(ActivityCategory::Proxy, entry));
    }

    void activityUsesStableIdsAndOnlyTypedIntegerColumns() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path path = directory.filePath("活动/日志.sqlite").toStdWString();
        const ActivityEntry first{253402300799999, ActivityOutcome::Proxied, 3600000};
        const ActivityEntry lookup{1700000000000, ActivityOutcome::Resolved, 8};
        const ActivityEntry second{1, ActivityOutcome::Failed, 0};
        SqliteActivityStore store(path);
        QVERIFY(store.append(ActivityCategory::Proxy, first));
        QVERIFY(store.append(ActivityCategory::Dns, lookup));
        QVERIFY(store.append(ActivityCategory::Proxy, second));
        const auto page = store.read(ActivityCategory::Proxy, 0, 1);
        QVERIFY(page && page->size() == 1 && page->front().id == 3 &&
                page->front().entry == second);
        SqliteActivityStore reopened(path);
        QVERIFY(reopened.append(ActivityCategory::Proxy, first));
        const auto tail = reopened.read(ActivityCategory::Proxy, page->front().id, 101);
        QVERIFY(tail && tail->size() == 1 && tail->front().id == 1 && tail->front().entry == first);
        const auto end = reopened.read(ActivityCategory::Proxy, tail->front().id, 1);
        QVERIFY(end && end->empty());
        const auto dns = reopened.read(ActivityCategory::Dns, 0, 1);
        QVERIFY(dns && dns->size() == 1 && dns->front().id == 2 && dns->front().entry == lookup);
        SecondConnection db(path);
        QCOMPARE(db.integer("SELECT count(*) FROM pragma_table_xinfo('activity_entries')"), 5);
        QCOMPARE(db.integer("SELECT count(*) FROM pragma_table_xinfo('activity_entries') "
                            "WHERE type='INTEGER' AND name IN "
                            "('id','category','observed_at_utc_ms','outcome','duration_ms')"),
                 5);
        QVERIFY(
            db.run("WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n WHERE x<101) "
                   "INSERT INTO activity_entries(category,observed_at_utc_ms,outcome,duration_ms) "
                   "SELECT category,observed_at_utc_ms,outcome,duration_ms FROM activity_entries,n "
                   "WHERE id=1"));
        const auto full = store.read(ActivityCategory::Proxy, 0, 101);
        QVERIFY(full && full->size() == 101 && full->front().id == 105 && full->back().id == 5);
        const auto rest = store.read(ActivityCategory::Proxy, full->back().id, 101);
        QVERIFY(rest && rest->size() == 3 && rest->front().id == 4 && rest->back().id == 1);
    }

    void activityStorageFailuresNeverReturnPartialOrEmptyPages() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const std::filesystem::path path = directory.filePath("activity.sqlite").toStdWString();
        SqliteActivityStore store(path);
        const ActivityEntry entry{1700000000000, ActivityOutcome::Rejected, 4};
        QVERIFY(store.append(ActivityCategory::Proxy, entry));
        SecondConnection db(path);
        QVERIFY(db.run("BEGIN IMMEDIATE"));
        QVERIFY(!store.append(ActivityCategory::Proxy, entry));
        QVERIFY(db.run("ROLLBACK"));
        QCOMPARE(db.integer("SELECT count(*) FROM activity_entries"), 1);
        QVERIFY(store.append(ActivityCategory::Proxy, entry));
        QVERIFY(db.run("PRAGMA user_version=2"));
        QVERIFY(!store.read(ActivityCategory::Proxy, 0, 1));
        QVERIFY(!store.append(ActivityCategory::Proxy, entry));
        QVERIFY(db.run("PRAGMA user_version=1; PRAGMA ignore_check_constraints=ON; "
                       "UPDATE activity_entries SET outcome=4294967296 WHERE id=1"));
        QVERIFY(!store.read(ActivityCategory::Proxy, 0, 2));
        QVERIFY(db.run("UPDATE activity_entries SET outcome=0,duration_ms=4294967296 WHERE id=1"));
        QVERIFY(!store.read(ActivityCategory::Proxy, 0, 2));
        QVERIFY(db.run(
            "UPDATE activity_entries SET duration_ms=0,observed_at_utc_ms='invalid' WHERE id=1"));
        QVERIFY(!store.read(ActivityCategory::Proxy, 0, 2));
        const auto latest = store.read(ActivityCategory::Proxy, 0, 1);
        QVERIFY(latest && latest->size() == 1 && latest->front().id == 2);
    }

    void fastOpenUpgradesOnEditWithoutRebinding_data() {
        QTest::addColumn<int>("version");
        QTest::addColumn<bool>("socks");
        QTest::newRow("v4 HTTP") << 4 << false;
        QTest::newRow("v5 SOCKS5") << 5 << true;
        QTest::newRow("v6 subscription HTTP") << 6 << false;
        QTest::newRow("v6 subscription SOCKS5") << 6 << true;
        QTest::newRow("v7 Shadowsocks") << 7 << false;
        QTest::newRow("v8 Trojan") << 8 << false;
        QTest::newRow("v9 Trojan with certificate") << 9 << false;
    }

    void fastOpenUpgradesOnEditWithoutRebinding() {
        QFETCH(int, version);
        QFETCH(bool, socks);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("transport.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalNode vless{2, "vless.invalid", 443, "VLESS"};
        vless.vless.emplace().tcpFastOpen = true;
        const auto id =
            store.protectAuthentication(vless, "", "11111111-2222-3333-4444-555555555555");
        QVERIFY(id);
        vless.authentication = *id;
        LocalCatalog before{{2, 2}, {vless}, 2};
        QCOMPARE(store.saveCatalog({"vless", {1, 1}, before.versions}, before),
                 CommitState::Committed);
        SecondConnection db(path);
        QCOMPARE(db.integer("PRAGMA user_version"), 4);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == before);
        if (version == 6) {
            QVERIFY(appendTestGroup(store, before, "Subscription"));
        } else {
            LocalNode node{3, "192.0.2.40", 443, "Password"};
            if (socks)
                node.passwordProtocol = LocalPasswordProtocol::Socks5;
            if (version == 7)
                node.passwordProtocol = LocalPasswordProtocol::ShadowsocksAes128Gcm;
            if (version >= 8)
                node.passwordProtocol = LocalPasswordProtocol::TrojanTls;
            if (version == 9)
                node.certificateName = "server.example";
            const auto user = requiresSinglePassword(node.passwordProtocol) ? "" : "fixture";
            const auto sealed = store.protectAuthentication(node, user, "fast-open-secret");
            QVERIFY(sealed);
            node.authentication = *sealed;
            before.nodes.push_back(std::move(node));
            ++before.versions.catalogRevision;
        }
        QCOMPARE(store.saveCatalog({"second", {2, 2}, before.versions}, before),
                 CommitState::Committed);
        if (version == 5) {
            ++before.versions.catalogRevision;
            before.profiles.push_back({4, "first.conf", "MATCH,DIRECT", 1700000000});
            QCOMPARE(store.saveCatalog({"profile", {3, 2}, before.versions}, before),
                     CommitState::Committed);
        }
        const auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences && SqliteCatalogStore(path).readCatalog() == before);
        QCOMPARE(db.integer("PRAGMA user_version"), version);
        auto enabled = before;
        ++enabled.versions.catalogRevision;
        const CatalogWrite write{"enable", before.versions, enabled.versions};
        enabled.nodes.front().passwordTcpFastOpen = true;
        QVERIFY(!readNodeAuthentication(enabled.nodes.front(), [](auto, auto) {}));
        QCOMPARE(store.saveCatalog(write, enabled), CommitState::NotCommitted);
        enabled.nodes.front().passwordTcpFastOpen = false;
        const auto index = version == 6 && socks ? 2u : 1u;
        enabled.nodes[index].passwordTcpFastOpen = true;
        QVERIFY(db.run("CREATE TRIGGER no_rebind BEFORE INSERT ON http_authentication BEGIN "
                       "SELECT RAISE(ABORT,'rebind'); END;"
                       "CREATE TRIGGER no_replace BEFORE UPDATE ON http_authentication BEGIN "
                       "SELECT RAISE(ABORT,'replace'); END;"
                       "CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'rollback'); END;"));
        QCOMPARE(store.saveCatalog(write, enabled), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), version);
        QCOMPARE(db.integer("SELECT count(*) FROM pragma_table_info('http_nodes') WHERE "
                            "name='password_tcp_fast_open'"),
                 0);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == before &&
                db.run("DROP TRIGGER fail_receipt"));
        QCOMPARE(store.saveCatalog(write, enabled), CommitState::Committed);
        QCOMPARE(store.saveCatalog(write, enabled), CommitState::Committed);
        const auto loaded = SqliteCatalogStore(path).readCatalog();
        QVERIFY(loaded && *loaded == enabled);
        if (!loaded->nodes[index].authentication.empty())
            QVERIFY(readNodeAuthentication(loaded->nodes[index], [](auto, auto) {}));
        QCOMPARE(db.integer("PRAGMA user_version"), 10);
        const auto schema = db.integer("PRAGMA schema_version");
        QCOMPARE(db.integer("SELECT count(*) FROM http_nodes WHERE password_tcp_fast_open=1"), 1);
        QCOMPARE(db.integer("SELECT tcp_fast_open FROM vless_options WHERE node_id=2"), 1);
        auto disabled = enabled;
        ++disabled.versions.catalogRevision;
        disabled.nodes[index].passwordTcpFastOpen = false;
        QCOMPARE(store.saveCatalog({"disable", enabled.versions, disabled.versions}, disabled),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == disabled &&
                disabled.nodes == before.nodes);
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == preferences);
        QCOMPARE(db.integer("PRAGMA user_version"), 10);
        QCOMPARE(db.integer("PRAGMA schema_version"), schema);
        QCOMPARE(db.integer("SELECT count(*) FROM http_nodes WHERE password_tcp_fast_open<>0"), 0);
        QVERIFY(db.run("PRAGMA user_version=9"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("PRAGMA user_version=10; PRAGMA ignore_check_constraints=ON;"
                       "UPDATE http_nodes SET password_tcp_fast_open=1 WHERE id=2"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("UPDATE http_nodes SET password_tcp_fast_open=0 WHERE id=2;"
                       "UPDATE http_nodes SET password_tcp_fast_open=2 WHERE id=3"));
        QVERIFY(!store.readCatalog());
    }

    void fastOpenAndCertificateCanBeSavedTogetherOnFirstWrite() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("transport-name.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalNode node{2, "192.0.2.42", 443, "First"};
        node.passwordProtocol = LocalPasswordProtocol::TrojanTls;
        node.certificateName = "server.example";
        node.passwordTcpFastOpen = true;
        auto sealed = store.protectAuthentication(node, "", "fixture-secret");
        QVERIFY(sealed);
        node.authentication = *sealed;
        LocalCatalog initial{{2, 2}, {node}, 2};
        QCOMPARE(store.saveCatalog({"initial", {1, 1}, initial.versions}, initial),
                 CommitState::Committed);
        SecondConnection db(path);
        QCOMPARE(db.integer("PRAGMA user_version"), 10);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == initial);
        auto next = initial;
        ++next.versions.catalogRevision;
        next.nodes.front().certificateName.clear();
        const CatalogWrite edit{"default", initial.versions, next.versions};
        QCOMPARE(store.saveCatalog(edit, next), CommitState::NotCommitted);
        sealed = store.protectAuthentication(next.nodes.front(), "", "fixture-secret");
        QVERIFY(sealed);
        next.nodes.front().authentication = *sealed;
        QCOMPARE(store.saveCatalog(edit, next), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == next);
    }

    void certificateNameBindsOnlyManualTlsCredentials() {
        LocalNode node{2, "192.0.2.42", 443, "Name"};
        node.vless.emplace();
        const std::string id = "11111111-2222-3333-4444-555555555555";
        const std::string label(63, 'A');
        const auto longest = label + "." + label + "." + label + "." + std::string(61, 'b');
        const std::vector<std::string> invalid{
            "local",           ".example",      "test.",         "test..invalid",
            "-test.invalid",   "test-.invalid", "test.-invalid", "test.invalid-",
            "test.123",        "test.1-2",      "192.0.2.1",     "[::1]",
            "*.invalid",       "a_b.test",      "测试.invalid",  "host.test:443",
            "host.test/other", " host.test",    "host.test ",    std::string("x\0.test", 7),
            label + "x.test",  longest + "c"};
        for (const auto& name : invalid) {
            node.certificateName = name;
            QVERIFY(!storedNodeProtocol(node) && !protectNodeAuthentication(node, "", id));
        }
        for (const auto& name : {std::string("0.X"), std::string("A-9.e2-a"), longest}) {
            node.certificateName = name;
            auto sealed = protectNodeAuthentication(node, "", id);
            QVERIFY(sealed);
            node.authentication = *sealed;
            bool valid{};
            QVERIFY(readNodeAuthentication(
                node, [&](auto user, auto secret) { valid = user.empty() && secret == id; }));
            QVERIFY(valid);
        }
        const auto unexpected = [](auto, auto) {
            QFAIL("credential delivered to another identity");
        };
        auto changed = node;
        changed.vless->tls = false;
        QVERIFY(!protectNodeAuthentication(changed, "", id));
        QVERIFY(!readNodeAuthentication(changed, unexpected));
        changed = node;
        changed.subscriptionId = 2;
        QVERIFY(!protectNodeAuthentication(changed, "", id));
        QVERIFY(!readNodeAuthentication(changed, unexpected));
        changed = node;
        changed.vless.reset();
        for (const auto protocol : {LocalPasswordProtocol::Http, LocalPasswordProtocol::Socks5,
                                    LocalPasswordProtocol::ShadowsocksAes128Gcm}) {
            changed.passwordProtocol = protocol;
            QVERIFY(!storedNodeProtocol(changed));
            QVERIFY(!protectNodeAuthentication(changed, "", id));
        }
        changed.passwordProtocol = LocalPasswordProtocol::TrojanTls;
        QVERIFY(!readNodeAuthentication(changed, unexpected));
        auto trojan = protectNodeAuthentication(changed, "", id);
        QVERIFY(trojan);
        node.authentication = *trojan;
        QVERIFY(!readNodeAuthentication(node, unexpected));
        changed.authentication = *trojan;
        changed.subscriptionId = 2;
        QVERIFY(!readNodeAuthentication(changed, unexpected));
    }

    void certificateWriteUpgradesOnceAndRequiresRebinding_data() {
        QTest::addColumn<int>("version");
        QTest::addColumn<bool>("create");
        QTest::newRow("v4 edit VLESS") << 4 << false;
        QTest::newRow("v4 create Trojan") << 4 << true;
        QTest::newRow("v5 edit VLESS") << 5 << false;
        QTest::newRow("v6 create Trojan") << 6 << true;
        QTest::newRow("v7 edit VLESS") << 7 << false;
        QTest::newRow("v8 edit Trojan") << 8 << false;
        QTest::newRow("v8 create VLESS") << 8 << true;
    }

    void certificateWriteUpgradesOnceAndRequiresRebinding() {
        QFETCH(int, version);
        QFETCH(bool, create);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("certificate.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog before;
        QVERIFY(store.readCatalog() == before);
        const std::string secret = "11111111-2222-3333-4444-555555555555";
        auto save = [&](const char* change, const LocalCatalog& candidate) {
            const CatalogWrite write{change, before.versions, candidate.versions};
            if (store.saveCatalog(write, candidate) != CommitState::Committed)
                return false;
            before = candidate;
            return true;
        };
        const auto nextId = [&] {
            return std::max(before.versions.catalogRevision, before.nodes.back().id) + 1;
        };
        auto appendPassword = [&](const char* change, LocalPasswordProtocol protocol) {
            LocalNode node{nextId(), "fixture.invalid", 443, change};
            node.passwordProtocol = protocol;
            const auto sealed = store.protectAuthentication(node, "", secret);
            if (!sealed)
                return false;
            node.authentication = *sealed;
            auto next = before;
            next.nodes.push_back(std::move(node));
            ++next.versions.catalogRevision;
            return save(change, next);
        };
        LocalNode original{2, "192.0.2.42", 443, "Manual"};
        if (version == 8)
            original.passwordProtocol = LocalPasswordProtocol::TrojanTls;
        else
            original.vless.emplace();
        const auto prior = store.protectAuthentication(original, "", secret);
        QVERIFY(prior);
        original.authentication = *prior;
        QVERIFY(save("initial", {{2, 2}, {original}, 2}));
        if (version >= 5) {
            auto next = before;
            ++next.versions.catalogRevision;
            next.profiles.push_back({3, "first.conf", "MATCH,DIRECT", 1700000000});
            QVERIFY(save("profile", next));
        }
        if (version >= 6) {
            auto next = before;
            QVERIFY(appendTestGroup(store, next, "First") && save("group", next));
        }
        if (version >= 7)
            QVERIFY(appendPassword("ss", LocalPasswordProtocol::ShadowsocksAes128Gcm));
        SecondConnection db(path);
        const auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences && SqliteCatalogStore(path).readCatalog() == before);
        QCOMPARE(db.integer("PRAGMA user_version"), version);
        auto named = before;
        ++named.versions.catalogRevision;
        if (create) {
            LocalNode node{nextId(), "192.0.2.42", 443, "Another"};
            if (version == 8)
                node.vless.emplace();
            else
                node.passwordProtocol = LocalPasswordProtocol::TrojanTls;
            named.nodes.push_back(std::move(node));
        }
        const auto index = create ? named.nodes.size() - 1 : 0;
        auto& node = named.nodes[index];
        const CatalogWrite write{"named", before.versions, named.versions};
        node.certificateName = "server.example";
        QCOMPARE(store.saveCatalog(write, named), CommitState::NotCommitted);
        const auto sealed = store.protectAuthentication(node, "", secret);
        QVERIFY(sealed);
        node.authentication = *sealed;
        node.certificateName = "wrong.example";
        QCOMPARE(store.saveCatalog(write, named), CommitState::NotCommitted);
        node.certificateName = "server.example";
        QCOMPARE(db.integer("PRAGMA user_version"), version);
        QVERIFY(db.run("CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'rollback'); END;"));
        QCOMPARE(store.saveCatalog(write, named), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), version);
        QCOMPARE(db.integer("SELECT count(*) FROM pragma_table_info('http_nodes') WHERE "
                            "name='certificate_name'"),
                 0);
        QVERIFY(db.run("DROP TRIGGER fail_receipt") &&
                SqliteCatalogStore(path).readCatalog() == before);
        QVERIFY(save("named", named));
        QCOMPARE(store.saveCatalog(write, named), CommitState::Committed);
        const auto schema = db.integer("PRAGMA schema_version");
        QCOMPARE(db.integer("PRAGMA user_version"), 9);
        const auto loaded = SqliteCatalogStore(path).readCatalog();
        QVERIFY(loaded && *loaded == named);
        QVERIFY(readNodeAuthentication(loaded->nodes[index], [](auto, auto) {}));
        QCOMPARE(
            db.integer("SELECT count(*) FROM http_nodes WHERE certificate_name='server.example'"),
            1);
        // v9 包含全部 v8 约束。即使首条指定域名的是 VLESS，随后也可直接保存 Trojan。
        QVERIFY(appendPassword("later-trojan", LocalPasswordProtocol::TrojanTls));
        QVERIFY(appendPassword("later-ss", LocalPasswordProtocol::ShadowsocksAes128Gcm));
        auto next = before;
        const auto profileId = ++next.versions.catalogRevision;
        next.profiles.push_back({profileId, "later.conf", "MATCH,PROXY", 1700000100});
        QVERIFY(save("later-profile", next));
        QVERIFY(appendTestGroup(store, next, "Second") && save("later-group", next));
        ++next.versions.catalogRevision;
        next.nodes.back().certificateName = "subscription.invalid";
        QVERIFY(!save("inherited", next));
        next.nodes.back().certificateName.clear();
        next.nodes[index].name = "Renamed";
        QVERIFY(save("rename", next) && SqliteCatalogStore(path).readCatalog() == next);
        for (const auto& name : {std::string("different.example"), std::string{}}) {
            ++next.versions.catalogRevision;
            auto& edited = next.nodes[index];
            edited.certificateName = name;
            const auto change = name.empty() ? "default" : "different";
            QVERIFY(!save(change, next));
            auto rebound = store.protectAuthentication(edited, "", secret);
            QVERIFY(rebound);
            edited.authentication = *rebound;
            QVERIFY(save(change, next) && SqliteCatalogStore(path).readCatalog() == next);
        }
        QCOMPARE(db.integer("SELECT count(*) FROM http_nodes WHERE certificate_name IS NOT NULL"),
                 0);
        QCOMPARE(db.integer("PRAGMA schema_version"), schema);
        QCOMPARE(db.integer("PRAGMA user_version"), 9);
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == preferences);
        QVERIFY(db.run("PRAGMA user_version=8"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("PRAGMA user_version=9; UPDATE http_nodes SET certificate_name='bad..name' "
                       "WHERE id=2"));
        QVERIFY(!store.readCatalog());
    }

    void singlePasswordCannotCrossProtocolNodeOrEndpoint_data() {
        QTest::addColumn<bool>("trojan");
        QTest::newRow("Shadowsocks") << false;
        QTest::newRow("Trojan") << true;
    }

    void singlePasswordCannotCrossProtocolNodeOrEndpoint() {
        QFETCH(bool, trojan);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SqliteCatalogStore store(dir.filePath("password.sqlite").toStdWString());
        LocalNode node{2, "fixture.invalid", 8388, "Example"};
        node.passwordProtocol =
            trojan ? LocalPasswordProtocol::TrojanTls : LocalPasswordProtocol::ShadowsocksAes128Gcm;
        QVERIFY(storedNodeProtocol(node) == (trojan ? StoredNodeProtocol::TrojanTls
                                                    : StoredNodeProtocol::ShadowsocksAes128Gcm));
        QVERIFY(!store.protectAuthentication(node, "demo", "secret"));
        for (const auto& invalid : {std::string{}, std::string(129, 'x'), std::string{"x\0y", 3},
                                    std::string{"\r"}, std::string{"\n"}, std::string{"\xc0\x80"},
                                    std::string{"\xef\xbb\xbf"
                                                "secret"}})
            QVERIFY(!store.protectAuthentication(node, "", invalid));
        // 单字节密码加两字节包头也必须能回读。UUID 形状的密码不能借用 VLESS 身份。
        const std::string identity = "11111111-2222-3333-4444-555555555555";
        for (const auto& password :
             {std::string{"x"}, std::string(128, 's'), std::string{"受控密码"}, identity}) {
            const auto sealed = store.protectAuthentication(node, "", password);
            QVERIFY(sealed);
            node.authentication = *sealed;
            bool same{};
            QVERIFY(readNodeAuthentication(
                node, [&](auto user, auto secret) { same = user.empty() && secret == password; }));
            QVERIFY(same);
        }
        bool called{};
        const auto unexpected = [&](auto, auto) { called = true; };
        auto changed = node;
        ++changed.id;
        QVERIFY(!readNodeAuthentication(changed, unexpected));
        changed = node;
        ++changed.port;
        QVERIFY(!readNodeAuthentication(changed, unexpected));
        changed = node;
        changed.host = "other.invalid";
        QVERIFY(!readNodeAuthentication(changed, unexpected));
        changed = node;
        changed.vless.emplace();
        QVERIFY(!store.protectAuthentication(changed, "", identity));
        changed = node;
        changed.subscriptionId = 2;
        QVERIFY(!store.protectAuthentication(changed, "", identity));
        changed = node;
        changed.passwordProtocol =
            trojan ? LocalPasswordProtocol::ShadowsocksAes128Gcm : LocalPasswordProtocol::TrojanTls;
        QVERIFY(!readNodeAuthentication(changed, unexpected));
        for (int type = 0; type < 3; ++type) {
            auto other = node;
            other.passwordProtocol =
                type == 1 ? LocalPasswordProtocol::Socks5 : LocalPasswordProtocol::Http;
            if (type == 2)
                other.vless.emplace();
            QVERIFY(!readNodeAuthentication(other, unexpected));
            const auto sealed =
                store.protectAuthentication(other, type == 2 ? "" : "demo", identity);
            QVERIFY(sealed);
            changed = node;
            changed.authentication = *sealed;
            QVERIFY(!readNodeAuthentication(changed, unexpected));
        }
        QVERIFY(!called);
    }

    void firstSinglePasswordWriteUpgradesInsideItsOwnTransaction_data() {
        QTest::addColumn<int>("version");
        QTest::addColumn<bool>("trojan");
        QTest::newRow("v4 to v7 Shadowsocks") << 4 << false;
        QTest::newRow("v5 to v7 Shadowsocks") << 5 << false;
        QTest::newRow("v6 to v7 Shadowsocks") << 6 << false;
        QTest::newRow("v4 to v8 Trojan") << 4 << true;
        QTest::newRow("v5 to v8 Trojan") << 5 << true;
        QTest::newRow("v6 to v8 Trojan") << 6 << true;
        QTest::newRow("v7 Shadowsocks to v8 Trojan") << 7 << true;
    }

    void firstSinglePasswordWriteUpgradesInsideItsOwnTransaction() {
        QFETCH(int, version);
        QFETCH(bool, trojan);
        const int targetVersion = trojan ? 8 : 7;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("upgrade.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog before;
        QVERIFY(store.readCatalog() == before);
        if (version >= 5) {
            before = {{2, 2}, {{2, "local.invalid", 80, "Manual"}}, 2};
            QCOMPARE(store.saveCatalog({"manual", {1, 1}, before.versions}, before),
                     CommitState::Committed);
            ++before.versions.catalogRevision;
            before.profiles.push_back({3, "work.conf", "MATCH,DIRECT", 1700000000});
            QCOMPARE(store.saveCatalog({"profile", {2, 2}, before.versions}, before),
                     CommitState::Committed);
        }
        if (version >= 6) {
            QVERIFY(appendTestGroup(store, before, "First"));
            QCOMPARE(store.saveCatalog({"first", {3, 2}, before.versions}, before),
                     CommitState::Committed);
        }
        auto appendShadowsocks = [&](LocalCatalog& catalog, const char* change) {
            const auto expected = catalog.versions;
            const auto id = std::max(expected.catalogRevision, catalog.nodes.back().id) + 1;
            LocalNode ss{id, "ss.invalid", 8388, "SS"};
            ss.passwordProtocol = LocalPasswordProtocol::ShadowsocksAes128Gcm;
            auto password = store.protectAuthentication(ss, {}, "independent-ss-password");
            QVERIFY(password);
            ss.authentication = *password;
            catalog.nodes.push_back(std::move(ss));
            ++catalog.versions.catalogRevision;
            QCOMPARE(store.saveCatalog({change, expected, catalog.versions}, catalog),
                     CommitState::Committed);
        };
        if (version == 7)
            appendShadowsocks(before, "before-trojan");
        SecondConnection db(path);
        const auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences && SqliteCatalogStore(path).readCatalog() == before);
        QCOMPARE(db.integer("PRAGMA user_version"), version);
        const auto id = before.nodes.empty()
                            ? 2
                            : std::max(before.versions.catalogRevision, before.nodes.back().id) + 1;
        LocalNode node{id, "fixture.invalid", 8388, "TCP"};
        node.passwordProtocol =
            trojan ? LocalPasswordProtocol::TrojanTls : LocalPasswordProtocol::ShadowsocksAes128Gcm;
        const std::string secret = "fixture-single-password-7816";
        auto sealed = store.protectAuthentication(node, {}, secret);
        QVERIFY(sealed);
        auto next = before;
        ++next.versions.catalogRevision;
        if (!next.selected) {
            ++next.versions.runtimeRevision;
            next.selected = id;
        }
        next.nodes.push_back(node);
        const CatalogWrite write{"single", before.versions, next.versions};
        QCOMPARE(store.saveCatalog(write, next), CommitState::NotCommitted);
        auto other = node;
        other.passwordProtocol =
            trojan ? LocalPasswordProtocol::ShadowsocksAes128Gcm : LocalPasswordProtocol::TrojanTls;
        auto wrong = store.protectAuthentication(other, {}, secret);
        QVERIFY(wrong);
        next.nodes.back().authentication = *wrong;
        QCOMPARE(store.saveCatalog(write, next), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), version);
        next.nodes.back().authentication = *sealed;
        QVERIFY(db.run("CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'rollback'); END;"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), version);
        QCOMPARE(db.integer("SELECT count(*) FROM pragma_table_info('http_nodes') "
                            "WHERE name='previous_protocol'"),
                 0);
        QCOMPARE(db.integer("SELECT count(*) FROM sqlite_master WHERE name='subscriptions'"),
                 version >= 6 ? 1 : 0);
        QVERIFY(!db.run(trojan ? "INSERT INTO http_nodes(id,host,port,name,favorite,protocol) "
                                 "VALUES(99,'fixture.invalid',443,'Rejected',0,4)"
                               : "INSERT INTO http_nodes(id,host,port,name,favorite,protocol) "
                                 "VALUES(99,'fixture.invalid',8388,'Rejected',0,3)"));
        QVERIFY(SqliteCatalogStore(path).readCatalog() == before &&
                db.run("DROP TRIGGER fail_receipt"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::Committed);
        SqliteCatalogStore reopened(path);
        QCOMPARE(reopened.saveCatalog(write, next), CommitState::Committed);
        QVERIFY(reopened.readCatalog() == next);
        QCOMPARE(db.integer("PRAGMA user_version"), targetVersion);
        const auto schema = db.integer("PRAGMA schema_version");
        QCOMPARE(db.integer(trojan ? "SELECT count(*) FROM http_nodes WHERE protocol=4"
                                   : "SELECT count(*) FROM http_nodes WHERE protocol=3"),
                 1);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='single'"), 1);
        QCOMPARE(db.integer("SELECT count(*) FROM pragma_foreign_key_check"), 0);
        if (version >= 6) {
            QVERIFY(reopened.inspectCommit("first") && reopened.inspectCommit("profile"));
            QCOMPARE(db.integer("SELECT count(*) FROM vless_options"), 1);
            QCOMPARE(db.integer("SELECT count(*) FROM http_authentication"), version == 7 ? 4 : 3);
        }
        // 升级后追加 Shadowsocks、配置、订阅及改名都不能再改协议列或重绑原选择。
        appendShadowsocks(next, "another-ss");
        QVERIFY(reopened.readCatalog() == next);
        auto profile = next;
        const auto profileId = ++profile.versions.catalogRevision;
        profile.profiles.push_back({profileId, "later.conf", "MATCH,PROXY", 1700000100});
        QCOMPARE(reopened.saveCatalog({"later", next.versions, profile.versions}, profile),
                 CommitState::Committed);
        auto group = profile;
        QVERIFY(appendTestGroup(reopened, group, "Second"));
        QCOMPARE(reopened.saveCatalog({"second", profile.versions, group.versions}, group),
                 CommitState::Committed);
        auto rename = group;
        ++rename.versions.catalogRevision;
        rename.subscriptions.back().name = "Renamed";
        QCOMPARE(reopened.saveCatalog({"rename", group.versions, rename.versions}, rename),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == rename);
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == preferences);
        QCOMPARE(db.integer("PRAGMA user_version"), targetVersion);
        QCOMPARE(db.integer("PRAGMA schema_version"), schema);
        QFile file(QString::fromStdWString(path));
        QVERIFY(file.open(QIODevice::ReadOnly) && !file.readAll().contains(secret.c_str()));
    }

    void singlePasswordEditRequiresBoundPasswordAndNeverDowngrades_data() {
        singlePasswordCannotCrossProtocolNodeOrEndpoint_data();
    }

    void singlePasswordEditRequiresBoundPasswordAndNeverDowngrades() {
        QFETCH(bool, trojan);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("edit-single.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalNode node{2, "old.invalid", 8388, "Original"};
        node.passwordProtocol =
            trojan ? LocalPasswordProtocol::TrojanTls : LocalPasswordProtocol::ShadowsocksAes128Gcm;
        auto sealed = store.protectAuthentication(node, {}, "first-single");
        QVERIFY(sealed);
        node.authentication = *sealed;
        const LocalCatalog original{{2, 2}, {node}, 2};
        QCOMPARE(store.saveCatalog({"initial", {1, 1}, {2, 2}}, original), CommitState::Committed);
        const CatalogWrite edit{"edit", {2, 2}, {3, 2}};
        auto next = original;
        next.versions = edit.proposed;
        next.nodes.front().passwordProtocol = LocalPasswordProtocol::Http;
        QCOMPARE(store.saveCatalog(edit, next), CommitState::NotCommitted);
        next.nodes.front().passwordProtocol =
            trojan ? LocalPasswordProtocol::ShadowsocksAes128Gcm : LocalPasswordProtocol::TrojanTls;
        QCOMPARE(store.saveCatalog(edit, next), CommitState::NotCommitted);
        next.nodes.front() = node;
        next.nodes.front().authentication.clear();
        QCOMPARE(store.saveCatalog(edit, next), CommitState::NotCommitted);
        next.nodes.front() = node;
        next.nodes.front().host = "new.invalid";
        QCOMPARE(store.saveCatalog(edit, next), CommitState::NotCommitted);
        QVERIFY(store.readCatalog() == original);
        next.nodes.front() = node;
        next.nodes.front().name = "Renamed";
        QCOMPARE(store.saveCatalog(edit, next), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == next);
        next.versions.catalogRevision = 4;
        next.nodes.front().host = "new.invalid";
        sealed = store.protectAuthentication(next.nodes.front(), {}, "second-single");
        QVERIFY(sealed);
        next.nodes.front().authentication = *sealed;
        QCOMPARE(store.saveCatalog({"replace", edit.proposed, next.versions}, next),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == next);
        SecondConnection db(path);
        QVERIFY(db.run(trojan ? "PRAGMA user_version=7" : "PRAGMA user_version=6"));
        QVERIFY(!store.readCatalog());
        // 常规读取只检查结构，密文在写入和实际使用时才按协议核对。改标不能取得密码。
        auto unusable = [&] {
            const auto loaded = store.readCatalog();
            QVERIFY(loaded && loaded->nodes.size() == 1);
            QVERIFY(!readNodeAuthentication(loaded->nodes.front(), [](auto, auto) {
                QFAIL("wrong protocol or corrupted password delivered");
            }));
        };
        QVERIFY(db.run(trojan ? "PRAGMA user_version=8" : "PRAGMA user_version=7"));
        QVERIFY(db.run("UPDATE http_nodes SET protocol=0"));
        unusable();
        QVERIFY(db.run("UPDATE http_nodes SET protocol=2"));
        unusable();
        if (trojan) {
            QVERIFY(db.run("UPDATE http_nodes SET protocol=3"));
            unusable();
        }
        QVERIFY(db.run(trojan ? "UPDATE http_nodes SET protocol=4"
                              : "UPDATE http_nodes SET protocol=3"));
        QVERIFY(store.readCatalog() == next);
        QVERIFY(db.run("UPDATE http_authentication SET protected_value=zeroblob(32)"));
        unusable();
        QVERIFY(db.run("DELETE FROM http_authentication"));
        QVERIFY(!store.readCatalog() && !store.inspectCommit("replace"));
    }

    void refreshOnlyReplacesOneGroupAndAllowsHolesInEarlierNodeIds() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SqliteCatalogStore store(dir.filePath("refresh.sqlite").toStdWString());
        LocalCatalog initial;
        QVERIFY(store.readCatalog() && appendTestGroup(store, initial, "Work"));
        QCOMPARE(store.saveCatalog({"first", {1, 1}, initial.versions}, initial),
                 CommitState::Committed);
        auto original = initial;
        QVERIFY(appendTestGroup(store, original, "Home"));
        QCOMPARE(store.saveCatalog({"second", initial.versions, original.versions}, original),
                 CommitState::Committed);
        bool read{}, account{};
        QVERIFY(store.withSubscriptionSource(
            original.subscriptions.front(), [&](auto url, auto, auto, auto limit) {
                read = url == "https://fixture.invalid/feed" && limit == 500;
            }));
        QVERIFY(store.withSubscriptionAccount(original.nodes.front(),
                                              [&](auto name) { account = name == "demo"; }));
        QVERIFY(read && account);
        auto updated = original;
        ++updated.versions.catalogRevision;
        ++updated.subscriptions.front().updatedAtUtc;
        updated.nodes.erase(updated.nodes.begin() + 1, updated.nodes.begin() + 3);
        updated.nodes.front().name = "Renamed";
        auto crossed = updated;
        crossed.nodes.back().name = "Other";
        QCOMPARE(store.saveCatalog({"other", original.versions, crossed.versions}, crossed),
                 CommitState::NotCommitted);
        QVERIFY(store.readCatalog() == original);
        QCOMPARE(store.saveCatalog({"refresh", original.versions, updated.versions}, updated),
                 CommitState::Committed);
        QVERIFY(store.readCatalog() == updated);
    }

    void replacementCommitsProtectedAddressMembersAndReceiptTogether() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("replace.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog before;
        QVERIFY(store.readCatalog() && appendTestGroup(store, before, "Work"));
        QCOMPARE(store.saveCatalog({"first", {1, 1}, before.versions}, before),
                 CommitState::Committed);
        auto next = before;
        ++next.versions.catalogRevision;
        ++next.subscriptions.front().updatedAtUtc;
        next.nodes.front().name = "Renamed";
        next.nodes.pop_back();
        const CatalogWrite write{"replace", before.versions, next.versions};
        constexpr auto address = "https://fixture.invalid/new?secret=private-test-only";
        // 即使保护包不同，也不能接受原地址、跨组密文或偷偷改变读取参数。
        const auto rejected = [&](std::uint64_t id, std::string_view url, std::string_view agent,
                                  std::string_view filter, std::uint32_t limit) {
            const auto source = store.protectSubscriptionSource(id, url, agent, filter, limit);
            if (!source)
                return false;
            auto forged = next;
            forged.subscriptions.front().protectedSource = *source;
            return store.saveCatalog(write, forged) == CommitState::NotCommitted &&
                   store.readCatalog() == before;
        };
        QVERIFY(rejected(2, "https://fixture.invalid/feed", "", "", 500));
        QVERIFY(rejected(3, address, "", "", 500));
        QVERIFY(rejected(2, address, "Other", "", 500));
        QVERIFY(rejected(2, address, "", "A", 500));
        QVERIFY(rejected(2, address, "", "", 1));
        const auto source = store.protectSubscriptionSource(2, address, "", "", 500);
        QVERIFY(source);
        next.subscriptions.front().protectedSource = *source;
        SecondConnection db(path);
        QVERIFY(db.run("CREATE TRIGGER reject_receipt BEFORE INSERT ON catalog_receipts "
                       "BEGIN SELECT RAISE(ABORT,'receipt'); END;"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::NotCommitted);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == before);
        const auto failed = store.inspectCommit(write.changeId);
        QVERIFY(failed && failed->state == CommitState::NotCommitted);
        QVERIFY(db.run("DROP TRIGGER reject_receipt"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::Committed);
        SqliteCatalogStore reopened(path);
        const auto saved = reopened.readCatalog();
        QVERIFY(saved && *saved == next);
        bool verified{};
        QVERIFY(reopened.withSubscriptionSource(
            saved->subscriptions.front(), [&](auto url, auto agent, auto filter, auto limit) {
                verified = url == address && agent.empty() && filter.empty() && limit == 500;
            }));
        QVERIFY(verified);
        const auto receipt = reopened.inspectCommit(write.changeId);
        QVERIFY(receipt && receipt->write == write && receipt->state == CommitState::Committed);
        QCOMPARE(reopened.saveCatalog(write, next), CommitState::Committed);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='replace'"), 1);
        QFile file(QString::fromStdWString(path));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        QVERIFY(!bytes.isEmpty() && !bytes.contains("fixture.invalid/") && !bytes.contains("private-test-only"));
    }

    void subscriptionRenameOnlyWritesNameRevisionAndReceipt() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("rename.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog initial;
        QVERIFY(store.readCatalog() && appendTestGroup(store, initial, "Work"));
        auto source = store.protectSubscriptionSource(2, "https://fixture.invalid/feed?unit=1",
                                                      "Fixture/1", "", 3);
        QVERIFY(source);
        initial.subscriptions.front().protectedSource = *source;
        QCOMPARE(store.saveCatalog({"first", {1, 1}, initial.versions}, initial),
                 CommitState::Committed);
        auto before = initial;
        QVERIFY(appendTestGroup(store, before, "Travel"));
        QCOMPARE(store.saveCatalog({"second", initial.versions, before.versions}, before),
                 CommitState::Committed);
        auto next = before;
        ++next.versions.catalogRevision;
        next.subscriptions.front().name = "办公";
        next.subscriptions.front().name.resize(128, 'A');
        const CatalogWrite write{"rename", before.versions, next.versions};
        SecondConnection db(path);
        // 即使值相同，改名也不应触碰选择、运行版本或节点。最后写回执失败须回滚名称与版本。
        QVERIFY(
            db.run("CREATE TRIGGER reject_selection BEFORE UPDATE OF runtime_revision,"
                   "selected_node_id ON catalog_state BEGIN SELECT RAISE(ABORT,'selection'); END;"
                   "CREATE TRIGGER reject_node BEFORE UPDATE ON http_nodes BEGIN "
                   "SELECT RAISE(ABORT,'node'); END;"
                   "CREATE TRIGGER reject_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                   "SELECT RAISE(ABORT,'receipt'); END;"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::NotCommitted);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == before);
        const auto failed = store.inspectCommit(write.changeId);
        QVERIFY(failed && failed->state == CommitState::NotCommitted);
        QVERIFY(db.run("DROP TRIGGER reject_receipt"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::Committed);
        SqliteCatalogStore reopened(path);
        const auto saved = reopened.readCatalog();
        QVERIFY(saved && *saved == next);
        const auto& renamed = saved->subscriptions.front();
        QVERIFY(renamed.protectedSource == *source);
        bool verified = false;
        QVERIFY(readSubscriptionSource(renamed, [&](auto url, auto agent, auto filter, auto limit) {
            verified = url == "https://fixture.invalid/feed?unit=1" && agent == "Fixture/1" &&
                       filter.empty() && limit == 3;
        }));
        QVERIFY(verified);
        const auto receipt = reopened.inspectCommit(write.changeId);
        QVERIFY(receipt && receipt->write == write && receipt->state == CommitState::Committed);
        QCOMPARE(reopened.saveCatalog(write, next), CommitState::Committed);
        next.subscriptions.front().name = "Different";
        QCOMPARE(reopened.saveCatalog(write, next), CommitState::NotCommitted);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='rename'"), 1);
        QCOMPARE(db.integer("PRAGMA user_version"), 6);
        QVERIFY(store.readCatalog() == saved);
    }

    void subscriptionRenameRejectsCollisionsStaleVersionsAndMixedWrites() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("unchanged.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog seed;
        QVERIFY(store.readCatalog() && appendTestGroup(store, seed, "Work"));
        QCOMPARE(store.saveCatalog({"first", {1, 1}, seed.versions}, seed), CommitState::Committed);
        auto before = seed;
        QVERIFY(appendTestGroup(store, before, "Travel"));
        QCOMPARE(store.saveCatalog({"second", seed.versions, before.versions}, before),
                 CommitState::Committed);
        auto next = before;
        ++next.versions.catalogRevision;
        next.subscriptions.back().name = "New";
        auto reject = [&](const LocalCatalog& bad) {
            QCOMPARE(store.saveCatalog({"invalid", before.versions, bad.versions}, bad),
                     CommitState::NotCommitted);
        };
        for (const auto* name : {"",
                                 " ",
                                 "　",
                                 " leading",
                                 "tail　",
                                 "Work",
                                 "wOrK",
                                 "Travel",
                                 "TRAVEL",
                                 "Local",
                                 "LoCaL nOdEs",
                                 "本地",
                                 "本地节点",
                                 "本地组",
                                 "https://fixture.invalid",
                                 "BEARER test",
                                 "a\nb",
                                 "a\xe2\x80\xae",
                                 "\xc0\x80",
                                 "11111111-2222-3333-4444-555555555555"}) {
            auto bad = next;
            bad.subscriptions.back().name = name;
            reject(bad);
        }
        auto bad = next;
        bad.subscriptions.back().name.resize(129, 'x');
        reject(bad);
        bad = next;
        bad.subscriptions.back().id = 1;
        reject(bad);
        bad = next;
        ++bad.subscriptions.back().updatedAtUtc;
        reject(bad);
        auto replacement = store.protectSubscriptionSource(next.subscriptions.back().id,
                                                           "https://other.invalid", "", "", 500);
        QVERIFY(replacement);
        bad = next;
        bad.subscriptions.back().protectedSource = *replacement;
        reject(bad);
        bad = next;
        bad.subscriptions.front().name = "Another";
        reject(bad);
        bad = next;
        bad.nodes.front().favorite = true;
        reject(bad);
        bad = next;
        bad.profiles.push_back(
            {next.versions.catalogRevision, "A.conf", "MATCH,DIRECT", 1700000000});
        reject(bad);
        bad = next;
        ++bad.versions.runtimeRevision;
        bad.selected = bad.nodes.back().id;
        reject(bad);
        bad = next;
        ++bad.versions.catalogRevision;
        reject(bad);
        auto stale = before.versions;
        --stale.catalogRevision;
        QCOMPARE(store.saveCatalog({"old-catalog", stale, next.versions}, next),
                 CommitState::NotCommitted);
        stale = before.versions;
        --stale.runtimeRevision;
        QCOMPARE(store.saveCatalog({"old-runtime", stale, next.versions}, next),
                 CommitState::NotCommitted);
        QCOMPARE(SecondConnection(path).integer("SELECT count(*) FROM catalog_receipts"), 2);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == before);
    }

    void hiddenSubscriptionCharactersCannotBypassNamesOrBlockAnOldCatalog() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("hidden.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog first;
        QVERIFY(store.readCatalog() && appendTestGroup(store, first, "Work"));
        const CatalogWrite create{"initial", {1, 1}, first.versions};
        for (const auto* name : {"\u00ad", "\u061c", "Lo\u00adcal", "本\u061c地"}) {
            auto bad = first;
            bad.subscriptions.front().name = name;
            QCOMPARE(store.saveCatalog(create, bad), CommitState::NotCommitted);
        }
        QCOMPARE(store.saveCatalog(create, first), CommitState::Committed);
        // 用第二连接还原此前可保存的格式字符。只读、改其他字段均不应改写历史名称。
        SecondConnection db(path);
        QVERIFY(db.run("UPDATE subscriptions SET name=char(0xad,0x3000)||'Wo'||char(0x61c)||"
                       "'rk'||char(32,0xad) WHERE id=2"));
        first.subscriptions.front().name = "\u00ad\u3000Wo\u061crk \u00ad";
        QVERIFY(SqliteCatalogStore(path).readCatalog() == first);
        auto both = first;
        QVERIFY(appendTestGroup(store, both, "Travel"));
        const CatalogWrite add{"second", first.versions, both.versions};
        auto collision = both;
        collision.subscriptions.back().name = "WORK";
        QCOMPARE(store.saveCatalog(add, collision), CommitState::NotCommitted);
        QCOMPARE(store.saveCatalog(add, both), CommitState::Committed);
        auto corrected = both;
        ++corrected.versions.catalogRevision;
        const CatalogWrite rename{"rename", both.versions, corrected.versions};
        for (const auto* name : {"\u00ad", "\u061c", "Wo\u00adrk", "Wo\u061crk", "work"}) {
            auto bad = corrected;
            bad.subscriptions.back().name = name;
            QCOMPARE(store.saveCatalog(rename, bad), CommitState::NotCommitted);
        }
        QVERIFY(SqliteCatalogStore(path).readCatalog() == both);
        corrected.subscriptions.front().name = "Work";
        QCOMPARE(store.saveCatalog(rename, corrected), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == corrected);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts"), 3);
    }

    void subscriptionSourceIsBoundToItsGroupAndNeverStoredAsPlaintext() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("source.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        std::string url = "https://fixture.invalid/feed?token=url-marker-7113";
        url.resize(4096, 'x');
        std::string agent = "agent-marker-1922";
        agent.resize(256, 'a');
        std::string filter = "filter-marker-3137";
        filter.resize(128, 'b');
        QVERIFY(!store.protectSubscriptionSource(1, url, agent, filter, 500));
        QVERIFY(!store.protectSubscriptionSource(2, "http://fixture.invalid/", "", "", 1));
        QVERIFY(!store.protectSubscriptionSource(2, url + "x", agent, filter, 500));
        QVERIFY(!store.protectSubscriptionSource(2, url, agent + "x", filter, 500));
        QVERIFY(!store.protectSubscriptionSource(2, url, "agent\r\n", filter, 500));
        QVERIFY(!store.protectSubscriptionSource(2, url, agent, filter + "x", 500));
        QVERIFY(!store.protectSubscriptionSource(2, url, agent, filter, 0));
        QVERIFY(!store.protectSubscriptionSource(2, url, agent, filter, 501));
        auto sealed = store.protectSubscriptionSource(2, url, agent, filter, 500);
        QVERIFY(sealed && sealed->size() > maxProtectedBytes &&
                sealed->size() <= maxProtectedSourceBytes);
        LocalCatalog group;
        QVERIFY(appendTestGroup(store, group, "Work"));
        auto& source = group.subscriptions.front();
        source.protectedSource = *sealed;
        bool exact = false;
        auto inspect = [&](auto address, auto userAgent, auto text, auto limit) {
            exact = url == address && agent == userAgent && filter == text && limit == 500;
        };
        QVERIFY(readSubscriptionSource(source, inspect) && exact);
        auto wrong = source;
        ++wrong.id;
        auto never = [](auto, auto, auto, auto) { QFAIL("invalid source reached receiver"); };
        QVERIFY(!readSubscriptionSource(wrong, never));
        wrong = source;
        wrong.protectedSource[0] ^= 1;
        QVERIFY(!readSubscriptionSource(wrong, never));
        wrong.protectedSource = group.nodes.front().authentication;
        QVERIFY(!readSubscriptionSource(wrong, never));
        const CatalogWrite change{"protected", {1, 1}, group.versions};
        source.protectedSource.assign(url.begin(), url.end());
        QCOMPARE(store.saveCatalog(change, group), CommitState::NotCommitted);
        source.protectedSource = *sealed;
        QCOMPARE(store.saveCatalog(change, group), CommitState::Committed);
        auto reopened = SqliteCatalogStore(path).readCatalog();
        QVERIFY(reopened && *reopened == group);
        exact = false;
        QVERIFY(readSubscriptionSource(reopened->subscriptions.front(), inspect) && exact);
        SecondConnection db(path);
        QVERIFY(db.run("BEGIN IMMEDIATE; UPDATE subscriptions SET protected_source=zeroblob(20);"));
        QVERIFY(QFile::exists(dir.filePath("source.sqlite-journal")));
        for (const auto& entry : QDir(dir.path()).entryList(QDir::Files)) {
            QFile file(dir.filePath(entry));
            QVERIFY(file.open(QIODevice::ReadOnly));
            const auto bytes = file.readAll();
            QVERIFY(!bytes.contains("url-marker-7113") && !bytes.contains("agent-marker-1922") &&
                    !bytes.contains("filter-marker-3137") && !bytes.contains("fixture-password"));
        }
        QVERIFY(db.run("ROLLBACK; UPDATE subscriptions SET protected_source=zeroblob(20)"));
        QVERIFY(!store.readCatalog() && !store.inspectCommit(change.changeId));
    }

    void subscriptionMigrationAndReceiptCommitTogether_data() {
        QTest::addColumn<bool>("profileFirst");
        QTest::newRow("v4 empty catalog") << false;
        QTest::newRow("v5 existing selection and profile") << true;
    }

    void subscriptionMigrationAndReceiptCommitTogether() {
        QFETCH(bool, profileFirst);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("groups.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog initial;
        QVERIFY(store.readCatalog() == initial);
        if (profileFirst) {
            initial = {{2, 2}, {{2, "local.invalid", 80, "Existing"}}, 2};
            QCOMPARE(store.saveCatalog({"node", {1, 1}, {2, 2}}, initial), CommitState::Committed);
            initial.versions.catalogRevision = 3;
            initial.profiles.push_back({3, "work.conf", "MATCH,PROXY", 1700000000});
            QCOMPARE(store.saveCatalog({"profile", {2, 2}, {3, 2}}, initial),
                     CommitState::Committed);
        }
        SecondConnection db(path);
        const int oldVersion = profileFirst ? 5 : 4;
        const auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences && store.readCatalog() == initial);
        QCOMPARE(db.integer("PRAGMA user_version"), oldVersion);
        auto first = initial;
        QVERIFY(appendTestGroup(store, first, "First"));
        const CatalogWrite write{"first", initial.versions, first.versions};
        QVERIFY(db.run("CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'fixture'); END;"));
        QCOMPARE(store.saveCatalog(write, first), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), oldVersion);
        QCOMPARE(db.integer("SELECT count(*) FROM sqlite_master WHERE name='subscriptions'"), 0);
        QCOMPARE(db.integer("SELECT count(*) FROM pragma_table_info('http_nodes') "
                            "WHERE name='subscription_id'"),
                 0);
        QCOMPARE(db.integer("SELECT count(*) FROM sqlite_master WHERE name='routing_profiles'"),
                 profileFirst ? 1 : 0);
        QCOMPARE(db.integer("SELECT count(*) FROM http_authentication"), 0);
        QVERIFY(store.readCatalog() == initial && db.run("DROP TRIGGER fail_receipt"));
        QCOMPARE(store.saveCatalog(write, first), CommitState::Committed);
        QCOMPARE(SqliteCatalogStore(path).saveCatalog(write, first), CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), 6);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='first'"), 1);
        QCOMPARE(db.integer("SELECT count(*) FROM http_nodes WHERE subscription_id IS NOT NULL"),
                 3);
        QCOMPARE(db.integer("SELECT count(*) FROM http_authentication"), 2);
        QCOMPARE(db.integer("SELECT count(*) FROM vless_options"), 1);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == first && first.selected == 2);
        auto manual = first;
        ++manual.versions.catalogRevision;
        manual.nodes.push_back({first.nodes.back().id + 1, "manual.invalid", 80, "Local"});
        QCOMPARE(store.saveCatalog({"manual", first.versions, manual.versions}, manual),
                 CommitState::Committed);
        auto next = manual;
        QVERIFY(appendTestGroup(store, next, "Second"));
        QCOMPARE(store.saveCatalog({"second", manual.versions, next.versions}, next),
                 CommitState::Committed);
        auto withProfile = next;
        const auto profileId = ++withProfile.versions.catalogRevision;
        withProfile.profiles.push_back({profileId, "later.conf", "MATCH,DIRECT", 1700000100});
        QCOMPARE(store.saveCatalog({"later", next.versions, withProfile.versions}, withProfile),
                 CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), 6);
        auto favorite = withProfile;
        ++favorite.versions.catalogRevision;
        favorite.nodes.back().favorite = true;
        QCOMPARE(store.saveCatalog({"favorite", withProfile.versions, favorite.versions}, favorite),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == favorite);
        auto clear = favorite;
        ++clear.versions.catalogRevision;
        ++clear.versions.runtimeRevision;
        clear.highestRemovedNodeId = favorite.nodes.back().id;
        clear.nodes.clear();
        clear.selected.reset();
        const CatalogWrite remove{"clear", favorite.versions, clear.versions};
        QCOMPARE(store.saveCatalog(remove, clear), CommitState::NotCommitted);
        clear.subscriptions.clear();
        QCOMPARE(store.saveCatalog(remove, clear), CommitState::Committed);
        QCOMPARE(db.integer("SELECT count(*) FROM subscriptions"), 0);
        QCOMPARE(db.integer("SELECT count(*) FROM http_authentication"), 0);
        QCOMPARE(db.integer("SELECT count(*) FROM vless_options"), 0);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == clear && store.inspectCommit("first"));
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == preferences);
        auto again = clear;
        QVERIFY(appendTestGroup(store, again, "First"));
        QCOMPARE(store.saveCatalog({"again", clear.versions, again.versions}, again),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == again);
    }

    void clearingAllNodesReservesBatchIdsAtomically_data() {
        QTest::addColumn<bool>("local");
        QTest::newRow("v6 single subscription") << false;
        QTest::newRow("v17 manual and subscription") << true;
    }

    void clearingAllNodesReservesBatchIdsAtomically() {
        QFETCH(bool, local);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("clear.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog before;
        QVERIFY(store.readCatalog() == before);
        if (local) {
            before = {{2, 2}, {{2, "local.invalid", 80, "Local", true}}, 2};
            QCOMPARE(store.saveCatalog({"node", {1, 1}, before.versions}, before),
                     CommitState::Committed);
            before.profiles.push_back({3, "work.conf", "MATCH,DIRECT", 123});
            ++before.versions.catalogRevision;
            QCOMPARE(store.saveCatalog({"profile", {2, 2}, before.versions}, before),
                     CommitState::Committed);
            before.activeProfileId = 3;
            ++before.versions.runtimeRevision;
            QCOMPARE(store.saveCatalog({"activate", {3, 2}, before.versions}, before),
                     CommitState::Committed);
            before.defaultProfileId = 3;
            ++before.versions.catalogRevision;
            QCOMPARE(store.saveCatalog({"default", {3, 3}, before.versions}, before),
                     CommitState::Committed);
            before.selectedScene = 1;
            ++before.versions.runtimeRevision;
            QCOMPARE(store.saveCatalog({"scene", {4, 3}, before.versions}, before),
                     CommitState::Committed);
        }
        const auto prior = before.versions;
        QVERIFY(appendTestGroup(store, before, "First"));
        QCOMPARE(store.saveCatalog({"first", prior, before.versions}, before),
                 CommitState::Committed);
        if (local) {
            before.fallbackEnabled = true;
            before.fallbackGroupId = before.subscriptions.front().id;
            ++before.versions.runtimeRevision;
            QCOMPARE(store.saveCatalog({"enable", {5, 4}, before.versions}, before),
                     CommitState::Committed);
        }
        SqlitePreferenceStore preferenceStore(path);
        const auto original = preferenceStore.readPreferences();
        QVERIFY(original && original->preferenceRevision == 1);
        PreferenceSnapshot preferences{2, original->values};
        preferences.values.language = Language::SimplifiedChinese;
        QVERIFY(preferenceStore.savePreferences(1, preferences) == preferences);
        SecondConnection db(path);
        auto next = before;
        ++next.versions.catalogRevision;
        ++next.versions.runtimeRevision;
        next.nodes.clear();
        next.selected.reset();
        next.subscriptions.clear();
        next.fallbackEnabled = false;
        next.fallbackGroupId.reset();
        const CatalogWrite clear{"clear", before.versions, next.versions};
        QCOMPARE(store.saveCatalog(clear, next), CommitState::NotCommitted);
        next.highestRemovedNodeId = before.nodes.back().id + 1;
        QCOMPARE(store.saveCatalog(clear, next), CommitState::NotCommitted);
        next.highestRemovedNodeId = before.nodes.back().id;
        QVERIFY(next.highestRemovedNodeId > next.versions.catalogRevision);
        QVERIFY(db.run("CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'fixture'); END;"));
        QCOMPARE(store.saveCatalog(clear, next), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), local ? 17 : 6);
        QCOMPARE(db.integer("SELECT count(*) FROM http_authentication"), 2);
        QCOMPARE(db.integer("SELECT count(*) FROM vless_options"), 1);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == before &&
                db.run("DROP TRIGGER fail_receipt"));

        QCOMPARE(store.saveCatalog(clear, next), CommitState::Committed);
        SqliteCatalogStore reopened(path);
        QVERIFY(reopened.readCatalog() == next && reopened.inspectCommit("first"));
        QCOMPARE(reopened.saveCatalog(clear, next), CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), local ? 17 : 15);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='clear'"), 1);
        QCOMPARE(db.integer("SELECT count(*) FROM http_nodes"), 0);
        QCOMPARE(db.integer("SELECT count(*) FROM subscriptions"), 0);
        QCOMPARE(db.integer("SELECT count(*) FROM http_authentication"), 0);
        QCOMPARE(db.integer("SELECT count(*) FROM vless_options"), 0);
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == preferences);

        auto appended = next;
        ++appended.versions.catalogRevision;
        ++appended.versions.runtimeRevision;
        appended.selected = next.highestRemovedNodeId;
        appended.nodes.push_back({*appended.selected, "manual.invalid", 80, "New"});
        const CatalogWrite add{"add", next.versions, appended.versions};
        QCOMPARE(reopened.saveCatalog(add, appended), CommitState::NotCommitted);
        appended.selected = ++appended.nodes.front().id;
        QCOMPARE(reopened.saveCatalog(add, appended), CommitState::Committed);
        QCOMPARE(store.saveCatalog(clear, next), CommitState::NotCommitted);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == appended);
    }

    void deletingSelectedGroupMigratesAtomicallyAndKeepsManualNodeIdentity_data() {
        QTest::addColumn<bool>("global");
        QTest::newRow("v6") << false;
        QTest::newRow("v13") << true;
    }

    void deletingSelectedGroupMigratesAtomicallyAndKeepsManualNodeIdentity() {
        QFETCH(bool, global);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("delete.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog first;
        QVERIFY(store.readCatalog() && appendTestGroup(store, first, "First"));
        QCOMPARE(store.saveCatalog({"first", {1, 1}, first.versions}, first),
                 CommitState::Committed);
        auto before = first;
        ++before.versions.catalogRevision;
        before.nodes.push_back({5, "manual.invalid", 80, "Local", true});
        QCOMPARE(store.saveCatalog({"local", first.versions, before.versions}, before),
                 CommitState::Committed);
        if (global) {
            const auto prior = before.versions;
            before.routeMode = ControlMode::Global;
            ++before.versions.runtimeRevision;
            QCOMPARE(store.saveCatalog({"mode", prior, before.versions}, before),
                     CommitState::Committed);
        }
        const auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences);
        SecondConnection db(path);
        auto next = before;
        ++next.versions.catalogRevision;
        ++next.versions.runtimeRevision;
        next.nodes = {before.nodes.back()};
        next.subscriptions.clear();
        next.selected.reset();
        next.highestRemovedNodeId = 4;
        const CatalogWrite write{"delete", before.versions, next.versions};
        auto mixed = next;
        mixed.nodes.front().favorite = false;
        QCOMPARE(store.saveCatalog(write, mixed), CommitState::NotCommitted);
        mixed = next;
        mixed.highestRemovedNodeId = 3;
        QCOMPARE(store.saveCatalog(write, mixed), CommitState::NotCommitted);
        QVERIFY(db.run("CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'fixture'); END;"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), global ? 13 : 6);
        QCOMPARE(db.integer("SELECT count(*) FROM http_authentication"), 2);
        QVERIFY(store.readCatalog() == before && db.run("DROP TRIGGER fail_receipt"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::Committed);
        QCOMPARE(SqliteCatalogStore(path).saveCatalog(write, next), CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), 15);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='delete'"), 1);
        QCOMPARE(db.integer("SELECT count(*) FROM subscriptions"), 0);
        QCOMPARE(db.integer("SELECT count(*) FROM http_authentication"), 0);
        QCOMPARE(db.integer("SELECT count(*) FROM vless_options"), 0);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == next);
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == preferences);
        auto appended = next;
        QVERIFY(appendTestGroup(store, appended, "Again") && !appended.selected);
        QCOMPARE(store.saveCatalog({"again", next.versions, appended.versions}, appended),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == appended);
        QVERIFY(db.run("PRAGMA user_version=14"));
        QVERIFY(!store.readCatalog());
    }

    void deletingTailGroupCannotReuseRemovedNodeIds() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("retired.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog first;
        QVERIFY(store.readCatalog() && appendTestGroup(store, first, "First"));
        QCOMPARE(store.saveCatalog({"first", {1, 1}, first.versions}, first),
                 CommitState::Committed);
        auto before = first;
        QVERIFY(appendTestGroup(store, before, "Other"));
        QCOMPARE(store.saveCatalog({"second", first.versions, before.versions}, before),
                 CommitState::Committed);
        auto next = first;
        next.versions.catalogRevision = before.versions.catalogRevision + 1;
        next.highestRemovedNodeId = before.nodes.back().id;
        QCOMPARE(store.saveCatalog({"remove", before.versions, next.versions}, next),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == next && next.highestRemovedNodeId == 7);
        auto appended = next;
        ++appended.versions.catalogRevision;
        appended.nodes.push_back({5, "new.invalid", 80, "New"});
        const CatalogWrite add{"manual", next.versions, appended.versions};
        QCOMPARE(store.saveCatalog(add, appended), CommitState::NotCommitted);
        appended.nodes.back().id = 8;
        QCOMPARE(store.saveCatalog(add, appended), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == appended);
    }

    void clearingAfterGroupRemovalKeepsTheHighestIssuedId_data() {
        QTest::addColumn<bool>("removeFirst");
        QTest::newRow("no selection") << true;
        QTest::newRow("higher prior watermark") << false;
    }

    void clearingAfterGroupRemovalKeepsTheHighestIssuedId() {
        QFETCH(bool, removeFirst);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("history.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog both;
        QVERIFY(store.readCatalog() && appendTestGroup(store, both, "First"));
        QCOMPARE(store.saveCatalog({"first", {1, 1}, both.versions}, both), CommitState::Committed);
        QVERIFY(appendTestGroup(store, both, "Second"));
        QCOMPARE(store.saveCatalog({"second", {2, 2}, both.versions}, both),
                 CommitState::Committed);
        auto one = both;
        ++one.versions.catalogRevision;
        if (removeFirst) {
            one.nodes.erase(one.nodes.begin(), one.nodes.begin() + 3);
            one.subscriptions.erase(one.subscriptions.begin());
            one.highestRemovedNodeId = 4;
            one.selected.reset();
            ++one.versions.runtimeRevision;
        } else {
            one.nodes.erase(one.nodes.begin() + 3, one.nodes.end());
            one.subscriptions.pop_back();
            one.highestRemovedNodeId = 7;
        }
        QCOMPARE(store.saveCatalog({"remove", both.versions, one.versions}, one),
                 CommitState::Committed);
        LocalCatalog empty;
        empty.versions = {5, 3};
        empty.highestRemovedNodeId = 7;
        QCOMPARE(store.saveCatalog({"clear", one.versions, empty.versions}, empty),
                 CommitState::Committed);
        SqliteCatalogStore reopened(path);
        QVERIFY(reopened.readCatalog() == empty);
        auto again = empty;
        QVERIFY(appendTestGroup(reopened, again, "First"));
        QCOMPARE(again.subscriptions.front().id, 6u);
        QCOMPARE(again.nodes.front().id, 8u);
        QCOMPARE(reopened.saveCatalog({"again", empty.versions, again.versions}, again),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == again);
    }

    void subscriptionWritesCannotMoveNodesOrReplaceExistingGroups() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("membership.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog initial;
        QVERIFY(store.readCatalog() && appendTestGroup(store, initial, "Work"));
        const CatalogWrite first{"first", {1, 1}, initial.versions};
        auto swapped = initial;
        swapped.selected = swapped.nodes.back().id;
        QCOMPARE(store.saveCatalog(first, swapped), CommitState::NotCommitted);
        QCOMPARE(store.saveCatalog(first, initial), CommitState::Committed);
        auto next = initial;
        QVERIFY(appendTestGroup(store, next, "Second"));
        const CatalogWrite append{"second", initial.versions, next.versions};
        auto reject = [&](LocalCatalog bad) {
            QCOMPARE(store.saveCatalog(append, bad), CommitState::NotCommitted);
            QVERIFY(store.readCatalog() == initial);
        };
        auto bad = next;
        bad.subscriptions.back().name = "WORK";
        reject(bad);
        bad = next;
        bad.subscriptions.back().protectedSource = initial.subscriptions.front().protectedSource;
        reject(bad);
        bad = next;
        bad.subscriptions.front().name = "Changed";
        reject(bad);
        bad = next;
        bad.nodes.back().subscriptionId = initial.subscriptions.front().id;
        reject(bad);
        bad = next;
        bad.nodes.front().favorite = true;
        reject(bad);
        bad = next;
        ++bad.nodes.back().id;
        reject(bad);
        bad = next;
        bad.nodes.resize(initial.nodes.size());
        reject(bad);
        bad = initial;
        bad.versions = next.versions;
        bad.nodes.front().subscriptionId = 0;
        reject(bad);
        bad = initial;
        bad.versions = next.versions;
        bad.nodes.push_back(next.nodes[initial.nodes.size()]);
        bad.nodes.back().subscriptionId = initial.subscriptions.front().id;
        reject(bad);
        QCOMPARE(store.saveCatalog(append, next), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == next);
    }

    void legacySchemasAndOrphanedSubscriptionRowsCannotBeRepairedByAWrite() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("orphans.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalCatalog original{{2, 1}, {}, {}, {{2, "A.conf", "MATCH,DIRECT", 1700000000}}};
        QCOMPARE(store.saveCatalog({"profile", {1, 1}, original.versions}, original),
                 CommitState::Committed);
        auto first = original;
        QVERIFY(appendTestGroup(store, first, "First"));
        const CatalogWrite write{"first", original.versions, first.versions};
        SecondConnection db(path);
        QCOMPARE(db.integer("PRAGMA user_version"), 5);
        QVERIFY(db.run("CREATE TABLE subscriptions(id INTEGER PRIMARY KEY)"));
        QVERIFY(!store.readCatalog() && !store.inspectCommit("profile"));
        QCOMPARE(store.saveCatalog(write, first), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), 5);
        QVERIFY(db.run("DROP TABLE subscriptions"));
        QCOMPARE(store.saveCatalog(write, first), CommitState::Committed);
        auto clear = original;
        clear.versions = {4, 3};
        auto reject = [&] {
            QVERIFY(!store.readCatalog() && !store.inspectCommit("first"));
            QCOMPARE(store.saveCatalog({"clear", first.versions, clear.versions}, clear),
                     CommitState::NotCommitted);
            QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts"), 2);
        };
        QVERIFY(
            db.run("PRAGMA foreign_keys=OFF; UPDATE http_nodes SET subscription_id=4 WHERE id=5"));
        reject();
        QVERIFY(db.run("UPDATE http_nodes SET subscription_id=NULL"));
        reject();
        QVERIFY(db.run("UPDATE http_nodes SET subscription_id=3"));
        QVERIFY(SqliteCatalogStore(path).readCatalog() == first);
        // 丢失全部归属后，批量节点的超前编号不能按手动节点接收。
        QVERIFY(db.run("UPDATE http_nodes SET subscription_id=NULL; DELETE FROM subscriptions"));
        reject();
    }

    void downgradedSubscriptionCatalogCannotHideEmptySchemaOrMissingProfiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("downgrade.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog group;
        QVERIFY(store.readCatalog() && appendTestGroup(store, group, "First"));
        // 末节点 ID 等于清空后的版本，无需补水位。保留 v6 降级场景。
        group.nodes.pop_back();
        QCOMPARE(store.saveCatalog({"first", {1, 1}, group.versions}, group),
                 CommitState::Committed);
        auto clear = LocalCatalog{};
        clear.versions = {3, 3};
        QCOMPARE(store.saveCatalog({"clear", group.versions, clear.versions}, clear),
                 CommitState::Committed);
        SecondConnection db(path);
        QCOMPARE(db.integer("PRAGMA user_version"), 6);
        auto reject = [&] { QVERIFY(!store.readCatalog() && !store.inspectCommit("clear")); };
        QVERIFY(db.run("PRAGMA user_version=5"));
        reject();
        QVERIFY(db.run("PRAGMA user_version=6; DROP TABLE routing_profiles"));
        reject();
    }

    void deletingLastGroupCanRetireIdsAlreadyCoveredByRevision() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("last.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        LocalCatalog group;
        QVERIFY(store.readCatalog() && appendTestGroup(store, group, "First"));
        group.nodes.pop_back();
        QCOMPARE(store.saveCatalog({"first", {1, 1}, group.versions}, group),
                 CommitState::Committed);
        LocalCatalog empty;
        empty.versions = {3, 3};
        empty.highestRemovedNodeId = 3;
        QCOMPARE(store.saveCatalog({"remove", group.versions, empty.versions}, empty),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == empty);
    }

    void fallbackMigrationAndRevocationCommitWithTheirOwnReceipts_data() {
        QTest::addColumn<bool>("scene");
        QTest::newRow("v4") << false;
        QTest::newRow("v16") << true;
    }

    void fallbackMigrationAndRevocationCommitWithTheirOwnReceipts() {
        QFETCH(bool, scene);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("fallback.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalCatalog before{{2, 2}, {{2, "manual.invalid", 80, "A", true}}, 2};
        QCOMPARE(store.saveCatalog({"manual", {1, 1}, before.versions}, before),
                 CommitState::Committed);
        if (scene) {
            const auto prior = before.versions;
            ++before.versions.runtimeRevision;
            before.selectedScene = 1;
            QCOMPARE(store.saveCatalog({"scene", prior, before.versions}, before),
                     CommitState::Committed);
        }
        SecondConnection db(path);
        const auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences && store.readCatalog() == before);
        auto enabled = before;
        ++enabled.versions.runtimeRevision;
        enabled.fallbackEnabled = true;
        const CatalogWrite enable{"enable", before.versions, enabled.versions};
        auto bad = enabled;
        bad.fallbackGroupId = 2;
        QCOMPARE(store.saveCatalog(enable, bad), CommitState::NotCommitted);
        bad = enabled;
        bad.sceneModes[2] = ControlMode::Global;
        QCOMPARE(store.saveCatalog(enable, bad), CommitState::NotCommitted);
        QVERIFY(db.run("CREATE TRIGGER reject_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'fixture'); END;"));
        QCOMPARE(store.saveCatalog(enable, enabled), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), scene ? 16 : 4);
        QVERIFY(store.readCatalog() == before && db.run("DROP TRIGGER reject_receipt"));
        QCOMPARE(store.saveCatalog(enable, enabled), CommitState::Committed);
        QCOMPARE(SqliteCatalogStore(path).saveCatalog(enable, enabled), CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), 17);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='enable'"), 1);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == enabled);
        QVERIFY(
            db.run("CREATE TRIGGER guard_scope BEFORE UPDATE OF route_mode,selected_scene,"
                   "home_mode,office_mode,public_network_mode,selected_node_id,catalog_revision "
                   "ON catalog_state BEGIN SELECT RAISE(ABORT,'fixture'); END;"));
        auto local = enabled;
        ++local.versions.runtimeRevision;
        local.fallbackGroupId = 1;
        QCOMPARE(store.saveCatalog({"local", enabled.versions, local.versions}, local),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == local &&
                db.run("DROP TRIGGER guard_scope"));
        auto subscribed = local;
        QVERIFY(appendTestGroup(store, subscribed, "Work"));
        QCOMPARE(store.saveCatalog({"append", local.versions, subscribed.versions}, subscribed),
                 CommitState::Committed);
        auto work = subscribed;
        ++work.versions.runtimeRevision;
        work.fallbackGroupId = work.subscriptions.front().id;
        QCOMPARE(store.saveCatalog({"work", subscribed.versions, work.versions}, work),
                 CommitState::Committed);
        auto removed = work;
        ++removed.versions.catalogRevision;
        removed.highestRemovedNodeId = removed.nodes.back().id;
        removed.nodes = {work.nodes.front()};
        removed.subscriptions.clear();
        const CatalogWrite remove{"remove", work.versions, removed.versions};
        QCOMPARE(store.saveCatalog(remove, removed), CommitState::NotCommitted);
        removed.fallbackGroupId.reset();
        QCOMPARE(store.saveCatalog(remove, removed), CommitState::NotCommitted);
        removed.fallbackEnabled = false;
        QCOMPARE(store.saveCatalog(remove, removed), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == removed);
        auto current = removed;
        ++current.versions.runtimeRevision;
        current.fallbackEnabled = true;
        QCOMPARE(store.saveCatalog({"current", removed.versions, current.versions}, current),
                 CommitState::Committed);
        auto cleared = current;
        ++cleared.versions.runtimeRevision;
        ++cleared.versions.catalogRevision;
        cleared.nodes.clear();
        cleared.selected.reset();
        cleared.fallbackEnabled = false;
        QCOMPARE(store.saveCatalog({"clear", current.versions, cleared.versions}, cleared),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == cleared);
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == preferences);
        QVERIFY(db.run("PRAGMA user_version=16"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("PRAGMA user_version=17; UPDATE catalog_state SET fallback_enabled=1,"
                       "fallback_group_id=3"));
        QVERIFY(!store.readCatalog());
    }

    void sceneMigrationPreservesModeAndRemovedNodeIdsAcrossReopen_data() {
        QTest::addColumn<bool>("deleted");
        QTest::newRow("v4") << false;
        QTest::newRow("v15") << true;
    }

    void sceneMigrationPreservesModeAndRemovedNodeIdsAcrossReopen() {
        QFETCH(bool, deleted);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("scenes.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalCatalog before{{2, 2}, {{2, "a.invalid", 80, "A", true}}, 2};
        QCOMPARE(store.saveCatalog({"manual", {1, 1}, before.versions}, before),
                 CommitState::Committed);
        if (deleted) {
            auto added = before;
            QVERIFY(appendTestGroup(store, added, "Removed"));
            QCOMPARE(store.saveCatalog({"append", before.versions, added.versions}, added),
                     CommitState::Committed);
            before.highestRemovedNodeId = added.nodes.back().id;
            before.versions.catalogRevision = added.versions.catalogRevision + 1;
            QCOMPARE(store.saveCatalog({"delete", added.versions, before.versions}, before),
                     CommitState::Committed);
        }
        SecondConnection db(path);
        const auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences);
        auto mapped = before;
        ++mapped.versions.runtimeRevision;
        mapped.sceneModes[2] = ControlMode::Direct;
        const CatalogWrite edit{"map", before.versions, mapped.versions};
        auto invalid = mapped;
        invalid.selectedScene = 2;
        invalid.routeMode = ControlMode::Direct;
        QCOMPARE(store.saveCatalog(edit, invalid), CommitState::NotCommitted);
        invalid = mapped;
        invalid.sceneModes[0] = ControlMode::Global;
        QCOMPARE(store.saveCatalog(edit, invalid), CommitState::NotCommitted);
        QVERIFY(db.run("CREATE TRIGGER reject_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'fixture'); END;"));
        QCOMPARE(store.saveCatalog(edit, mapped), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), deleted ? 15 : 4);
        QVERIFY(store.readCatalog() == before && db.run("DROP TRIGGER reject_receipt"));
        QCOMPARE(store.saveCatalog(edit, mapped), CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), 16);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == mapped);
        auto selected = mapped;
        ++selected.versions.runtimeRevision;
        selected.selectedScene = 2;
        const CatalogWrite enter{"enter", mapped.versions, selected.versions};
        QCOMPARE(store.saveCatalog(enter, selected), CommitState::NotCommitted);
        selected.routeMode = ControlMode::Direct;
        QCOMPARE(store.saveCatalog(enter, selected), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == selected);
        auto changed = selected;
        ++changed.versions.runtimeRevision;
        changed.sceneModes[2] = changed.routeMode = ControlMode::Global;
        const CatalogWrite current{"current", selected.versions, changed.versions};
        QCOMPARE(store.saveCatalog(current, changed), CommitState::Committed);
        QCOMPARE(SqliteCatalogStore(path).saveCatalog(current, changed), CommitState::Committed);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='current'"), 1);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == changed);
        auto standalone = changed;
        ++standalone.versions.runtimeRevision;
        standalone.selectedScene.reset();
        QCOMPARE(store.saveCatalog({"exit", changed.versions, standalone.versions}, standalone),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == standalone);
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == preferences);
        QVERIFY(db.run("CREATE TRIGGER guard_mapping BEFORE UPDATE OF route_mode,selected_scene,"
                       "home_mode,public_network_mode,selected_node_id,catalog_revision ON "
                       "catalog_state BEGIN SELECT RAISE(ABORT,'fixture'); END;"));
        auto office = standalone;
        ++office.versions.runtimeRevision;
        office.sceneModes[1] = ControlMode::Direct;
        QCOMPARE(store.saveCatalog({"office", standalone.versions, office.versions}, office),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == office &&
                db.run("DROP TRIGGER guard_mapping"));
        QVERIFY(db.run("UPDATE catalog_state SET selected_scene=0"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("UPDATE catalog_state SET selected_scene=NULL; PRAGMA user_version=15"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("PRAGMA user_version=16; PRAGMA ignore_check_constraints=ON; "
                       "UPDATE catalog_state SET office_mode=4294967296"));
        QVERIFY(!store.readCatalog());
    }

    void directMigrationKeepsTheChosenNodeAndOriginalModeOnRollback_data() {
        QTest::addColumn<bool>("global");
        QTest::newRow("v4") << false;
        QTest::newRow("v13") << true;
    }

    void directMigrationKeepsTheChosenNodeAndOriginalModeOnRollback() {
        QFETCH(bool, global);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("direct.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        SqlitePreferenceStore prefs(path);
        QVERIFY(store.readCatalog());
        const auto preferences = prefs.readPreferences();
        QVERIFY(preferences);
        LocalCatalog before{{2, 2}, {{2, "a.invalid", 80, "A", true}}, 2};
        QCOMPARE(store.saveCatalog({"one", {1, 1}, before.versions}, before), CommitState::Committed);
        before.nodes.push_back({3, "b.invalid", 81, "B"});
        ++before.versions.catalogRevision;
        QCOMPARE(store.saveCatalog({"two", {2, 2}, before.versions}, before), CommitState::Committed);
        if (global) {
            before.routeMode = ControlMode::Global;
            ++before.versions.runtimeRevision;
            QCOMPARE(store.saveCatalog({"global", {3, 2}, before.versions}, before), CommitState::Committed);
        }
        SecondConnection db(path);
        const auto priorVersion = global ? 13 : 4;
        QCOMPARE(db.integer("PRAGMA user_version"), priorVersion);
        auto next = before;
        next.routeMode = ControlMode::Direct;
        ++next.versions.runtimeRevision;
        const CatalogWrite write{"direct", before.versions, next.versions};
        auto mixed = next;
        mixed.selected = 3;
        QCOMPARE(store.saveCatalog(write, mixed), CommitState::NotCommitted);
        QVERIFY(db.run("CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'cancel'); END;"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), priorVersion);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == before);
        QVERIFY(db.run("DROP TRIGGER fail_receipt"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), 14);
        QCOMPARE(db.integer("SELECT route_mode FROM catalog_state"), 2);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == next && prefs.readPreferences() == preferences);
        auto selected = next;
        selected.selected = 3;
        ++selected.versions.runtimeRevision;
        QCOMPARE(store.saveCatalog({"select", next.versions, selected.versions}, selected),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == selected);
        QVERIFY(db.run("PRAGMA user_version=13"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("PRAGMA user_version=14"));
        auto restored = selected;
        restored.routeMode = before.routeMode;
        ++restored.versions.runtimeRevision;
        QCOMPARE(store.saveCatalog({"return", selected.versions, restored.versions}, restored),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == restored);
        QCOMPARE(db.integer("PRAGMA user_version"), 14);
        QVERIFY(db.run("PRAGMA ignore_check_constraints=ON; UPDATE catalog_state SET route_mode=3; "
                       "PRAGMA ignore_check_constraints=OFF"));
        QVERIFY(!store.readCatalog());
    }

    void modeIsAtomicAcrossMigrationAndDoesNotRewriteSelectionOrProfiles_data() {
        QTest::addColumn<bool>("custom");
        QTest::newRow("v4") << false;
        QTest::newRow("v12") << true;
    }

    void modeIsAtomicAcrossMigrationAndDoesNotRewriteSelectionOrProfiles() {
        QFETCH(bool, custom);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("mode.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalCatalog before{{2, 2}, {{2, "node.invalid", 8080, "A", true}}, 2};
        QCOMPARE(store.saveCatalog({"node", {1, 1}, before.versions}, before), CommitState::Committed);
        if (custom) {
            before.profiles.push_back({3, "work.conf", "MATCH,DIRECT", 123});
            ++before.versions.catalogRevision;
            QCOMPARE(store.saveCatalog({"work", {2, 2}, before.versions}, before), CommitState::Committed);
            before.activeProfileId = 3;
            ++before.versions.runtimeRevision;
            QCOMPARE(store.saveCatalog({"activate", {3, 2}, before.versions}, before), CommitState::Committed);
            before.defaultProfileId = 3;
            ++before.versions.catalogRevision;
            QCOMPARE(store.saveCatalog({"default", {3, 3}, before.versions}, before), CommitState::Committed);
        }
        const auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences && store.readCatalog() == before && before.routeMode == ControlMode::Rule);
        SecondConnection db(path);
        auto next = before;
        next.routeMode = ControlMode::Global;
        ++next.versions.runtimeRevision;
        const CatalogWrite write{"global", before.versions, next.versions};
        auto bad = next;
        bad.routeMode = static_cast<ControlMode>(99);
        QCOMPARE(store.saveCatalog(write, bad), CommitState::NotCommitted);
        bad = next;
        bad.nodes.front().favorite = false;
        ++bad.versions.catalogRevision;
        QCOMPARE(store.saveCatalog({"mixed", before.versions, bad.versions}, bad), CommitState::NotCommitted);
        if (custom) {
            bad = next;
            bad.activeProfileId = 1;
            QCOMPARE(store.saveCatalog(write, bad), CommitState::NotCommitted);
        }
        QVERIFY(db.run("CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'cancel'); END;"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), custom ? 12 : 4);
        QCOMPARE(db.integer("SELECT count(*) FROM pragma_table_info('catalog_state') "
                            "WHERE name='route_mode'"), 0);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == before);
        QVERIFY(db.run("DROP TRIGGER fail_receipt; CREATE TRIGGER no_other_change "
                       "BEFORE UPDATE OF catalog_revision,active_profile_id,default_profile_id,selected_node_id "
                       "ON catalog_state BEGIN SELECT RAISE(ABORT,'catalog'); END;"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), 13);
        QCOMPARE(db.integer("SELECT route_mode FROM catalog_state"), 1);
        SqliteCatalogStore reopened(path);
        QVERIFY(reopened.readCatalog() == next && SqlitePreferenceStore(path).readPreferences() == preferences);
        const auto receipt = reopened.inspectCommit(write.changeId);
        QVERIFY(receipt && receipt->write == write && receipt->state == CommitState::Committed);
        QCOMPARE(reopened.saveCatalog(write, next), CommitState::Committed);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='global'"), 1);
        auto restored = next;
        restored.routeMode = ControlMode::Rule;
        ++restored.versions.runtimeRevision;
        QCOMPARE(reopened.saveCatalog({"rules", next.versions, restored.versions}, restored),
                 CommitState::Committed);
        QVERIFY(store.readCatalog() == restored);
        QCOMPARE(db.integer("SELECT route_mode FROM catalog_state"), 0);
        QVERIFY(db.run("DROP TRIGGER no_other_change; PRAGMA ignore_check_constraints=ON; "
                       "UPDATE catalog_state SET route_mode=2; PRAGMA ignore_check_constraints=OFF"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("UPDATE catalog_state SET route_mode=0; PRAGMA user_version=12"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("PRAGMA user_version=13; ALTER TABLE catalog_state DROP COLUMN route_mode"));
        QVERIFY(!store.readCatalog());
    }

    void settingDefaultIsAtomicAndIndependentOfActivation_data() {
        QTest::addColumn<bool>("activateFirst");
        QTest::newRow("v5") << false;
        QTest::newRow("v11") << true;
    }

    void settingDefaultIsAtomicAndIndependentOfActivation() {
        QFETCH(bool, activateFirst);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("default.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalCatalog before{{2, 2}, {{2, "node.invalid", 8080, "A", true}}, 2};
        QCOMPARE(store.saveCatalog({"node", {1, 1}, before.versions}, before), CommitState::Committed);
        before.profiles.push_back({3, "work.conf", "MATCH,DIRECT", 123});
        ++before.versions.catalogRevision;
        QCOMPARE(store.saveCatalog({"work", {2, 2}, before.versions}, before), CommitState::Committed);
        before.profiles.push_back({4, "home.conf", "MATCH,REJECT", 456});
        ++before.versions.catalogRevision;
        QCOMPARE(store.saveCatalog({"home", {3, 2}, before.versions}, before), CommitState::Committed);
        if (activateFirst) {
            before.activeProfileId = 3;
            ++before.versions.runtimeRevision;
            QCOMPARE(store.saveCatalog({"activate", {4, 2}, before.versions}, before),
                     CommitState::Committed);
        }
        const auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences && store.readCatalog() == before && before.defaultProfileId == 1);
        SecondConnection db(path);
        auto next = before;
        next.defaultProfileId = 4;
        ++next.versions.catalogRevision;
        const CatalogWrite write{"default", before.versions, next.versions};
        auto bad = next;
        bad.defaultProfileId = 2;
        QCOMPARE(store.saveCatalog(write, bad), CommitState::NotCommitted);
        bad = next;
        bad.activeProfileId = 4;
        ++bad.versions.runtimeRevision;
        QCOMPARE(store.saveCatalog({"mixed", before.versions, bad.versions}, bad),
                 CommitState::NotCommitted);
        bad = next;
        bad.nodes.front().favorite = false;
        QCOMPARE(store.saveCatalog(write, bad), CommitState::NotCommitted);
        QVERIFY(db.run("CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'cancel'); END;"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), activateFirst ? 11 : 5);
        QCOMPARE(db.integer("SELECT count(*) FROM pragma_table_info('catalog_state') "
                            "WHERE name='default_profile_id'"), 0);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == before);
        QVERIFY(db.run("DROP TRIGGER fail_receipt; CREATE TRIGGER no_runtime_change "
                       "BEFORE UPDATE OF runtime_revision,active_profile_id,selected_node_id "
                       "ON catalog_state BEGIN SELECT RAISE(ABORT,'runtime'); END;"));
        QCOMPARE(store.saveCatalog(write, next), CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), 12);
        QCOMPARE(db.integer("SELECT default_profile_id FROM catalog_state"), 4);
        SqliteCatalogStore reopened(path);
        QVERIFY(reopened.readCatalog() == next && SqlitePreferenceStore(path).readPreferences() == preferences);
        const auto receipt = reopened.inspectCommit(write.changeId);
        QVERIFY(receipt && receipt->write == write && receipt->state == CommitState::Committed);
        QCOMPARE(reopened.saveCatalog(write, next), CommitState::Committed);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='default'"), 1);
        QVERIFY(db.run("DROP TRIGGER no_runtime_change"));
        auto restored = next;
        restored.activeProfileId = 4;
        ++restored.versions.runtimeRevision;
        QCOMPARE(reopened.saveCatalog({"restore", next.versions, restored.versions}, restored),
                 CommitState::Committed);
        QVERIFY(store.readCatalog() == restored);
        QVERIFY(db.run("UPDATE catalog_state SET default_profile_id=2"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("UPDATE catalog_state SET default_profile_id=4; PRAGMA user_version=11"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("PRAGMA user_version=12; ALTER TABLE catalog_state DROP COLUMN default_profile_id"));
        QVERIFY(!store.readCatalog());
    }

    void activatingProfileMigratesAndCommitsOnlyTheRuntimeReference_data() {
        QTest::addColumn<bool>("latest");
        QTest::newRow("v5") << false;
        QTest::newRow("v10") << true;
    }

    void activatingProfileMigratesAndCommitsOnlyTheRuntimeReference() {
        QFETCH(bool, latest);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("activate.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalCatalog initial{{2, 2}, {{2, "node.invalid", 8080, "A", true}}, 2};
        initial.nodes.front().passwordTcpFastOpen = latest;
        QCOMPARE(store.saveCatalog({"node", {1, 1}, initial.versions}, initial),
                 CommitState::Committed);
        auto before = initial;
        ++before.versions.catalogRevision;
        before.profiles.push_back({3, "work.conf", "DOMAIN,edge.invalid,DIRECT\nMATCH,PROXY", 123});
        QCOMPARE(store.saveCatalog({"import", initial.versions, before.versions}, before),
                 CommitState::Committed);
        const auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences && store.readCatalog() == before && before.activeProfileId == 1);
        SecondConnection db(path);
        QCOMPARE(db.integer("PRAGMA user_version"), latest ? 10 : 5);
        auto next = before;
        ++next.versions.runtimeRevision;
        next.activeProfileId = 3;
        const CatalogWrite activate{"activate", before.versions, next.versions};
        auto unknown = next;
        unknown.activeProfileId = 2;
        QCOMPARE(store.saveCatalog(activate, unknown), CommitState::NotCommitted);
        auto mixed = next;
        ++mixed.versions.catalogRevision;
        mixed.nodes.front().favorite = false;
        QCOMPARE(store.saveCatalog({"mixed", before.versions, mixed.versions}, mixed),
                 CommitState::NotCommitted);
        QVERIFY(db.run("CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN "
                       "SELECT RAISE(ABORT,'cancel'); END;"));
        QCOMPARE(store.saveCatalog(activate, next), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), latest ? 10 : 5);
        QCOMPARE(db.integer("SELECT count(*) FROM pragma_table_info('catalog_state') "
                            "WHERE name='active_profile_id'"), 0);
        QVERIFY(store.readCatalog() == before);
        QVERIFY(db.run("DROP TRIGGER fail_receipt;"
                       "CREATE TRIGGER unchanged BEFORE UPDATE OF catalog_revision,selected_node_id "
                       "ON catalog_state BEGIN SELECT RAISE(ABORT,'selection'); END;"));
        QCOMPARE(store.saveCatalog(activate, next), CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), 11);
        QCOMPARE(db.integer("SELECT active_profile_id FROM catalog_state"), 3);
        SqliteCatalogStore reopened(path);
        QVERIFY(reopened.readCatalog() == next && SqlitePreferenceStore(path).readPreferences() == preferences);
        const auto receipt = reopened.inspectCommit(activate.changeId);
        QVERIFY(receipt && receipt->write == activate && receipt->state == CommitState::Committed);
        QCOMPARE(reopened.saveCatalog(activate, next), CommitState::Committed);
        QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts WHERE change_id='activate'"), 1);
        auto builtin = next;
        ++builtin.versions.runtimeRevision;
        builtin.activeProfileId = 1;
        QCOMPARE(reopened.saveCatalog({"builtin", next.versions, builtin.versions}, builtin),
                 CommitState::Committed);
        QVERIFY(store.readCatalog() == builtin);
        QCOMPARE(db.integer("PRAGMA user_version"), 11);
        QVERIFY(db.run("UPDATE catalog_state SET active_profile_id=2"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("UPDATE catalog_state SET active_profile_id=3; PRAGMA user_version=10"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("PRAGMA user_version=11; ALTER TABLE catalog_state DROP COLUMN active_profile_id"));
        QVERIFY(!store.readCatalog());
    }

    void firstProfileIsAtomicWithItsReceiptAndLeavesTheActiveNodeAlone() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::filesystem::path path = dir.filePath("profile.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalCatalog original{{2, 2}, {{2, "local.invalid", 8080, "Node"}}, 2};
        QCOMPARE(store.saveCatalog({"node", {1, 1}, {2, 2}}, original), CommitState::Committed);
        auto preferences = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(preferences);
        auto candidate = original;
        candidate.versions.catalogRevision = 3;
        candidate.profiles.push_back({3, "work.conf", "MATCH,PROXY\n", 1700000000});
        const CatalogWrite change{"new-profile", original.versions, candidate.versions};
        SecondConnection db(path);
        QCOMPARE(db.integer("PRAGMA user_version"), 4);
        QVERIFY(db.run("CREATE TRIGGER fail_receipt BEFORE INSERT ON catalog_receipts BEGIN SELECT "
                       "RAISE(ABORT,'cancel'); END;"));
        QCOMPARE(store.saveCatalog(change, candidate), CommitState::NotCommitted);
        QCOMPARE(db.integer("PRAGMA user_version"), 4);
        QCOMPARE(db.integer("SELECT count(*) FROM sqlite_master WHERE name='routing_profiles'"), 0);
        QVERIFY(store.readCatalog() == original);
        QVERIFY(db.run("DROP TRIGGER fail_receipt"));
        QCOMPARE(store.saveCatalog(change, candidate), CommitState::Committed);
        QCOMPARE(db.integer("PRAGMA user_version"), 5);
        QCOMPARE(store.saveCatalog(change, candidate), CommitState::Committed);
        QCOMPARE(db.integer("SELECT count(*) FROM routing_profiles"), 1);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == candidate);
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == preferences);
        auto wrong = candidate;
        wrong.versions.catalogRevision = 4;
        wrong.profiles[0].rules = "MATCH,REJECT";
        QCOMPARE(store.saveCatalog({"edit", candidate.versions, wrong.versions}, wrong),
                 CommitState::NotCommitted);
        auto next = candidate;
        next.versions.catalogRevision = 4;
        next.profiles.push_back({4, "WORK.conf", "MATCH,DIRECT", 1700000001});
        QCOMPARE(store.saveCatalog({"duplicate", candidate.versions, next.versions}, next),
                 CommitState::NotCommitted);
        next.profiles.back().name = "另一个.conf";
        next.profiles.back().rules = std::string(32769, 'x');
        QCOMPARE(store.saveCatalog({"oversize", candidate.versions, next.versions}, next),
                 CommitState::NotCommitted);
        QVERIFY(store.readCatalog() == candidate);
        next.profiles.back().rules = "MATCH,DIRECT";
        QCOMPARE(store.saveCatalog({"second", candidate.versions, next.versions}, next),
                 CommitState::Committed);
        auto favorite = next;
        favorite.versions.catalogRevision = 5;
        favorite.nodes[0].favorite = true;
        QCOMPARE(store.saveCatalog({"favorite", next.versions, favorite.versions}, favorite),
                 CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == favorite);
        QVERIFY(db.run("DROP TABLE routing_profiles"));
        QVERIFY(!store.readCatalog());
    }

    void exportOnlyWritesThreeUtf8FieldsWithExactItemAndByteCounts() {
        for (int count : {1, 500}) {
            ExportFixture fixture;
            QVERIFY(fixture.prepare());
            if (count == 1)
                QVERIFY(std::filesystem::remove(fixture.path));
            SelectedExportFiles files;
            const auto token = fixture.authorize(files);
            QVERIFY(token && token->value);
            ExportRows rows;
            for (int i = 0; i < count; ++i)
                rows.push_back({"节点 \"A\" 🚢 " + std::to_string(i), "HTTP", "组\\样例"});
            const auto result = files.writeNodeList({*token, 7}, rows, {});
            const auto* receipt = std::get_if<ExportReceipt>(&result);
            const auto bytes = fixture.read();
            QVERIFY(receipt && receipt->count == rows.size() &&
                    receipt->bytes == static_cast<std::uint64_t>(bytes.size()));
            const auto document = QJsonDocument::fromJson(bytes);
            QVERIFY(document.isArray());
            const auto array = document.array();
            QCOMPARE(array.size(), count);
            for (int i = 0; i < count; ++i) {
                const auto object = array.at(i).toObject();
                QVERIFY(object.size() == 3 &&
                        object.value("name").toString().toStdString() == rows[i].name &&
                        object.value("protocol").toString() == "HTTP" &&
                        object.value("group").toString().toStdString() == rows[i].group);
            }
            QVERIFY(!bytes.contains("fixture-secret") && !bytes.contains("清单.json") &&
                    !bytes.contains(QByteArray::number(static_cast<qulonglong>(token->value))));
            QVERIFY(fixture.clean());
        }
    }

    void exportRejectsInvalidTargetsAndConsumesOnlyAnAuthorizedInstance() {
        ExportFixture fixture;
        QVERIFY(fixture.prepare());
        SelectedExportFiles files;
        const auto expires = ExportClock::now() + std::chrono::seconds(60);
        const auto parent = fixture.path.parent_path();
        QVERIFY(!files.authorize({}, 7, expires));
        QVERIFY(!files.authorize(fixture.path, 0, expires));
        QVERIFY(!files.authorize(parent / "list.txt", 7, expires));
        QVERIFY(!files.authorize(parent / "NUL.json", 7, expires));
        QVERIFY(!files.authorize(parent / "file:stream.json", 7, expires));
        QVERIFY(!files.authorize(parent / "." / "test.json", 7, expires));
        QVERIFY(!files.authorize(fixture.path, 7, ExportClock::now()));
        const auto token = fixture.authorize(files);
        QVERIFY(token);
        const ExportRows rows{{"A", "HTTP", "Local"}};
        const ExportOutcome denied = ExportFailure::Unauthorized;
        QVERIFY(files.writeNodeList({*token, 8}, rows, {}) == denied);
        QVERIFY(files.writeNodeList({{0}, 7}, rows, {}) == denied);
        QVERIFY(fixture.read() == "original");
        QVERIFY(std::holds_alternative<ExportReceipt>(files.writeNodeList({*token, 7}, rows, {})));
        const auto written = fixture.read();
        QVERIFY(files.writeNodeList({*token, 7}, rows, {}) == denied);
        const auto revoked = fixture.authorize(files);
        QVERIFY(revoked);
        files.revoke(*revoked);
        QVERIFY(files.writeNodeList({*revoked, 7}, rows, {}) == denied);
        QVERIFY(fixture.read() == written && fixture.clean());
    }

    void exportEnforcesEncodedByteLimitBeforeReplacingAnExistingFile() {
        ExportFixture fixture;
        QVERIFY(fixture.prepare());
        SelectedExportFiles files;
        ExportRows rows{{"A", "HTTP", "Local"}};
        auto token = fixture.authorize(files);
        QVERIFY(token);
        QVERIFY(std::holds_alternative<ExportReceipt>(files.writeNodeList({*token, 7}, rows, {})));
        constexpr std::size_t limit = 1024 * 1024;
        const auto initialSize = static_cast<std::size_t>(fixture.read().size());
        QVERIFY(initialSize > 1 && initialSize < limit);
        // 用额外转义的引号构造边界。按文件编码后的字节数判断，不按输入字符串长度。
        rows[0].name = std::string(limit - initialSize - 1, 'x') + '"';
        token = fixture.authorize(files);
        QVERIFY(token);
        const auto result = files.writeNodeList({*token, 7}, rows, {});
        const ExportReceipt expected{1, limit};
        QVERIFY(result == ExportOutcome{expected});
        const auto complete = fixture.read();
        QVERIFY(complete.size() == limit && QJsonDocument::fromJson(complete).isArray());
        rows[0].name += 'x';
        token = fixture.authorize(files);
        QVERIFY(token);
        QVERIFY(files.writeNodeList({*token, 7}, rows, {}) ==
                ExportOutcome{ExportFailure::TooLarge});
        QVERIFY(fixture.read() == complete && fixture.clean());
    }

    void invalidExportAndPartialDiskFullPreserveTheOriginal() {
        ExportFixture fixture;
        QVERIFY(fixture.prepare());
        SelectedExportFiles files(ExportFileOptions{5, {}});
        const ExportRows rows{{"A", "HTTP", "Local"}};
        const auto check = [&](const ExportRows& input, ExportFailure expected) {
            const auto token = fixture.authorize(files);
            QVERIFY(token);
            QVERIFY(files.writeNodeList({*token, 7}, input, {}) == ExportOutcome{expected});
            QVERIFY(files.writeNodeList({*token, 7}, rows, {}) ==
                    ExportOutcome{ExportFailure::Unauthorized});
            QVERIFY(fixture.read() == "original" && fixture.clean());
        };
        check({}, ExportFailure::InvalidInput);
        check(ExportRows(501, rows.front()), ExportFailure::TooLarge);
        check({{"\xed\xa0\x80", "HTTP", "Local"}}, ExportFailure::InvalidInput);
        check(rows, ExportFailure::Unavailable);
    }

    void exportCancellationUsesTheSuccessfulRenameAsItsCommitPoint() {
        for (const auto stage : {ExportFileStage::BeforeReplace, ExportFileStage::Replaced}) {
            ExportFixture fixture;
            QVERIFY(fixture.prepare());
            std::stop_source stop;
            bool originalBeforeReplace{};
            bool replaced{};
            SelectedExportFiles files(
                ExportFileOptions{{}, [&](ExportFileStage event) {
                                      if (event == ExportFileStage::BeforeReplace)
                                          originalBeforeReplace = fixture.read() == "original";
                                      else
                                          replaced = true;
                                      if (event == stage)
                                          stop.request_stop();
                                  }});
            const auto token = fixture.authorize(files);
            QVERIFY(token);
            const ExportRows rows{{"A", "HTTP", "Local"}};
            const auto result = files.writeNodeList({*token, 7}, rows, stop.get_token());
            QVERIFY(stop.stop_requested() && originalBeforeReplace && fixture.clean());
            if (stage == ExportFileStage::BeforeReplace) {
                QVERIFY(!replaced && result == ExportOutcome{ExportFailure::Cancelled});
                QVERIFY(fixture.read() == "original");
            } else {
                QVERIFY(replaced && std::holds_alternative<ExportReceipt>(result));
                QVERIFY(QJsonDocument::fromJson(fixture.read()).isArray());
            }
            QVERIFY(files.writeNodeList({*token, 7}, rows, {}) ==
                    ExportOutcome{ExportFailure::Unauthorized});
        }
    }

    void expiredExportAndLockedDestinationLeaveNoTemporaryFiles() {
        ExportFixture fixture;
        QVERIFY(fixture.prepare());
        const auto expires = ExportClock::now() + std::chrono::milliseconds(250);
        SelectedExportFiles expiring(
            ExportFileOptions{{}, [&](ExportFileStage event) {
                                  // MinGW 下 sleep_until
                                  // 可在截止前数百微秒返回。必须以写端所用时钟确认过期。
                                  if (event == ExportFileStage::BeforeReplace)
                                      while (ExportClock::now() < expires)
                                          std::this_thread::sleep_until(expires);
                              }});
        const auto token = expiring.authorize(fixture.path, 7, expires);
        QVERIFY(token);
        const ExportRows rows{{"A", "HTTP", "Local"}};
        QVERIFY(expiring.writeNodeList({*token, 7}, rows, {}) ==
                ExportOutcome{ExportFailure::Expired});
        QVERIFY(fixture.read() == "original" && fixture.clean());

        SelectedExportFiles files;
        const auto locked = fixture.authorize(files);
        QVERIFY(locked);
        const auto reader = CreateFileW(fixture.path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(reader != INVALID_HANDLE_VALUE);
        const auto release = qScopeGuard([&] { CloseHandle(reader); });
        QVERIFY(files.writeNodeList({*locked, 7}, rows, {}) ==
                ExportOutcome{ExportFailure::Unavailable});
        QVERIFY(fixture.read() == "original" && fixture.clean());
    }

    void newAndChangedTargetsAreRecheckedImmediatelyBeforeRename() {
        for (bool existed : {false, true}) {
            ExportFixture fixture;
            QVERIFY(fixture.prepare());
            if (!existed)
                QVERIFY(std::filesystem::remove(fixture.path));
            bool changed{};
            SelectedExportFiles files(
                ExportFileOptions{{}, [&](ExportFileStage event) {
                                      if (event == ExportFileStage::BeforeReplace)
                                          changed = fixture.write("external update");
                                  }});
            const auto token = fixture.authorize(files);
            QVERIFY(token);
            const ExportRows rows{{"A", "HTTP", "Local"}};
            QVERIFY(files.writeNodeList({*token, 7}, rows, {}) ==
                    ExportOutcome{ExportFailure::Unavailable});
            QVERIFY(changed && fixture.read() == "external update" && fixture.clean());
        }
    }

    void exportRefusesAnEqualLengthReplacementAndReadOnlyFiles() {
        ExportFixture fixture;
        QVERIFY(fixture.prepare());
        SelectedExportFiles files;
        const auto token = fixture.authorize(files);
        QVERIFY(token);
        const auto original = fixture.path.parent_path() / "original.json";
        std::error_code error;
        std::filesystem::rename(fixture.path, original, error);
        QVERIFY(!error && fixture.write("external"));
        const ExportRows rows{{"A", "HTTP", "Local"}};
        QVERIFY(files.writeNodeList({*token, 7}, rows, {}) ==
                ExportOutcome{ExportFailure::Unavailable});
        QVERIFY(fixture.read() == "external" && std::filesystem::remove(original));
        QVERIFY(SetFileAttributesW(fixture.path.c_str(), FILE_ATTRIBUTE_READONLY));
        const auto restore =
            qScopeGuard([&] { SetFileAttributesW(fixture.path.c_str(), FILE_ATTRIBUTE_NORMAL); });
        QVERIFY(!fixture.authorize(files) && fixture.clean());
    }

    void exportCannotFollowAReplacedParentDirectory() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const std::filesystem::path folder = root.filePath("target").toStdWString();
        QVERIFY(std::filesystem::create_directory(folder));
        const auto path = folder / "list.json";
        SelectedExportFiles files;
        const auto token = files.authorize(path, 7, ExportClock::now() + std::chrono::seconds(60));
        QVERIFY(token);
        std::error_code error;
        const auto renamed = folder.parent_path() / "original";
        std::filesystem::rename(folder, renamed, error);
        QVERIFY(!error && std::filesystem::create_directory(folder));
        const ExportRows rows{{"A", "HTTP", "Local"}};
        QVERIFY(files.writeNodeList({*token, 7}, rows, {}) ==
                ExportOutcome{ExportFailure::Unavailable});
        QVERIFY(std::filesystem::is_empty(folder) && std::filesystem::is_empty(renamed));
    }

    void preferencesRoundTripIndependentlyAndRejectStaleWriters() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("设置/catalog.sqlite3").toStdWString();
        SqlitePreferenceStore first(path), second(path);
        QVERIFY(!first.readPreferences());
        QVERIFY(!std::filesystem::exists(path));
        SqliteCatalogStore catalog(path);
        QVERIFY(catalog.readCatalog());
        const LocalCatalog saved{{2, 2}, {{2, "example.test", 80, "test"}}, 2};
        QCOMPARE(catalog.saveCatalog({"created", {1, 1}, {2, 2}}, saved), CommitState::Committed);
        const auto initial = first.readPreferences();
        QVERIFY(initial && initial->preferenceRevision == 1);
        QCOMPARE(initial->values.language, Language::English);
        QCOMPARE(initial->values.probeMethod, ProbeMethod::Tcp);
        QCOMPARE(initial->values.logRetention, LogRetention::Off);
        QVERIFY(initial->values == PreferenceValues{});

        PreferenceSnapshot changed{2, initial->values};
        changed.values.language = Language::Default;
        changed.values.probeMethod = ProbeMethod::Http;
        changed.values.logRetention = LogRetention::Days7;
        changed.values.profileUpdate = UpdateFrequency::Weekly;
        changed.values.subscriptionUpdate = UpdateFrequency::Hours6;
        changed.values.regionDatabaseUpdate = UpdateFrequency::Daily;
        changed.values.vpnReminder = true;
        changed.values.gentlePolicy = false;
        changed.values.excludeRoute = true;
        changed.values.lightMode = true;
        const auto confirmed = first.savePreferences(1, changed);
        QVERIFY(confirmed && confirmed->preferenceRevision == 2 &&
                confirmed->values == changed.values);
        QVERIFY(!second.savePreferences(1, {2, initial->values}));
        QVERIFY(!second.savePreferences(2, {4, initial->values}));
        const auto reopened = SqlitePreferenceStore(path).readPreferences();
        QVERIFY(reopened && reopened->preferenceRevision == 2 &&
                reopened->values == changed.values);
        changed.preferenceRevision = 3;
        changed.values.language = Language::SimplifiedChinese;
        QVERIFY(second.savePreferences(2, changed));
        const auto again = first.readPreferences();
        QVERIFY(again && again->preferenceRevision == 3 && again->values == changed.values);
        changed.preferenceRevision = 4;
        changed.values.language = Language::English;
        QVERIFY(first.savePreferences(3, changed));
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == changed);
        QVERIFY(catalog.readCatalog() == saved);
        const auto receipt = catalog.inspectCommit("created");
        QVERIFY(receipt && receipt->state == CommitState::Committed);
    }

    void existingPreferencesKeepLanguageAndRevisionWhenThemeIsAdded() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("catalog.sqlite3").toStdWString();
        QVERIFY(SqliteCatalogStore(path).readCatalog());
        SqlitePreferenceStore store(path);
        QVERIFY(store.readPreferences());
        SecondConnection db(path);
        QVERIFY(db.run("ALTER TABLE desktop_preferences DROP COLUMN light_mode;"
                       "UPDATE desktop_preferences SET language=1, preference_revision=9"));
        const auto old = store.readPreferences();
        QVERIFY(old && !old->values.lightMode && old->preferenceRevision == 9 &&
                old->values.language == Language::SimplifiedChinese);
        auto next = *old;
        ++next.preferenceRevision;
        next.values.lightMode = true;
        QVERIFY(store.savePreferences(9, next) == next);
        QVERIFY(SqlitePreferenceStore(path).readPreferences() == next);
    }

    void preferenceErrorsNeverResetInvalidRowsOrMigrateTheCatalog() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("catalog.sqlite3").toStdWString();
        SqliteCatalogStore catalog(path);
        QVERIFY(catalog.readCatalog());
        SqlitePreferenceStore preferences(path);
        SecondConnection db(path);
        QVERIFY(db.prepareVersionThreeFixture());
        QVERIFY(db.run("DROP TABLE vless_options; PRAGMA user_version=2"));
        QVERIFY(!preferences.readPreferences());
        QCOMPARE(db.integer("PRAGMA user_version"), 2);
        QVERIFY(catalog.readCatalog());
        QVERIFY(preferences.readPreferences());
        QVERIFY(!preferences.savePreferences(0, {1, {}}));
        PreferenceSnapshot candidate{2, {}};
        candidate.values.language = static_cast<Language>(3);
        QVERIFY(!preferences.savePreferences(1, candidate));
        candidate.values.language = Language::Default;
        QVERIFY(db.run("PRAGMA journal_mode=DELETE; BEGIN; SELECT * FROM desktop_preferences"));
        QVERIFY(!preferences.savePreferences(1, candidate));
        QVERIFY(db.run("ROLLBACK"));
        QCOMPARE(db.integer("SELECT preference_revision FROM desktop_preferences"), 1);
        QCOMPARE(db.integer("SELECT language FROM desktop_preferences"), 2);

        QVERIFY(db.run("UPDATE desktop_preferences SET language=4294967298"));
        QVERIFY(!preferences.readPreferences());
        QVERIFY(!preferences.savePreferences(1, candidate));
        QCOMPARE(db.integer("SELECT language=4294967298 FROM desktop_preferences"), 1);
        QVERIFY(db.run("UPDATE desktop_preferences SET language=1, gentle_policy=2"));
        QVERIFY(!preferences.readPreferences());
        QVERIFY(!preferences.savePreferences(1, candidate));
        QVERIFY(db.run("UPDATE desktop_preferences SET gentle_policy=1, preference_revision=0"));
        QVERIFY(!preferences.readPreferences());
        QVERIFY(!preferences.savePreferences(0, {1, {}}));
        QVERIFY(db.run("DELETE FROM desktop_preferences"));
        QVERIFY(!preferences.readPreferences());
        QVERIFY(!preferences.savePreferences(1, candidate));
        QCOMPARE(db.integer("SELECT count(*) FROM desktop_preferences"), 0);
        QVERIFY(catalog.readCatalog() == LocalCatalog{});
    }

    void vlessUsesDistinctContextAndSurvivesVersionTwoUpgrade() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        auto path = root.filePath("fixture.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        {
            SecondConnection db(path);
            QVERIFY(db.prepareVersionThreeFixture());
            QVERIFY(db.run("DROP TABLE vless_options;PRAGMA user_version=2"));
        }
        QVERIFY(store.readCatalog());
        LocalNode node{2,
                       "local.example",
                       443,
                       "Test",
                       true,
                       {},
                       LocalVlessOptions{true, true, false, false, true}};
        const std::string uuid = "e3ad4f94-d093-4f09-a89f-4a6ac2526ede";
        auto box = store.protectAuthentication(node, {}, uuid);
        QVERIFY(box);
        node.authentication = *box;
        LocalCatalog saved{{2, 2}, {node}, 2};
        QCOMPARE(store.saveCatalog({"vless", {1, 1}, {2, 2}}, saved), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == saved);
        QFile bytes(QString::fromStdWString(path));
        QVERIFY(bytes.open(QIODevice::ReadOnly) && !bytes.readAll().contains(uuid.c_str()));
        node.vless.reset();
        QVERIFY(!readNodeAuthentication(node, [](auto, auto) {}));
    }

    void versionThreeUpgradePreservesProtocolsCredentialsAndIndependentState() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("v3.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        SqlitePreferenceStore preferences(path);
        const PreferenceSnapshot language{2, {Language::SimplifiedChinese}};
        QVERIFY(preferences.readPreferences());
        QVERIFY(preferences.savePreferences(1, language) == language);
        LocalNode http{2, "one.example", 8080, "HTTP"};
        LocalNode vless{3, "two.example", 443, "VLESS", true, {}, LocalVlessOptions{true, true}};
        const auto first = store.protectAuthentication(http, "fixture", "old-password");
        const std::string uuid = "53b43970-17f0-42d2-b377-0e77a910a444";
        const auto second = store.protectAuthentication(vless, {}, uuid);
        QVERIFY(first && second);
        http.authentication = *first;
        vless.authentication = *second;
        const CatalogWrite before{"old-vless", {2, 2}, {3, 3}};
        const LocalCatalog original{{3, 3}, {http, vless}, 3};
        QCOMPARE(store.saveCatalog({"old-http", {1, 1}, {2, 2}}, {{2, 2}, {http}, 2}),
                 CommitState::Committed);
        QCOMPARE(store.saveCatalog(before, original), CommitState::Committed);

        SecondConnection db(path);
        QVERIFY(db.prepareVersionThreeFixture());
        QVERIFY(!preferences.readPreferences());
        // 迁移和目录核对必须一起回滚。Vision 缺 TLS 时，不能留下半升级的协议列。
        QVERIFY(db.run("UPDATE vless_options SET tls=0"));
        QVERIFY(!store.readCatalog());
        QCOMPARE(db.integer("PRAGMA user_version"), 3);
        QVERIFY(db.run("UPDATE vless_options SET tls=1"));
        const auto migrated = SqliteCatalogStore(path).readCatalog();
        QVERIFY(migrated && *migrated == original);
        QCOMPARE(db.integer("PRAGMA user_version"), 4);
        QCOMPARE(db.integer("SELECT protocol FROM http_nodes WHERE id=2"), 0);
        QCOMPARE(db.integer("SELECT protocol FROM http_nodes WHERE id=3"), 1);
        QVERIFY(preferences.readPreferences() == language);
        const auto receipt = store.inspectCommit("old-vless");
        QVERIFY(receipt && receipt->state == CommitState::Committed && receipt->write == before);
        bool httpDecoded = false, vlessDecoded = false;
        QVERIFY(readNodeAuthentication(migrated->nodes[0], [&](auto user, auto password) {
            httpDecoded = user == "fixture" && password == "old-password";
        }));
        QVERIFY(readNodeAuthentication(migrated->nodes[1], [&](auto user, auto password) {
            vlessDecoded = user.empty() && password == uuid;
        }));
        QVERIFY(httpDecoded && vlessDecoded);
        // 协议与选项不能互相覆盖，任何一边不匹配都拒绝。
        QVERIFY(db.run("UPDATE http_nodes SET protocol=2 WHERE id=3"));
        QVERIFY(!store.readCatalog());
        QVERIFY(db.run("UPDATE http_nodes SET protocol=1 WHERE id=3; DELETE FROM vless_options"));
        QVERIFY(!store.readCatalog());
    }

    void orphanedNodeReferencesRollBackMigrationAndRejectReuse_data() {
        QTest::addColumn<bool>("authentication");
        QTest::newRow("http_authentication") << true;
        QTest::newRow("vless_options") << false;
    }

    void orphanedNodeReferencesRollBackMigrationAndRejectReuse() {
        QFETCH(bool, authentication);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("orphan.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        const LocalCatalog original{{2, 2}, {{2, "one.example", 8080, "HTTP"}}, 2};
        QCOMPARE(store.saveCatalog({"old", {1, 1}, {2, 2}}, original), CommitState::Committed);
        SecondConnection db(path);
        QVERIFY(db.prepareVersionThreeFixture());
        // 只在夹具的独立连接中模拟历史损坏，让孤行引用下一次新增使用的 ID。
        QVERIFY(db.run("PRAGMA foreign_keys=OFF"));
        const auto orphan = authentication ? "INSERT INTO http_authentication VALUES(3,x'01')"
                                           : "INSERT INTO vless_options VALUES(3,1,0,0,0,0)";
        const auto repair = authentication ? "DELETE FROM http_authentication WHERE node_id=3"
                                           : "DELETE FROM vless_options WHERE node_id=3";
        auto next = original;
        next.versions.catalogRevision++;
        next.nodes.push_back({3, "two.example", 1080, "SOCKS5"});
        next.nodes.back().passwordProtocol = LocalPasswordProtocol::Socks5;
        const CatalogWrite add{"new", original.versions, next.versions};
        for (const int version : {3, 4}) {
            QVERIFY(db.run(orphan));
            QVERIFY(!store.readCatalog());
            QCOMPARE(store.saveCatalog(add, next), CommitState::NotCommitted);
            QVERIFY(!store.inspectCommit("old"));
            QCOMPARE(db.integer("PRAGMA user_version"), version);
            QCOMPARE(db.integer("SELECT count(*) FROM pragma_table_info('http_nodes') "
                                "WHERE name='protocol'"),
                     version == 4 ? 1 : 0);
            QCOMPARE(db.integer("SELECT count(*) FROM pragma_foreign_key_check"), 1);
            QCOMPARE(db.integer("SELECT count(*) FROM http_nodes"), 1);
            QCOMPARE(db.integer("SELECT selected_node_id FROM catalog_state"), 2);
            QCOMPARE(db.integer("SELECT count(*) FROM catalog_receipts"), 1);
            QVERIFY(db.run(repair));
            QVERIFY(store.readCatalog() == original);
        }
        QCOMPARE(store.saveCatalog(add, next), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == next);
    }

    void anonymousAndAuthenticatedSocks5SurviveReopenWithoutChangingSelection() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("socks5.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalNode anonymous{2, "test.example", 1080, "A"};
        anonymous.passwordProtocol = LocalPasswordProtocol::Socks5;
        const LocalCatalog initial{{2, 2}, {anonymous}, 2};
        QCOMPARE(store.saveCatalog({"anonymous", {1, 1}, {2, 2}}, initial), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == initial);
        LocalNode authenticated{3, "test.example", 1080, "B", true};
        const std::string account = "fixture-account-socks5";
        const std::string password = "fixture-password-socks5";
        const auto http = store.protectAuthentication(authenticated, account, password);
        authenticated.passwordProtocol = LocalPasswordProtocol::Socks5;
        const auto socks5 = store.protectAuthentication(authenticated, account, password);
        QVERIFY(http && socks5);
        QVERIFY(!store.protectAuthentication(authenticated, account, {}));
        QVERIFY(!store.protectAuthentication(authenticated, {}, password));
        const CatalogWrite write{"authenticated", {2, 2}, {3, 2}};
        authenticated.authentication = *http;
        bool called = false;
        auto unexpected = [&](auto, auto) { called = true; };
        QVERIFY(!readNodeAuthentication(authenticated, unexpected));
        QCOMPARE(store.saveCatalog(write, {{3, 2}, {anonymous, authenticated}, 2}),
                 CommitState::NotCommitted);
        QVERIFY(store.readCatalog() == initial);
        authenticated.authentication = *socks5;
        auto wrong = authenticated;
        wrong.passwordProtocol = LocalPasswordProtocol::Http;
        QVERIFY(!readNodeAuthentication(wrong, unexpected));
        QVERIFY(!called);
        const LocalCatalog saved{{3, 2}, {anonymous, authenticated}, 2};
        QCOMPARE(store.saveCatalog(write, saved), CommitState::Committed);
        const auto reopened = SqliteCatalogStore(path).readCatalog();
        QVERIFY(reopened && *reopened == saved);
        bool decoded = false;
        QVERIFY(readNodeAuthentication(reopened->nodes[1], [&](auto user, auto secret) {
            decoded = user == account && secret == password;
        }));
        QVERIFY(decoded);
        QFile file(QString::fromStdWString(path));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        QVERIFY(!bytes.contains(account.c_str()) && !bytes.contains(password.c_str()));
        file.close();
        SecondConnection db(path);
        QCOMPARE(db.integer("SELECT count(*) FROM http_nodes WHERE protocol=2"), 2);
        QCOMPARE(db.integer("SELECT count(*) FROM http_authentication"), 1);
        auto changed = saved;
        changed.versions.catalogRevision++;
        changed.nodes[0].passwordProtocol = LocalPasswordProtocol::Http;
        QCOMPARE(store.saveCatalog({"retag", {3, 2}, {4, 2}}, changed), CommitState::NotCommitted);
        QVERIFY(store.readCatalog() == saved);
    }

    void invalidProtocolsNeverFallBackToHttp() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("invalid-protocol.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        const CatalogWrite create{"socks5", {1, 1}, {2, 2}};
        LocalNode node{2, "test.example", 1080, "A"};
        node.passwordProtocol = static_cast<LocalPasswordProtocol>(99);
        QVERIFY(!store.protectAuthentication(node, "fixture", "password"));
        QCOMPARE(store.saveCatalog(create, {{2, 2}, {node}, 2}), CommitState::NotCommitted);
        node.passwordProtocol = LocalPasswordProtocol::Socks5;
        node.vless.emplace();
        QVERIFY(!store.protectAuthentication(node, {}, "53b43970-17f0-42d2-b377-0e77a910a444"));
        QCOMPARE(store.saveCatalog(create, {{2, 2}, {node}, 2}), CommitState::NotCommitted);
        node.vless.reset();
        QCOMPARE(store.saveCatalog(create, {{2, 2}, {node}, 2}), CommitState::Committed);
        SecondConnection db(path);
        QVERIFY(db.run(
            "PRAGMA ignore_check_constraints=ON; UPDATE http_nodes SET protocol=4294967298"));
        QVERIFY(!store.readCatalog());
        QCOMPARE(db.integer("SELECT protocol=4294967298 FROM http_nodes"), 1);
    }

    void rebindOnlyWithFreshAuthenticationOrRollBackBothTables() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SqliteCatalogStore store(dir.filePath("edit.sqlite").toStdWString());
        QVERIFY(store.readCatalog() == LocalCatalog{});
        LocalNode node{2, "old.example", 8080, "old"};
        auto first = store.protectAuthentication(node, "first", "pw1");
        QVERIFY(first);
        node.authentication = *first;
        LocalCatalog initial{{2, 2}, {node}, 2};
        QCOMPARE(store.saveCatalog({"initial", {1, 1}, {2, 2}}, initial), CommitState::Committed);
        CatalogWrite write{"edit", {2, 2}, {3, 2}};
        node.host = "new.example";
        node.name = "new";
        QCOMPARE(store.saveCatalog(write, {{3, 2}, {node}, 2}), CommitState::NotCommitted);
        node.authentication.clear();
        QCOMPARE(store.saveCatalog(write, {{3, 2}, {node}, 2}), CommitState::NotCommitted);
        QVERIFY(store.readCatalog() == initial);
        auto second = store.protectAuthentication(node, "second", "pw2");
        QVERIFY(second);
        node.authentication = *second;
        LocalCatalog next{{3, 2}, {node}, 2};
        QCOMPARE(store.saveCatalog(write, next), CommitState::Committed);
        QVERIFY(store.readCatalog() == next);
    }

    void migrationOrWriteInterruptionKeepsLastCompleteCatalog() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile marker(directory.filePath("nuclearboat-catalog-fixture"));
        QVERIFY(marker.open(QIODevice::WriteOnly));
        marker.close();
        const auto path = directory.filePath("copy.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        LocalCatalog old{{2, 2}, {{2, "example.test", 80, "旧节点"}}, 2};
        const CatalogWrite receipt{"old", {1, 1}, {2, 2}};
        QCOMPARE(store.saveCatalog(receipt, old), CommitState::Committed);
        {
            SecondConnection file(path);
            QVERIFY(file.prepareVersionThreeFixture());
            QVERIFY(file.run("DROP TABLE vless_options;DROP TABLE http_authentication;PRAGMA "
                             "user_version=1;VACUUM;"));
        }
        auto interrupt = [&](const QString& mode) {
            QProcess probe;
            probe.setWorkingDirectory(directory.path());
            probe.start(QCoreApplication::applicationFilePath(), {"--fixture-interrupt", mode});
            if (!probe.waitForFinished(6000))
                return -1;
            return probe.exitCode();
        };
        for (const auto& mode : {QString("full"), QString("migrate")}) {
            QCOMPARE(interrupt(mode), mode == "full" ? 72 : 71);
            SecondConnection original(path);
            QCOMPARE(original.integer("PRAGMA user_version"), 1);
            QCOMPARE(original.integer(
                         "SELECT count(*) FROM sqlite_master WHERE name='http_authentication'"),
                     0);
            QCOMPARE(original.integer("SELECT selected_node_id FROM catalog_state"), 2);
        }
        QVERIFY(store.readCatalog() == old);
        {
            SecondConnection migrated(path);
            QCOMPARE(migrated.integer("PRAGMA user_version"), 4);
        }
        QCOMPARE(interrupt("write"), 71);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == old);
        const auto observed = store.inspectCommit("old");
        QVERIFY(observed && observed->write == receipt &&
                observed->state == CommitState::Committed);
    }
    void protectedValuesAreBoundToTheirEndpointAndNeverAppearInFiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("protected.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QElapsedTimer clock;
        clock.start();
        QVERIFY(store.readCatalog() == LocalCatalog{});
        auto initializeUs = clock.nsecsElapsed() / 1000;
        const std::string user = "fictional-account-975321";
        const std::string password = "fictional-password-864210";
        LocalNode node{2, "example.test", 8080, "test"};
        auto protectedBytes = store.protectAuthentication(node, user, password);
        QVERIFY(protectedBytes && !protectedBytes->empty());
        const CatalogWrite write{"auth", {1, 1}, {2, 2}};
        node.authentication = {password.begin(), password.end()};
        QCOMPARE(store.saveCatalog(write, {write.proposed, {node}, 2}), CommitState::NotCommitted);
        QVERIFY(store.readCatalog() == LocalCatalog{});
        node.authentication = *protectedBytes;
        LocalCatalog data{write.proposed, {node}, 2};
        clock.restart();
        QCOMPARE(store.saveCatalog(write, data), CommitState::Committed);
        auto writeUs = clock.nsecsElapsed() / 1000;
        clock.restart();
        const auto reopened = SqliteCatalogStore(path).readCatalog();
        auto reopenUs = clock.nsecsElapsed() / 1000;
        QVERIFY(reopened && *reopened == data);
        bool same = false;
        QVERIFY(readNodeAuthentication(reopened->nodes[0], [&](auto first, auto second) {
            same = first == user && second == password;
        }));
        QVERIFY(same);
        auto other = node;
        ++other.port;
        QVERIFY(!readNodeAuthentication(other, [](auto, auto) {}));
        other = node;
        ++other.id;
        QVERIFY(!readNodeAuthentication(other, [](auto, auto) {}));
        other = node;
        other.authentication[0] ^= 1;
        QVERIFY(!readNodeAuthentication(other, [](auto, auto) {}));
        auto audit = [&]() {
            for (const auto& entry : QDir(dir.path()).entryList(QDir::Files)) {
                QFile file(dir.filePath(entry));
                QVERIFY(file.open(QIODevice::ReadOnly));
                const auto bytes = file.readAll();
                QVERIFY(!bytes.contains(user.c_str()) && !bytes.contains(password.c_str()));
            }
        };
        audit();
        clock.restart();
        QVERIFY(store.readCatalog() == reopened);
        const auto readUs = clock.nsecsElapsed() / 1000;
        {
            SecondConnection locked(path);
            QVERIFY(locked.run("BEGIN IMMEDIATE;DELETE FROM http_nodes;"));
            QVERIFY(QFile::exists(dir.filePath("protected.sqlite-journal")));
            audit();
            clock.restart();
            QCOMPARE(store.saveCatalog({"blocked", {2, 2}, {3, 3}}, {{3, 3}, {}, {}}),
                     CommitState::NotCommitted);
            qInfo() << "us create/reopen/read/write/busy" << initializeUs << reopenUs << readUs
                    << writeUs << clock.nsecsElapsed() / 1000;
            QVERIFY(locked.run("ROLLBACK"));
        }
        QVERIFY(store.readCatalog() == reopened);
        QCOMPARE(store.saveCatalog({"clear", {2, 2}, {3, 3}}, {{3, 3}, {}, {}}),
                 CommitState::Committed);
        SecondConnection check(path);
        QCOMPARE(check.integer("SELECT count(*) FROM http_authentication"), 0);
    }

    void rejectsCredentialShapedInputBeforeBindingPlainText() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto filename = directory.filePath("no-secret.sqlite");
        SqliteCatalogStore store(filename.toStdWString());
        QVERIFY(store.readCatalog());
        const CatalogWrite write{"credential-test", {1, 1}, {2, 2}};
        LocalCatalog candidate{{2, 2}, {{2, "user:private-marker@host", 80, "A"}}, 2};
        QCOMPARE(store.saveCatalog(write, candidate), CommitState::NotCommitted);
        candidate.nodes[0].host = "example.test";
        candidate.nodes[0].name = "https://host/private-marker";
        QCOMPARE(store.saveCatalog(write, candidate), CommitState::NotCommitted);
        QVERIFY(store.readCatalog() == LocalCatalog{});
        QFile file(filename);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(!file.readAll().contains("private-marker"));
    }

    void commitSurvivesReopenAndConflictingReplayCannotReplaceIt() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("目录.sqlite").toStdWString();
        const CatalogWrite write{"test-id", {1, 1}, {2, 2}};
        LocalCatalog proposed{{2, 2}, {{2, "example.test", 80, "备注"}}, 2};
        SqliteCatalogStore store(path);
        QVERIFY(!std::filesystem::exists(path));
        QVERIFY(store.readCatalog() == LocalCatalog{});
        QCOMPARE(store.saveCatalog(write, proposed), CommitState::Committed);
        SqliteCatalogStore reopened(path);
        QVERIFY(reopened.readCatalog() == proposed);
        const auto receipt = reopened.inspectCommit(write.changeId);
        QVERIFY(receipt && receipt->state == CommitState::Committed && receipt->write == write);
        QCOMPARE(reopened.saveCatalog(write, proposed), CommitState::Committed);
        auto changed = proposed;
        changed.nodes[0].port = 81;
        QCOMPARE(reopened.saveCatalog(write, changed), CommitState::NotCommitted);
        changed.versions = {3, 2};
        changed.nodes[0].favorite = true;
        QCOMPARE(reopened.saveCatalog({"old-catalog", {1, 2}, {3, 2}}, changed),
                 CommitState::NotCommitted);
        QCOMPARE(reopened.saveCatalog({"old-runtime", {2, 1}, {3, 2}}, changed),
                 CommitState::NotCommitted);
        QVERIFY(reopened.readCatalog() == proposed);
    }

    void busyCommitEndsWriterBeforeFreshReceiptCheck() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("busy.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        SecondConnection reader(path);
        QVERIFY(reader.run("PRAGMA journal_mode=DELETE; BEGIN; SELECT * FROM catalog_state;"));
        const CatalogWrite write{"busy", {1, 1}, {2, 2}};
        const LocalCatalog proposed{{2, 2}, {{2, "example.test", 80, "test"}}, 2};
        QCOMPARE(store.saveCatalog(write, proposed), CommitState::Unknown);
        const auto receipt = store.inspectCommit("busy");
        QVERIFY(receipt && receipt->write == write && receipt->state == CommitState::NotCommitted);
        QVERIFY(reader.run("ROLLBACK"));
        QVERIFY(SqliteCatalogStore(path).readCatalog() == LocalCatalog{});
        QCOMPARE(store.saveCatalog({"next", {1, 1}, {2, 2}}, proposed), CommitState::Committed);
        QVERIFY(SqliteCatalogStore(path).readCatalog() == proposed);
    }

    void rejectsUnknownVersionAndDamagedDatabaseWithoutRebuilding() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("version.sqlite").toStdWString();
        SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog());
        {
            SecondConnection writer(path);
            QVERIFY(writer.run("PRAGMA user_version=99"));
        }
        QVERIFY(!store.readCatalog());
        QFile file(directory.filePath("damaged.sqlite"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("damaged"), 7);
        file.close();
        QVERIFY(!SqliteCatalogStore(file.fileName().toStdWString()).readCatalog());
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("damaged"));
    }

    void missingReceiptRequiresFreshReadAndSettledWriter() {
        CommitObservation fact{"c", {1, 1}, {2, 1}, CatalogVersions{1, 1}};
        auto inspect = [&] { return LocalCommitInspection(fact).inspectCommit("c")->state; };
        QCOMPARE(inspect(), CommitState::Unknown);
        fact.freshSnapshot = true;
        QCOMPARE(inspect(), CommitState::Unknown);
        fact.writerSettled = true;
        QCOMPARE(inspect(), CommitState::NotCommitted);
        fact.receiptPresent = true;
        QCOMPARE(inspect(), CommitState::Unknown);
        fact.observedVersions = fact.proposed;
        QCOMPARE(inspect(), CommitState::Committed);
        QVERIFY(!LocalCommitInspection(fact).inspectCommit("wrong"));
    }
};

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    auto args = application.arguments();
    if (args.size() == 3 && args[1] == "--fixture-interrupt")
        return interruptedChild(args[2]);
    LocalStorageTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "local-storage.unit-tests.moc"
