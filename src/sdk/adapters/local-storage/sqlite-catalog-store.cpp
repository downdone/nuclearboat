// M22 · 单线程、短事务保存离线目录与独立偏好。共用私有 SQLite 实现，不共用版本。
// 验证　tests/sdk/adapters/local-storage/local-storage.unit-tests.cpp、B07
#include "sqlite-catalog-store.hpp"
#include "node-authentication.hpp"
#include "sqlite-database-private.hpp"
#include "sqlite-preference-store.hpp"
#include "subscription-source.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <ranges>
#include <string>
#include <utility>

namespace nuclearboat::sdk::adapters {
namespace {

using namespace application;
using namespace sqlite_detail;

void initialize(sqlite3* db) {
    // 仅全新空文件可建表。已有空文件也可能是损坏的用户数据库。
    require(scalar(db, "PRAGMA application_id") == 0 && scalar(db, "PRAGMA user_version") == 0 &&
            scalar(db, "SELECT count(*) FROM sqlite_master") == 0);
    execute(db, R"sql(
        CREATE TABLE catalog_state (
            singleton INTEGER PRIMARY KEY CHECK(singleton=1),
            catalog_revision INTEGER NOT NULL,
            runtime_revision INTEGER NOT NULL,
            selected_node_id INTEGER
        );
        INSERT INTO catalog_state VALUES(1,1,1,NULL);
        CREATE TABLE http_nodes (
            id INTEGER PRIMARY KEY, host TEXT NOT NULL, port INTEGER NOT NULL,
            name TEXT NOT NULL, favorite INTEGER NOT NULL
        );
        CREATE TABLE catalog_receipts (
            change_id TEXT PRIMARY KEY NOT NULL, previous_catalog INTEGER NOT NULL,
            previous_runtime INTEGER NOT NULL, catalog_revision INTEGER NOT NULL,
            runtime_revision INTEGER NOT NULL
        );
        PRAGMA application_id=1312967985;
        PRAGMA user_version=1;
    )sql");
}

void upgradeAuthentication(sqlite3* db) {
    // 只接受本应用的 v1 结构。DDL、版本更新和原目录读取核对在同一事务中完成。
    require(scalar(db, "SELECT count(*) FROM sqlite_master WHERE type='table' AND name IN "
                       "('catalog_state','http_nodes','catalog_receipts')") == 3);
    Statement receipts(
        db, "SELECT change_id,previous_catalog,previous_runtime,catalog_revision,runtime_revision "
            "FROM catalog_receipts LIMIT 0");
    require(!receipts.next());
    execute(db, R"sql(
        CREATE TABLE http_authentication (
            node_id INTEGER PRIMARY KEY REFERENCES http_nodes(id) ON DELETE CASCADE,
            protected_value BLOB NOT NULL CHECK(typeof(protected_value)='blob' AND length(protected_value) BETWEEN 1 AND 4096)
        );
        PRAGMA user_version=2;
    )sql");
}

enum class Operation {
    CreateCatalog,
    ReadCatalog,
    WriteCatalog,
    ReadPreferences,
    WritePreferences
};

Access catalogAccess(Operation operation) noexcept {
    if (operation == Operation::CreateCatalog)
        return Access::Create;
    if (operation == Operation::WriteCatalog || operation == Operation::WritePreferences)
        return Access::Write;
    return Access::Read;
}

class Transaction final {
public:
    Transaction(const std::filesystem::path& path, Operation operation)
        : transaction_(path, catalogAccess(operation)) {
        auto* handle = db();
        if (operation == Operation::CreateCatalog) {
            initialize(handle);
        }
        require(scalar(handle, "PRAGMA foreign_keys") == 1 &&
                scalar(handle, "PRAGMA application_id") == 1312967985);
        // 目录迁移必须由目录端口先完成完整回读。偏好不能独自提交迁移。
        if (operation == Operation::ReadPreferences || operation == Operation::WritePreferences) {
            const auto version = scalar(handle, "PRAGMA user_version");
            require(version >= 4 && version <= 17);
            return;
        }
        if (scalar(handle, "PRAGMA user_version") == 1)
            upgradeAuthentication(handle);
        if (scalar(handle, "PRAGMA user_version") == 2) {
            // 新表与版本在同一事务，原有节点保持 HTTP。旧客户端不能误认 VLESS 为 HTTP。
            execute(handle, R"sql(
              CREATE TABLE vless_options(
                node_id INTEGER PRIMARY KEY REFERENCES http_nodes(id) ON DELETE CASCADE,
                tls INTEGER NOT NULL, vision INTEGER NOT NULL, multiplex INTEGER NOT NULL,
                tcp_fast_open INTEGER NOT NULL,xudp INTEGER NOT NULL
              );
              PRAGMA user_version=3;
            )sql");
        }
        if (scalar(handle, "PRAGMA user_version") == 3) {
            // v3 的主表也保存 VLESS。仅迁移时按选项识别旧类型，不重写认证、选择与版本。
            execute(handle, R"sql(
              ALTER TABLE http_nodes ADD COLUMN protocol INTEGER NOT NULL DEFAULT 0
                  CHECK(protocol IN (0,1,2));
              UPDATE http_nodes SET protocol=1 WHERE id IN (SELECT node_id FROM vless_options);
              PRAGMA user_version=4;
            )sql");
        }
        const auto version = scalar(handle, "PRAGMA user_version");
        require(version >= 4 && version <= 17);
    }

    sqlite3* db() const noexcept { return transaction_.db(); }
    bool commit() { return transaction_.commit(); }

private:
    DatabaseTransaction transaction_;
};

// D12.1 仅允许追加，内置 default.conf 不写数据库。v6 可在没有自建配置时先保存订阅。
void readProfiles(sqlite3* db, LocalCatalog& data) {
    const auto version = scalar(db, "PRAGMA user_version");
    if (version == 4) {
        require(!scalar(db, "SELECT count(*) FROM sqlite_master WHERE name='routing_profiles' "
                            "COLLATE NOCASE"));
        return;
    }
    require(
        scalar(
            db,
            "SELECT count(*) FROM sqlite_master WHERE name='routing_profiles' AND type='table'") ==
        1);
    require(!scalar(
        db,
        "SELECT count(*) FROM sqlite_master WHERE tbl_name='routing_profiles' AND type='trigger'"));
    Statement rows(db, "SELECT id,name,rules,updated_at_utc FROM routing_profiles ORDER BY id");
    std::uint64_t prior = 1;
    while (rows.next()) {
        const auto id = rows.number(0);
        const auto time = rows.number(3);
        require(id > prior && id <= data.versions.catalogRevision && time &&
                time <= maxProfileUpdatedAtUtc && data.profiles.size() < maxLocalProfiles);
        data.profiles.push_back({id, rows.text(1, 128), rows.text(2, 32768), time});
        prior = id;
    }
    require(version >= 6 || !data.profiles.empty());
}

void createProfiles(sqlite3* db) {
    execute(db, R"sql(
        CREATE TABLE routing_profiles(
            id INTEGER PRIMARY KEY CHECK(id>1),
            name TEXT NOT NULL COLLATE NOCASE UNIQUE,
            rules TEXT NOT NULL,
            updated_at_utc INTEGER NOT NULL CHECK(updated_at_utc>0)
        );
    )sql");
}

void appendProfile(sqlite3* db, const LocalCatalog& previous, const LocalCatalog& next) {
    require(next.nodes == previous.nodes && next.selected == previous.selected &&
            next.subscriptions == previous.subscriptions &&
            next.profiles.size() <= maxLocalProfiles &&
            next.profiles.size() == previous.profiles.size() + 1 &&
            std::equal(previous.profiles.begin(), previous.profiles.end(), next.profiles.begin()));
    const auto& item = next.profiles.back();
    require(item.id == next.versions.catalogRevision && item.updatedAtUtc &&
            item.updatedAtUtc <= maxProfileUpdatedAtUtc && !item.name.empty() &&
            !item.rules.empty());
    if (scalar(db, "PRAGMA user_version") == 4) {
        createProfiles(db);
        execute(db, "PRAGMA user_version=5");
    }
    Statement insert(db,
                     "INSERT INTO routing_profiles(id,name,rules,updated_at_utc) VALUES(?,?,?,?)");
    insert.bind(1, item.id);
    insert.bind(2, item.name, 128);
    insert.bind(3, item.rules, 32768);
    insert.bind(4, item.updatedAtUtc);
    require(!insert.next());
}

// 只在写入订阅或升级节点结构时建表。v4 先建空配置表，v5 必须保留原表和全部行。
void createSubscriptions(sqlite3* db) {
    if (scalar(db, "PRAGMA user_version") == 4)
        createProfiles(db);
    execute(db, R"sql(
        CREATE TABLE subscriptions(
            id INTEGER PRIMARY KEY CHECK(id>1),
            name TEXT NOT NULL COLLATE NOCASE UNIQUE,
            updated_at_utc INTEGER NOT NULL CHECK(updated_at_utc>0),
            protected_source BLOB NOT NULL CHECK(typeof(protected_source)='blob'
                                                AND length(protected_source) BETWEEN 1 AND 8192)
        );
        ALTER TABLE http_nodes ADD COLUMN subscription_id INTEGER
            REFERENCES subscriptions(id) CHECK(subscription_id>1);
        PRAGMA user_version=6;
    )sql");
}

unsigned requiredNodeVersion(const LocalNode& node) {
    if (node.passwordTcpFastOpen)
        return 10;
    if (!node.certificateName.empty())
        return 9;
    if (node.passwordProtocol == LocalPasswordProtocol::TrojanTls)
        return 8;
    if (node.passwordProtocol == LocalPasswordProtocol::ShadowsocksAes128Gcm)
        return 7;
    return 4;
}

void ensureNodeSchema(sqlite3* db, unsigned target) {
    if (target == 4)
        return;
    const auto version = scalar(db, "PRAGMA user_version");
    if (version >= target)
        return;
    if (version < 6)
        createSubscriptions(db);
    // 旧协议列有内联 CHECK。保留主表、节点 ID 和所有父子外键，只替换这一列。
    // 复制旧协议时不允许额外触发器写入其他表。整个过程与新增节点、认证和回执同一事务。
    require(!scalar(db, "SELECT count(*) FROM sqlite_master WHERE tbl_name='http_nodes' "
                        "COLLATE NOCASE AND type='trigger'"));
    // 从旧库直接指定 VLESS 证书域名时也要先允许全部 v8 协议。每次迁移最多换列一次。
    if (version < 8) {
        execute(db, "ALTER TABLE http_nodes RENAME COLUMN protocol TO previous_protocol");
        execute(db, target >= 8 ? "ALTER TABLE http_nodes ADD COLUMN protocol INTEGER NOT NULL "
                                  "DEFAULT 0 CHECK(protocol IN (0,1,2,3,4))"
                                : "ALTER TABLE http_nodes ADD COLUMN protocol INTEGER NOT NULL "
                                  "DEFAULT 0 CHECK(protocol IN (0,1,2,3))");
        execute(db, "UPDATE http_nodes SET protocol=previous_protocol;"
                    "ALTER TABLE http_nodes DROP COLUMN previous_protocol;");
    }
    // 可从 v4 直接开启 TFO。已有的证书身份列及其绑定一律保留。
    if (version < 9 && target >= 9) {
        execute(db, "ALTER TABLE http_nodes ADD COLUMN certificate_name TEXT CHECK("
                    "certificate_name IS NULL OR (subscription_id IS NULL AND protocol IN (1,4) "
                    "AND typeof(certificate_name)='text' AND length(certificate_name) BETWEEN 3 "
                    "AND 253));");
    }
    if (target == 10) {
        execute(db, "ALTER TABLE http_nodes ADD COLUMN password_tcp_fast_open INTEGER NOT NULL "
                    "DEFAULT 0 CHECK(password_tcp_fast_open IN (0,1) AND "
                    "(protocol<>1 OR password_tcp_fast_open=0));"
                    "PRAGMA user_version=10;");
    } else if (target == 9) {
        execute(db, "PRAGMA user_version=9");
    } else {
        execute(db, target == 8 ? "PRAGMA user_version=8" : "PRAGMA user_version=7");
    }
}

bool hasSubscriptionSchema(sqlite3* db) {
    const auto objects = scalar(db, "SELECT count(*) FROM sqlite_master WHERE "
                                    "name='subscriptions' COLLATE NOCASE");
    const auto columns = scalar(db, "SELECT count(*) FROM pragma_table_info('http_nodes') WHERE "
                                    "name='subscription_id' COLLATE NOCASE");
    if (scalar(db, "PRAGMA user_version") < 6) {
        // 即使没有订阅行，也不能让旧模式忽略高版本遗留的空表或节点归属。
        require(objects == 0 && columns == 0);
        return false;
    }
    require(objects == 1 && columns == 1 &&
            scalar(db, "SELECT count(*) FROM sqlite_master WHERE name='subscriptions' AND "
                       "type='table'") == 1 &&
            !scalar(db, "SELECT count(*) FROM sqlite_master WHERE tbl_name='subscriptions' "
                        "COLLATE NOCASE AND type='trigger'") &&
            scalar(db, "SELECT count(*) FROM pragma_foreign_key_list('http_nodes') WHERE "
                       "[from]='subscription_id' AND [table]='subscriptions' AND [to]='id'") == 1);
    return true;
}

// 订阅名称会进入明文列。即使绕过输入端，也不能把来源或 VLESS 身份保存为名称。
bool containsSubscriptionIdentity(std::string_view name) {
    constexpr std::string_view hex = "0123456789abcdefABCDEF";
    while (name.size() >= 36) {
        const auto id = name.substr(0, 36);
        if (id[8] == '-' && id[13] == '-' && id[18] == '-' && id[23] == '-' &&
            id.substr(0, 8).find_first_not_of(hex) == id.npos &&
            id.substr(9, 4).find_first_not_of(hex) == id.npos &&
            id.substr(14, 4).find_first_not_of(hex) == id.npos &&
            id.substr(19, 4).find_first_not_of(hex) == id.npos &&
            id.substr(24).find_first_not_of(hex) == id.npos &&
            id.find_first_not_of("0-") != id.npos)
            return true;
        name.remove_prefix(1);
    }
    return false;
}

bool validSubscriptionLabel(std::string_view name) {
    if (name.empty() || name.size() > 128 || name.find_first_of("@:?=\\<>") != name.npos ||
        name.starts_with("//") || containsSubscriptionIdentity(name))
        return false;
    const auto matches = [](std::string_view value, std::string_view lower) {
        return std::ranges::equal(value, lower, [](char a, char b) {
            return (a >= 'A' && a <= 'Z' ? a + ('a' - 'A') : a) == b;
        });
    };
    if (matches(name, "local") || matches(name, "local nodes") || name == "本地" ||
        name == "本地节点" || name == "本地组" || matches(name.substr(0, 7), "bearer "))
        return false;
    // M16 已修剪名称。存储拒绝未规范化的输入，避免第二次修剪改变重名判定。
    std::array<wchar_t, 128> characters{};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(),
                                          static_cast<int>(name.size()), characters.data(),
                                          static_cast<int>(characters.size()));
    const auto space = [](wchar_t c) {
        return c == 0x20 || c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
               c == 0x202f || c == 0x205f || c == 0x3000;
    };
    if (!count || space(characters[0]) || space(characters[count - 1]))
        return false;
    for (int i = 0; i < count; ++i) {
        const auto c = characters[i];
        if (c < 0x20 || (c >= 0x7f && c <= 0x9f) || (c >= 0x200b && c <= 0x200f) ||
            (c >= 0x2028 && c <= 0x202e) || (c >= 0x2060 && c <= 0x206f) || c == 0xfeff)
            return false;
    }
    return true;
}

void readSubscriptions(sqlite3* db, LocalCatalog& data) {
    Statement rows(db, "SELECT id,name,updated_at_utc,protected_source FROM subscriptions "
                       "ORDER BY id");
    std::uint64_t previous = 1;
    while (rows.next()) {
        const auto id = rows.number(0);
        const auto time = rows.number(2);
        require(id > previous && id <= data.versions.catalogRevision && time &&
                time <= maxProfileUpdatedAtUtc && data.subscriptions.size() < data.nodes.size());
        // 外键只覆盖缺组的节点。反向也要拒绝无节点的组，不能等追加时补齐。
        require(std::ranges::any_of(
            data.nodes, [id](const LocalNode& node) { return node.subscriptionId == id; }));
        auto& item = data.subscriptions.emplace_back(LocalSubscription{
            id, rows.text(1, 128), time, rows.protectedBytes(3, maxProtectedSourceBytes)});
        require(validSubscriptionLabel(item.name) &&
                readSubscriptionSource(item, [](auto, auto, auto, auto) {}));
        previous = id;
    }
}

void requireNewSubscriptionName(sqlite3* db, const LocalSubscription& item) {
    // 旧库允许这两种格式字符，只在新建、改名时收紧。原名只改大小写仍被拒绝。
    require(item.name.find("\u00ad") == item.name.npos &&
            item.name.find("\u061c") == item.name.npos);
    // 旧名称去掉格式字符后可能露出首尾空格。只在查重时修剪，不改库中旧值，
    // 并允许当前组主动去掉隐藏字符。其他组不能借此占用相同的可见名称。
    constexpr std::string_view spaces = " \u00a0\u1680\u2000\u2001\u2002\u2003\u2004\u2005"
                                        "\u2006\u2007\u2008\u2009\u200a\u202f\u205f\u3000";
    Statement duplicate(db, "SELECT 1 FROM subscriptions WHERE name=?1 COLLATE NOCASE OR "
                            "(id<>?2 AND trim(replace(replace(name,char(0x00ad),''),"
                            "char(0x061c),''),?3)=?1 COLLATE NOCASE)");
    duplicate.bind(1, item.name, 128);
    duplicate.bind(2, item.id);
    duplicate.bind(3, spaces);
    require(!duplicate.next());
}

void appendSubscription(sqlite3* db, const LocalCatalog& previous, const LocalCatalog& next) {
    require(next.subscriptions.size() == previous.subscriptions.size() + 1 &&
            std::equal(previous.subscriptions.begin(), previous.subscriptions.end(),
                       next.subscriptions.begin()) &&
            next.nodes.size() > previous.nodes.size() &&
            std::equal(previous.nodes.begin(), previous.nodes.end(), next.nodes.begin()) &&
            next.selected == (previous.nodes.empty() ? std::optional{next.nodes.front().id}
                                                     : previous.selected));
    const auto& item = next.subscriptions.back();
    require(item.id == next.versions.catalogRevision && item.updatedAtUtc &&
            item.updatedAtUtc <= maxProfileUpdatedAtUtc && validSubscriptionLabel(item.name) &&
            readSubscriptionSource(item, [](auto, auto, auto, auto) {}));
    if (scalar(db, "PRAGMA user_version") < 6)
        createSubscriptions(db);
    requireNewSubscriptionName(db, item);
    Statement insert(db, "INSERT INTO subscriptions(id,name,updated_at_utc,protected_source) "
                         "VALUES(?,?,?,?)");
    insert.bind(1, item.id);
    insert.bind(2, item.name, 128);
    insert.bind(3, item.updatedAtUtc);
    insert.bindProtected(4, item.protectedSource, maxProtectedSourceBytes);
    require(!insert.next());
}

void renameSubscription(sqlite3* db, const LocalCatalog& previous, const LocalCatalog& next) {
    require(next.nodes == previous.nodes && next.selected == previous.selected &&
            next.profiles == previous.profiles &&
            next.versions.runtimeRevision == previous.versions.runtimeRevision &&
            next.subscriptions.size() == previous.subscriptions.size());
    const LocalSubscription* renamed = nullptr;
    for (std::size_t i = 0; i < next.subscriptions.size(); ++i) {
        const auto& old = previous.subscriptions[i];
        const auto& item = next.subscriptions[i];
        if (old == item)
            continue;
        require(!renamed && item.id == old.id && item.id > 1 &&
                item.updatedAtUtc == old.updatedAtUtc &&
                item.protectedSource == old.protectedSource && validSubscriptionLabel(item.name));
        renamed = &item;
    }
    require(renamed);
    requireNewSubscriptionName(db, *renamed);
    Statement update(db, "UPDATE subscriptions SET name=? WHERE id=?");
    update.bind(1, renamed->name, 128);
    update.bind(2, renamed->id);
    require(!update.next());
}

bool knownProfile(const LocalCatalog& catalog, std::uint64_t id) {
    return id == 1 || std::ranges::find(catalog.profiles, id, &LocalRoutingProfile::id) !=
                          catalog.profiles.end();
}

LocalCatalog readState(sqlite3* db) {
    // LEFT JOIN 无法发现没有父节点的旧认证和 VLESS 选项。先在本事务内拒绝孤行，
    // 防止迁移后新节点恰好复用同一 ID，写入时把旧引用变成合法引用。
    Statement references(db, "PRAGMA foreign_key_check");
    require(!references.next());
    Statement state(db, "SELECT catalog_revision,runtime_revision,selected_node_id "
                        "FROM catalog_state WHERE singleton=1");
    require(state.next());
    LocalCatalog data;
    data.versions = {state.number(0), state.number(1)};
    require(data.versions.catalogRevision && data.versions.runtimeRevision);
    if (!state.isNull(2)) {
        data.selected = state.number(2);
    }
    require(!state.next());

    const bool subscriptions = hasSubscriptionSchema(db);
    const auto version = scalar(db, "PRAGMA user_version");
    // 旧库未曾启用自建配置，继续使用内置规则。缺失或多出的引用列不能按默认值掩盖。
    require(scalar(db, "SELECT count(*) FROM pragma_table_info('catalog_state') WHERE "
                       "name='active_profile_id' COLLATE NOCASE") == (version >= 11 ? 1u : 0u));
    if (version >= 11)
        data.activeProfileId = scalar(db, "SELECT active_profile_id FROM catalog_state WHERE singleton=1");
    require(scalar(db, "SELECT count(*) FROM pragma_table_info('catalog_state') WHERE "
                       "name='default_profile_id' COLLATE NOCASE") == (version >= 12 ? 1u : 0u));
    if (version >= 12)
        data.defaultProfileId = scalar(db, "SELECT default_profile_id FROM catalog_state WHERE singleton=1");
    require(scalar(db, "SELECT count(*) FROM pragma_table_info('catalog_state') WHERE "
                       "name='route_mode' COLLATE NOCASE") == (version >= 13 ? 1u : 0u));
    if (version >= 13) {
        const auto mode = scalar(db, "SELECT route_mode FROM catalog_state WHERE singleton=1");
        require(mode <= (version >= 14 ? 2u : 1u));
        data.routeMode = mode == 2 ? ControlMode::Direct :
                         mode == 1 ? ControlMode::Global : ControlMode::Rule;
    }
    require(scalar(db,
                   "SELECT count(*) FROM pragma_table_info('catalog_state') WHERE "
                   "name='highest_removed_node_id' COLLATE NOCASE") == (version >= 15 ? 1u : 0u));
    if (version >= 15) {
        data.highestRemovedNodeId =
            scalar(db, "SELECT highest_removed_node_id FROM catalog_state WHERE singleton=1");
        require((data.highestRemovedNodeId > 1 || (version >= 16 && !data.highestRemovedNodeId)) &&
                data.highestRemovedNodeId <= maxIssuedNodeId(data.versions.catalogRevision - 1));
    }
    require(
        scalar(
            db,
            "SELECT count(*) FROM pragma_table_info('catalog_state') WHERE "
            "lower(name) IN ('selected_scene','home_mode','office_mode','public_network_mode')") ==
        (version >= 16 ? 4u : 0u));
    if (version >= 16) {
        Statement scenes(db, "SELECT selected_scene,home_mode,office_mode,public_network_mode "
                             "FROM catalog_state WHERE singleton=1");
        require(scenes.next());
        if (!scenes.isNull(0)) {
            const auto index = scenes.number(0);
            require(index < data.sceneModes.size());
            data.selectedScene = static_cast<std::size_t>(index);
        }
        for (std::size_t i = 0; i < data.sceneModes.size(); ++i) {
            const auto mode = scenes.number(static_cast<int>(i + 1));
            require(mode <= 2);
            data.sceneModes[i] = static_cast<ControlMode>(mode);
        }
        require(!scenes.next() && validRouteState(data));
    }
    // 旧模式不得忽略高版本遗留的身份列，避免静默改回连接地址校验。
    const bool certificates = version >= 9;
    require(scalar(db, "SELECT count(*) FROM pragma_table_info('http_nodes') WHERE "
                       "name='certificate_name' COLLATE NOCASE") == (certificates ? 1u : 0u));
    const bool passwordTransport = version >= 10;
    require(scalar(db, "SELECT count(*) FROM pragma_table_info('http_nodes') WHERE "
                       "name='password_tcp_fast_open' COLLATE NOCASE") ==
            (passwordTransport ? 1u : 0u));
    // 删除最后一组后，后加的手动节点仍保留批量分配后的原 ID。
    const bool batchIds = data.highestRemovedNodeId ||
                          (subscriptions && scalar(db, "SELECT EXISTS(SELECT 1 FROM subscriptions)"));
    std::string sql = "SELECT n.id,n.host,n.port,n.name,n.favorite,a.protected_value,"
                      "v.tls,v.vision,v.multiplex,v.tcp_fast_open,v.xudp,n.protocol,v.node_id";
    if (subscriptions)
        sql += ",n.subscription_id";
    if (certificates)
        sql += ",n.certificate_name";
    if (passwordTransport)
        sql += ",n.password_tcp_fast_open";
    sql += " FROM http_nodes n LEFT JOIN http_authentication a ON a.node_id=n.id "
           "LEFT JOIN vless_options v ON v.node_id=n.id ORDER BY n.id";
    Statement rows(db, sql.c_str());
    bool selectedFound = false;
    while (rows.next()) {
        const auto id = rows.number(0);
        const auto port = rows.number(2);
        const auto favorite = rows.number(4);
        // 订阅刷新会移除旧成员，不能再由当前行号倒推历史分配上限。
        const auto maxId = batchIds ? maxIssuedNodeId(data.versions.catalogRevision)
                                     : data.versions.catalogRevision;
        require(data.nodes.size() < maxLocalNodes && id && id <= maxId &&
                (data.nodes.empty() || id > data.nodes.back().id) && port >= 1 && port <= 65535 &&
                favorite <= 1);
        data.nodes.push_back({id, rows.text(1, 253), static_cast<int>(port), rows.text(3, 128),
                              favorite == 1, rows.protectedBytes(5, maxProtectedBytes)});
        auto& node = data.nodes.back();
        if (subscriptions && !rows.isNull(13)) {
            node.subscriptionId = rows.number(13);
            require(node.subscriptionId > 1 && node.subscriptionId <= id);
        }
        if (certificates && !rows.isNull(14))
            node.certificateName = rows.text(14, 253);
        if (passwordTransport) {
            const auto requested = rows.number(15);
            require(requested <= 1);
            node.passwordTcpFastOpen = requested == 1;
        }
        const auto protocol = rows.number(11);
        if (protocol == static_cast<std::uint64_t>(StoredNodeProtocol::Socks5))
            node.passwordProtocol = LocalPasswordProtocol::Socks5;
        if (protocol == static_cast<std::uint64_t>(StoredNodeProtocol::ShadowsocksAes128Gcm)) {
            require(version >= 7 && !node.subscriptionId && !node.authentication.empty());
            node.passwordProtocol = LocalPasswordProtocol::ShadowsocksAes128Gcm;
        }
        if (protocol == static_cast<std::uint64_t>(StoredNodeProtocol::TrojanTls)) {
            require(version >= 8 && !node.subscriptionId && !node.authentication.empty());
            node.passwordProtocol = LocalPasswordProtocol::TrojanTls;
        }
        if (!rows.isNull(12)) {
            auto flag = [&](int column) {
                auto value = rows.number(column);
                require(value <= 1);
                return value == 1;
            };
            LocalVlessOptions options{flag(6), flag(7), flag(8), flag(9), flag(10)};
            require(!options.vision || (options.tls && !options.multiplex));
            node.vless = options;
            require(!node.authentication.empty());
        }
        // 保留原始 64 位值比较。未知协议、缺少 VLESS 选项或跨协议混用都拒绝打开。
        const auto decoded = storedNodeProtocol(node);
        require(decoded && static_cast<std::uint64_t>(*decoded) == protocol);
        selectedFound |= id == data.selected;
    }
    require(data.selected ? selectedFound : data.nodes.empty() || data.highestRemovedNodeId);
    readProfiles(db, data);
    require(knownProfile(data, data.activeProfileId) && knownProfile(data, data.defaultProfileId));
    if (subscriptions)
        readSubscriptions(db, data);
    require(scalar(db, "SELECT count(*) FROM pragma_table_info('catalog_state') WHERE "
                       "lower(name) IN ('fallback_enabled','fallback_group_id')") ==
            (version >= 17 ? 2u : 0u));
    if (version >= 17) {
        Statement policy(db, "SELECT fallback_enabled,fallback_group_id "
                             "FROM catalog_state WHERE singleton=1");
        require(policy.next());
        const auto enabled = policy.number(0);
        require(enabled <= 1);
        data.fallbackEnabled = enabled == 1;
        if (!policy.isNull(1))
            data.fallbackGroupId = policy.number(1);
        // 当前组取决于实存的选择，指定组也须仍有成员。损坏数据不能放宽为当前组。
        require(!policy.next() && validFallbackScope(data));
    }
    return data;
}

std::optional<CatalogWrite> readReceipt(sqlite3* db, std::string_view id) {
    Statement receipt(db, "SELECT previous_catalog,previous_runtime,catalog_revision,"
                          "runtime_revision FROM catalog_receipts WHERE change_id=?");
    receipt.bind(1, id);
    if (!receipt.next()) {
        return {};
    }
    CatalogWrite write{std::string(id),
                       {receipt.number(0), receipt.number(1)},
                       {receipt.number(2), receipt.number(3)}};
    require(!receipt.next());
    return write;
}

// 两个受保护来源只在解包回调的有效期内比较，不能把地址或筛选条件送给 SQLite。
bool validReplacement(const LocalSubscription& old, const LocalSubscription& next) {
    bool valid{};
    return readSubscriptionSource(old, [&](auto url, auto agent, auto filter, auto limit) {
               const auto opened = readSubscriptionSource(next, [&](auto address, auto ua,
                                                                     auto match, auto cap) {
                   valid = address != url && ua == agent && match == filter && cap == limit;
               });
               valid = opened && valid;
           }) && valid;
}

// 只在同一个条件事务内替换目标组。其余行以 ID 和完整内容核对，不能按下标猜测归属。
std::uint64_t beginSubscriptionRefresh(sqlite3* db, const LocalCatalog& previous,
                                       const LocalCatalog& next) {
    if (next.subscriptions.size() != previous.subscriptions.size())
        return 0;
    const LocalSubscription* target = nullptr;
    bool replacement{};
    for (std::size_t i = 0; i < previous.subscriptions.size(); ++i) {
        const auto& old = previous.subscriptions[i];
        const auto& now = next.subscriptions[i];
        if (now.updatedAtUtc == old.updatedAtUtc)
            continue;
        require(!target && old.id == now.id && old.name == now.name &&
                now.updatedAtUtc > old.updatedAtUtc);
        replacement = old.protectedSource != now.protectedSource;
        require(!replacement || validReplacement(old, now));
        target = &now;
    }
    if (!target)
        return 0;
    require(previous.selected == next.selected && previous.profiles == next.profiles);
    const auto other = [id = target->id](const LocalNode& node) {
        return node.subscriptionId != id;
    };
    auto unchanged = previous.nodes | std::views::filter(other);
    auto preserved = next.nodes | std::views::filter(other);
    require(std::ranges::equal(unchanged, preserved));
    std::uint64_t high = std::max({previous.versions.catalogRevision, previous.nodes.back().id,
                                   previous.highestRemovedNodeId});
    std::size_t count{};
    for (const auto& node : next.nodes) {
        if (other(node))
            continue;
        ++count;
        const auto old = std::ranges::lower_bound(previous.nodes, node.id, {}, &LocalNode::id);
        if (old != previous.nodes.end() && old->id == node.id) {
            require(old->subscriptionId == target->id && old->host == node.host &&
                    old->port == node.port && old->favorite == node.favorite &&
                    storedNodeProtocol(*old) == storedNodeProtocol(node));
        } else {
            require(node.id == ++high && !node.favorite);
        }
    }
    require(count && count <= 500);
    Statement update(db, replacement
                             ? "UPDATE subscriptions SET updated_at_utc=?,protected_source=? WHERE id=?"
                             : "UPDATE subscriptions SET updated_at_utc=? WHERE id=?");
    update.bind(1, target->updatedAtUtc);
    if (replacement)
        update.bindProtected(2, target->protectedSource, maxProtectedSourceBytes);
    update.bind(replacement ? 3 : 2, target->id);
    require(!update.next());
    // 外键仅级联清理目标组的旧认证和传输参数。失败时整个事务回滚。
    Statement remove(db, "DELETE FROM http_nodes WHERE subscription_id=?");
    remove.bind(1, target->id);
    require(!remove.next());
    return target->id;
}

void ensureRoutingSchema(sqlite3* db, bool settingDefault, bool switchingMode, bool requireDirect) {
    // 引用及模式按需依次迁移，切换模式不改变两个配置引用。
    if (scalar(db, "PRAGMA user_version") < 11) {
        ensureNodeSchema(db, 10);
        execute(db, "ALTER TABLE catalog_state ADD COLUMN active_profile_id INTEGER NOT NULL "
                    "DEFAULT 1 CHECK(active_profile_id>=1); PRAGMA user_version=11;");
    }
    if ((settingDefault || switchingMode) && scalar(db, "PRAGMA user_version") < 12)
        execute(db, "ALTER TABLE catalog_state ADD COLUMN default_profile_id INTEGER NOT NULL "
                    "DEFAULT 1 CHECK(default_profile_id>=1); PRAGMA user_version=12;");
    if (switchingMode) {
        const auto version = scalar(db, "PRAGMA user_version");
        if (requireDirect && version < 14) {
            // v13 列只允许 0、1。删组经过此迁移时须保留原来的全局模式。
            const auto oldMode =
                version == 13 ? scalar(db, "SELECT route_mode FROM catalog_state WHERE singleton=1")
                              : 0;
            if (version == 13)
                execute(db, "ALTER TABLE catalog_state DROP COLUMN route_mode;");
            execute(db, "ALTER TABLE catalog_state ADD COLUMN route_mode INTEGER NOT NULL "
                        "DEFAULT 0 CHECK(route_mode IN (0,1,2)); PRAGMA user_version=14;");
            if (oldMode == 1)
                execute(db, "UPDATE catalog_state SET route_mode=1 WHERE singleton=1");
        } else if (version < 13) {
            execute(db, "ALTER TABLE catalog_state ADD COLUMN route_mode INTEGER NOT NULL "
                        "DEFAULT 0 CHECK(route_mode IN (0,1)); PRAGMA user_version=13;");
        }
    }
}

void ensureRemovalSchema(sqlite3* db) {
    if (scalar(db, "PRAGMA user_version") >= 15)
        return;
    ensureRoutingSchema(db, true, true, true);
    execute(db, "ALTER TABLE catalog_state ADD COLUMN highest_removed_node_id INTEGER "
                "NOT NULL DEFAULT 0 CHECK(highest_removed_node_id>=0); PRAGMA user_version=15;");
}

void ensureSceneSchema(sqlite3* db) {
    if (scalar(db, "PRAGMA user_version") >= 16)
        return;
    ensureRemovalSchema(db);
    execute(db, "ALTER TABLE catalog_state ADD COLUMN selected_scene INTEGER "
                "CHECK(selected_scene IN (0,1,2));"
                "ALTER TABLE catalog_state ADD COLUMN home_mode INTEGER NOT NULL "
                "DEFAULT 0 CHECK(home_mode IN (0,1,2));"
                "ALTER TABLE catalog_state ADD COLUMN office_mode INTEGER NOT NULL "
                "DEFAULT 0 CHECK(office_mode IN (0,1,2));"
                "ALTER TABLE catalog_state ADD COLUMN public_network_mode INTEGER NOT NULL "
                "DEFAULT 0 CHECK(public_network_mode IN (0,1,2)); PRAGMA user_version=16;");
}

void ensureFallbackSchema(sqlite3* db) {
    if (scalar(db, "PRAGMA user_version") >= 17)
        return;
    ensureSceneSchema(db);
    execute(db, "ALTER TABLE catalog_state ADD COLUMN fallback_enabled INTEGER NOT NULL "
                "DEFAULT 0 CHECK(fallback_enabled IN (0,1));"
                "ALTER TABLE catalog_state ADD COLUMN fallback_group_id INTEGER "
                "CHECK(fallback_group_id IS NULL OR (fallback_enabled=1 AND fallback_group_id>=1));"
                "PRAGMA user_version=17;");
}

void writeRemovalWatermark(sqlite3* db, std::uint64_t watermark) {
    ensureRemovalSchema(db);
    Statement update(db, "UPDATE catalog_state SET highest_removed_node_id=? WHERE singleton=1");
    update.bind(1, watermark);
    require(!update.next());
}

void deleteSubscription(sqlite3* db, const LocalCatalog& previous, const LocalCatalog& next) {
    const auto missing = std::ranges::mismatch(previous.subscriptions, next.subscriptions).in1;
    require(missing != previous.subscriptions.end());
    const auto id = missing->id;
    auto expected = previous;
    std::erase_if(expected.subscriptions, [id](const auto& group) { return group.id == id; });
    std::erase_if(expected.nodes, [&](const auto& node) {
        if (node.subscriptionId != id)
            return false;
        expected.highestRemovedNodeId = std::max(expected.highestRemovedNodeId, node.id);
        if (expected.selected == node.id)
            expected.selected.reset();
        return true;
    });
    if (!expected.selected || expected.fallbackGroupId == id) {
        expected.fallbackEnabled = false;
        expected.fallbackGroupId.reset();
    }
    expected.versions = next.versions;
    require(expected == next);

    writeRemovalWatermark(db, next.highestRemovedNodeId);
    Statement nodes(db, "DELETE FROM http_nodes WHERE subscription_id=?");
    nodes.bind(1, id);
    require(!nodes.next());
    Statement group(db, "DELETE FROM subscriptions WHERE id=?");
    group.bind(1, id);
    require(!group.next());
}

void writeState(sqlite3* db, const LocalCatalog& previous, const LocalCatalog& next,
                const CatalogWrite& write) {
    // 改名不允许夹带其他变更。清空只移除节点、其认证和所属订阅，保留配置、偏好和回执。
    const auto refreshed = beginSubscriptionRefresh(db, previous, next);
    const bool rename = !refreshed && next.subscriptions.size() == previous.subscriptions.size() &&
                        next.subscriptions != previous.subscriptions;
    const bool activating = previous.activeProfileId != next.activeProfileId;
    const bool settingDefault = previous.defaultProfileId != next.defaultProfileId;
    const bool switchingMode = routeStateChanged(previous, next);
    const bool fallback = fallbackPolicyChanged(previous, next);
    const bool policyOnly = fallback && previous.nodes == next.nodes;
    const bool scenes =
        previous.selectedScene != next.selectedScene || previous.sceneModes != next.sceneModes;
    // 全清也可能只剩一个订阅，且同时清掉本地节点。仅删最后一组时仍允许按组记录完整水位。
    const auto watermark =
        next.nodes.empty() ? clearedNodeWatermark(previous) : previous.highestRemovedNodeId;
    const bool deleting = previous.subscriptions.size() == next.subscriptions.size() + 1 &&
                          (!next.nodes.empty() || next.highestRemovedNodeId != watermark);
    if (!deleting)
        require(next.highestRemovedNodeId == watermark &&
                (next.nodes.empty() || next.selected ||
                 (!previous.nodes.empty() && !previous.selected)));
    if (deleting) {
        deleteSubscription(db, previous, next);
    } else if (policyOnly) {
        ensureFallbackSchema(db);
    } else if (scenes) {
        ensureSceneSchema(db);
    } else if (activating || settingDefault || switchingMode) {
        ensureRoutingSchema(db, settingDefault, switchingMode,
                            next.routeMode == ControlMode::Direct);
    } else if (rename) {
        renameSubscription(db, previous, next);
    } else if (next.profiles != previous.profiles) {
        appendProfile(db, previous, next);
    } else if (next.nodes.empty()) {
        require(next.subscriptions.empty() && !next.selected);
        if (watermark != previous.highestRemovedNodeId)
            writeRemovalWatermark(db, watermark);
        execute(db, "DELETE FROM http_nodes");
        if (!previous.subscriptions.empty())
            execute(db, "DELETE FROM subscriptions");
    } else {
        const bool batch = next.subscriptions != previous.subscriptions;
        if (refreshed)
            require(batch);
        else if (batch)
            appendSubscription(db, previous, next);
        else
            require(next.nodes.size() >= previous.nodes.size() &&
                    next.nodes.size() <= previous.nodes.size() + 1);
        auto lastId = std::max(previous.versions.catalogRevision, previous.highestRemovedNodeId);
        if (!previous.nodes.empty())
            lastId = std::max(lastId, previous.nodes.back().id);
        bool touched = false;
        for (std::size_t index = 0; index < next.nodes.size(); ++index) {
            const auto& node = next.nodes[index];
            if (refreshed && node.subscriptionId != refreshed)
                continue;
            const auto* prior =
                !refreshed && index < previous.nodes.size() ? &previous.nodes[index] : nullptr;
            if (prior && node == *prior)
                continue;
            // 既有节点不可改属另一组，新组只能追加连续的新节点，手动单条不得借用组 ID。
            require(!touched || batch);
            if (prior)
                require(!batch && node.id == prior->id &&
                        node.subscriptionId == prior->subscriptionId);
            else if (!refreshed) {
                ++lastId;
                require(node.id == lastId &&
                        node.subscriptionId == (batch ? next.subscriptions.back().id : 0));
            }
            touched = true;
            require(!node.host.empty() && node.host.size() <= 253 &&
                    node.host.find_first_not_of(
                        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.:-") ==
                        std::string::npos &&
                    !node.name.empty() && node.name.size() <= 128 &&
                    node.name.find('@') == std::string::npos &&
                    node.name.find("://") == std::string::npos &&
                    node.name.find('\0') == std::string::npos);
            const auto protocol = storedNodeProtocol(node);
            require(protocol && (!prior || storedNodeProtocol(*prior) == protocol));
            if (node.vless || requiresSinglePassword(node.passwordProtocol) ||
                (prior && !prior->authentication.empty()))
                require(!node.authentication.empty());
            const bool writeAuthentication =
                !node.authentication.empty() &&
                (!prior || prior->host != node.host || prior->port != node.port ||
                 prior->certificateName != node.certificateName ||
                 prior->authentication != node.authentication);
            // 绑定验证先于迁移和节点写入。仅改名称或收藏时无需再次解开原认证。
            if (writeAuthentication)
                require(readNodeAuthentication(node, [](auto, auto) {}));
            const bool writeCertificate = prior ? prior->certificateName != node.certificateName
                                                : !node.certificateName.empty();
            const bool writeFastOpen =
                node.passwordTcpFastOpen != (prior && prior->passwordTcpFastOpen);
            if (!prior || writeCertificate || writeFastOpen)
                ensureNodeSchema(db, requiredNodeVersion(node));
            // 普通更新保留归属。避免 REPLACE 引起级联删除认证。
            Statement upsert(
                db, batch ? "INSERT INTO http_nodes(id,host,port,name,favorite,protocol,"
                            "subscription_id) VALUES(?,?,?,?,?,?,?)"
                    : writeCertificate
                        ? "INSERT INTO http_nodes(id,host,port,name,favorite,protocol,"
                          "certificate_name) VALUES(?,?,?,?,?,?,NULLIF(?,'')) "
                          "ON CONFLICT(id) DO UPDATE SET host=excluded.host,port=excluded.port,"
                          "name=excluded.name,favorite=excluded.favorite,"
                          "certificate_name=excluded.certificate_name"
                        : "INSERT INTO http_nodes(id,host,port,name,favorite,protocol) "
                          "VALUES(?,?,?,?,?,?) "
                          "ON CONFLICT(id) DO UPDATE SET host=excluded.host,port=excluded.port,"
                          "name=excluded.name,favorite=excluded.favorite");
            upsert.bind(1, node.id);
            upsert.bind(2, node.host);
            upsert.bind(3, node.port);
            upsert.bind(4, node.name);
            upsert.bind(5, node.favorite);
            upsert.bind(6, static_cast<std::uint64_t>(*protocol));
            if (batch)
                upsert.bind(7, node.subscriptionId);
            else if (writeCertificate)
                upsert.bind(7, node.certificateName);
            require(!upsert.next());
            // 开关与证书名可以同时变更。仅切换开关时不改认证、订阅归属或 VLESS 选项。
            if (writeFastOpen) {
                Statement transport(db,
                                    "UPDATE http_nodes SET password_tcp_fast_open=? WHERE id=?");
                transport.bind(1, node.passwordTcpFastOpen);
                transport.bind(2, node.id);
                require(!transport.next());
            }
            if (node.vless) {
                const auto& options = *node.vless;
                Statement fields(db, "INSERT OR REPLACE INTO "
                                     "vless_options(node_id,tls,vision,multiplex,tcp_fast_open,"
                                     "xudp) VALUES(?,?,?,?,?,?)");
                fields.bind(1, node.id);
                fields.bind(2, options.tls);
                fields.bind(3, options.vision);
                fields.bind(4, options.multiplex);
                fields.bind(5, options.tcpFastOpen);
                fields.bind(6, options.xudp);
                require(!fields.next());
            }
            if (writeAuthentication) {
                Statement auth(
                    db,
                    "INSERT INTO http_authentication(node_id,protected_value) VALUES(?,?) "
                    "ON CONFLICT(node_id) DO UPDATE SET protected_value=excluded.protected_value");
                auth.bind(1, node.id);
                auth.bindProtected(2, node.authentication, maxProtectedBytes);
                require(!auth.next());
            }
        }
    }

    const char* updateState = "UPDATE catalog_state SET catalog_revision=?,runtime_revision=?,"
                              "selected_node_id=? WHERE singleton=1 AND catalog_revision=? "
                              "AND runtime_revision=?";
    if (rename)
        updateState = "UPDATE catalog_state SET catalog_revision=?1 WHERE singleton=1 "
                      "AND catalog_revision=?4 AND runtime_revision=?5";
    if (activating)
        updateState = "UPDATE catalog_state SET active_profile_id=?1,runtime_revision=?2 "
                      "WHERE singleton=1 AND catalog_revision=?4 AND runtime_revision=?5";
    if (settingDefault)
        updateState = "UPDATE catalog_state SET catalog_revision=?1,default_profile_id=?2 "
                      "WHERE singleton=1 AND catalog_revision=?4 AND runtime_revision=?5";
    if (switchingMode)
        updateState = "UPDATE catalog_state SET route_mode=?1,runtime_revision=?2 "
                      "WHERE singleton=1 AND catalog_revision=?4 AND runtime_revision=?5";
    if (policyOnly)
        updateState = "UPDATE catalog_state SET fallback_enabled=?1,runtime_revision=?2,"
                      "fallback_group_id=?3 WHERE singleton=1 AND catalog_revision=?4 AND "
                      "runtime_revision=?5";
    else if (fallback)
        updateState = "UPDATE catalog_state SET catalog_revision=?1,runtime_revision=?2,"
                      "selected_node_id=?3,fallback_enabled=0,fallback_group_id=NULL "
                      "WHERE singleton=1 AND catalog_revision=?4 AND runtime_revision=?5";
    // SQLite 的 UPDATE OF 触发器会观察到同值重写。映射变更只触碰目标列及必要的生效模式。
    std::optional<std::size_t> editedScene;
    std::string sceneUpdate;
    if (previous.sceneModes != next.sceneModes) {
        constexpr std::array columns{"home_mode", "office_mode", "public_network_mode"};
        const auto changed = std::ranges::mismatch(previous.sceneModes, next.sceneModes).in1;
        editedScene = static_cast<std::size_t>(changed - previous.sceneModes.begin());
        sceneUpdate = "UPDATE catalog_state SET runtime_revision=?2,";
        if (previous.routeMode != next.routeMode)
            sceneUpdate += "route_mode=?3,";
        sceneUpdate += columns[*editedScene];
        sceneUpdate += "=?1 WHERE singleton=1 AND catalog_revision=?4 AND runtime_revision=?5";
        updateState = sceneUpdate.c_str();
    } else if (scenes) {
        updateState =
            "UPDATE catalog_state SET route_mode=?1,runtime_revision=?2,selected_scene=?3 "
            "WHERE singleton=1 AND catalog_revision=?4 AND runtime_revision=?5";
    }
    Statement state(db, updateState);
    if (policyOnly) {
        state.bind(1, next.fallbackEnabled);
        if (next.fallbackGroupId)
            state.bind(3, *next.fallbackGroupId);
    } else if (editedScene) {
        state.bind(1, static_cast<unsigned>(next.sceneModes[*editedScene]));
        if (previous.routeMode != next.routeMode)
            state.bind(3, static_cast<unsigned>(next.routeMode));
    } else if (switchingMode) {
        state.bind(1, static_cast<unsigned>(next.routeMode));
        if (scenes && next.selectedScene)
            state.bind(3, *next.selectedScene);
    } else {
        state.bind(1, activating ? next.activeProfileId : write.proposed.catalogRevision);
    }
    if (!rename)
        state.bind(2, settingDefault ? next.defaultProfileId : write.proposed.runtimeRevision);
    if (!rename && !activating && !settingDefault && !switchingMode && !policyOnly && next.selected)
        state.bind(3, *next.selected);
    state.bind(4, write.expected.catalogRevision);
    state.bind(5, write.expected.runtimeRevision);
    require(!state.next());

    Statement receipt(db, "INSERT INTO catalog_receipts VALUES(?,?,?,?,?)");
    receipt.bind(1, write.changeId);
    receipt.bind(2, write.expected.catalogRevision);
    receipt.bind(3, write.expected.runtimeRevision);
    receipt.bind(4, write.proposed.catalogRevision);
    receipt.bind(5, write.proposed.runtimeRevision);
    require(!receipt.next());
    require(readState(db) == next && readReceipt(db, write.changeId) == write);
}

void ensurePreferenceTable(sqlite3* db) {
    // 只给早于 D17.1、尚无此表的目录建表。已有表缺行或字段损坏不能回填默认值。
    if (scalar(db, "SELECT count(*) FROM sqlite_master WHERE name='desktop_preferences'") != 0) {
        // 偏好有独立的建表事务。旧库首次读取只追加深色默认列，保留原偏好版本。
        if (!scalar(db, "SELECT count(*) FROM pragma_table_info('desktop_preferences') "
                        "WHERE name='light_mode'"))
            execute(db, "ALTER TABLE desktop_preferences ADD COLUMN light_mode INTEGER "
                        "NOT NULL DEFAULT 0 CHECK(light_mode IN (0,1))");
        return;
    }
    require(scalar(db, "SELECT count(*) FROM catalog_state WHERE singleton=1 "
                       "AND catalog_revision>0 AND runtime_revision>0") == 1);
    execute(db, R"sql(
        CREATE TABLE desktop_preferences (
            singleton INTEGER PRIMARY KEY CHECK(singleton=1),
            preference_revision INTEGER NOT NULL, language INTEGER NOT NULL,
            probe_method INTEGER NOT NULL, log_retention INTEGER NOT NULL,
            profile_update INTEGER NOT NULL, subscription_update INTEGER NOT NULL,
            region_database_update INTEGER NOT NULL, vpn_reminder INTEGER NOT NULL,
            gentle_policy INTEGER NOT NULL, exclude_route INTEGER NOT NULL,
            light_mode INTEGER NOT NULL DEFAULT 0 CHECK(light_mode IN (0,1))
        );
        INSERT INTO desktop_preferences VALUES(1,1,2,0,0,0,0,0,0,1,0,0);
    )sql");
}

// 库中存储从零起的固定序号。先核对完整 64 位值再转换，防止越界值截断为合法枚举。
template <typename T> T preferenceValue(const Statement& row, int index, T maximum) {
    const auto raw = row.number(index);
    require(raw <= static_cast<std::uint64_t>(maximum));
    return static_cast<T>(raw);
}

PreferenceSnapshot readPreferenceRow(sqlite3* db) {
    require(scalar(db, "SELECT count(*) FROM sqlite_master WHERE type='trigger' AND "
                       "tbl_name='desktop_preferences' COLLATE NOCASE") == 0);
    Statement row(db, "SELECT singleton,preference_revision,language,probe_method,log_retention,"
                      "profile_update,subscription_update,region_database_update,vpn_reminder,"
                      "gentle_policy,exclude_route,light_mode FROM desktop_preferences");
    require(row.next() && row.number(0) == 1 && row.number(1) > 0);
    PreferenceSnapshot result{row.number(1), {}};
    auto& values = result.values;
    values.language = preferenceValue(row, 2, Language::English);
    values.probeMethod = preferenceValue(row, 3, ProbeMethod::Icmp);
    values.logRetention = preferenceValue(row, 4, LogRetention::Days30);
    values.profileUpdate = preferenceValue(row, 5, UpdateFrequency::Weekly);
    values.subscriptionUpdate = preferenceValue(row, 6, UpdateFrequency::Weekly);
    values.regionDatabaseUpdate = preferenceValue(row, 7, UpdateFrequency::Weekly);
    values.vpnReminder = preferenceValue(row, 8, true);
    values.gentlePolicy = preferenceValue(row, 9, true);
    values.excludeRoute = preferenceValue(row, 10, true);
    values.lightMode = preferenceValue(row, 11, true);
    require(!row.next());
    return result;
}

void writePreferenceRow(sqlite3* db, std::uint64_t expected, const PreferenceSnapshot& candidate) {
    require(expected == readPreferenceRow(db).preferenceRevision &&
            candidate.preferenceRevision == expected + 1);
    Statement update(db, "UPDATE desktop_preferences SET preference_revision=?,language=?,"
                         "probe_method=?,log_retention=?,profile_update=?,subscription_update=?,"
                         "region_database_update=?,vpn_reminder=?,gentle_policy=?,exclude_route=?,"
                         "light_mode=? "
                         "WHERE singleton=1 AND preference_revision=?");
    const auto& values = candidate.values;
    update.bind(1, candidate.preferenceRevision);
    update.bind(2, static_cast<std::uint64_t>(values.language));
    update.bind(3, static_cast<std::uint64_t>(values.probeMethod));
    update.bind(4, static_cast<std::uint64_t>(values.logRetention));
    update.bind(5, static_cast<std::uint64_t>(values.profileUpdate));
    update.bind(6, static_cast<std::uint64_t>(values.subscriptionUpdate));
    update.bind(7, static_cast<std::uint64_t>(values.regionDatabaseUpdate));
    update.bind(8, values.vpnReminder);
    update.bind(9, values.gentlePolicy);
    update.bind(10, values.excludeRoute);
    update.bind(11, values.lightMode);
    update.bind(12, expected);
    require(!update.next());
    require(readPreferenceRow(db) == candidate);
}

} // namespace

SqliteCatalogStore::SqliteCatalogStore(std::filesystem::path databasePath)
    : databasePath_(std::move(databasePath)) {
}

std::optional<ProtectedAuthentication>
SqliteCatalogStore::protectAuthentication(const LocalNode& node, std::string_view user,
                                          std::string_view password) {
    return protectNodeAuthentication(node, user, password);
}

bool SqliteCatalogStore::withSubscriptionSource(const LocalSubscription& source,
                                                const SubscriptionSourceReceiver& receive) {
    return receive && readSubscriptionSource(source, receive);
}

bool SqliteCatalogStore::withSubscriptionAccount(
    const LocalNode& node, const std::function<void(std::string_view)>& receive) {
    if (!receive || !node.subscriptionId ||
        (!node.vless && requiresSinglePassword(node.passwordProtocol)))
        return false;
    return readNodeAuthentication(node, [&](std::string_view username, std::string_view secret) {
        receive(node.vless ? secret : username);
    });
}

std::optional<LocalCatalog> SqliteCatalogStore::readCatalog() {
    try {
        require(databasePath_.is_absolute());
        std::filesystem::create_directories(databasePath_.parent_path());
        const bool create = !std::filesystem::exists(databasePath_);
        Transaction transaction(databasePath_,
                                create ? Operation::CreateCatalog : Operation::ReadCatalog);
        auto data = readState(transaction.db());
        require(transaction.commit());
        return data;
    } catch (const StorageFailure&) {
        return {};
    } catch (const std::filesystem::filesystem_error&) {
        return {};
    }
}

CommitState SqliteCatalogStore::saveCatalog(const CatalogWrite& write,
                                            const LocalCatalog& candidate) {
    if (write.changeId.empty() || write.changeId.size() > 64 ||
        write.proposed != candidate.versions || write.expected == write.proposed ||
        candidate.nodes.size() > maxLocalNodes ||
        candidate.subscriptions.size() > candidate.nodes.size()) {
        return CommitState::NotCommitted;
    }
    lastAttempt_ = write;
    try {
        Transaction transaction(databasePath_, Operation::WriteCatalog);
        auto* db = transaction.db();
        const auto current = readState(db);
        if (const auto previous = readReceipt(db, write.changeId)) {
            return *previous == write && current == candidate ? CommitState::Committed
                                                              : CommitState::NotCommitted;
        }
        require(current.versions == write.expected);
        const bool catalogChanged = current.nodes != candidate.nodes ||
                                    current.profiles != candidate.profiles ||
                                    current.subscriptions != candidate.subscriptions;
        const bool activating = current.activeProfileId != candidate.activeProfileId;
        const bool settingDefault = current.defaultProfileId != candidate.defaultProfileId;
        const bool switchingMode = routeStateChanged(current, candidate);
        require(validFallbackScope(candidate));
        // 删组或清空时只能连带撤权，精确范围由删除分支核实。独立授权不得夹带其他写入。
        const bool revokeWithRemoval =
            current.fallbackEnabled && !candidate.fallbackEnabled &&
            (candidate.nodes.empty() ||
             current.subscriptions.size() == candidate.subscriptions.size() + 1);
        const bool policyOnly = fallbackPolicyChanged(current, candidate) && !revokeWithRemoval;
        if (activating || settingDefault || switchingMode || policyOnly)
            require(activating + settingDefault + switchingMode + policyOnly == 1 &&
                    !catalogChanged && validRouteChange(current, candidate) &&
                    current.selected == candidate.selected &&
                    knownProfile(current, candidate.activeProfileId) &&
                    knownProfile(current, candidate.defaultProfileId));
        require(write.proposed.catalogRevision ==
                    write.expected.catalogRevision + (catalogChanged || settingDefault) &&
                write.proposed.runtimeRevision ==
                    write.expected.runtimeRevision + (activating || switchingMode || policyOnly ||
                                                      current.selected != candidate.selected));
        writeState(db, current, candidate, write);
        return transaction.commit() ? CommitState::Committed : CommitState::Unknown;
    } catch (const StorageFailure&) {
        // 所有可抛出操作都在 COMMIT 前，离开事务作用域已关闭写连接。
        return CommitState::NotCommitted;
    }
}

std::optional<CommitReceipt> SqliteCatalogStore::inspectCommit(std::string_view changeId) const {
    if (changeId.empty() || changeId.size() > 64) {
        return {};
    }
    try {
        Transaction transaction(databasePath_, Operation::ReadCatalog);
        const auto write = readReceipt(transaction.db(), changeId);
        const auto current = readState(transaction.db());
        require(transaction.commit());
        if (write && current.versions.catalogRevision >= write->proposed.catalogRevision &&
            current.versions.runtimeRevision >= write->proposed.runtimeRevision) {
            return CommitReceipt{*write, CommitState::Committed};
        }
        // 只有本实例已结束的写入才允许从新读事务的缺失证据推出未提交。
        if (!write && lastAttempt_ && lastAttempt_->changeId == changeId &&
            lastAttempt_->expected == current.versions) {
            return CommitReceipt{*lastAttempt_, CommitState::NotCommitted};
        }
    } catch (const StorageFailure&) {
        return {};
    }
    return {};
}

SqlitePreferenceStore::SqlitePreferenceStore(std::filesystem::path databasePath)
    : databasePath_(std::move(databasePath)) {
}

std::optional<PreferenceSnapshot> SqlitePreferenceStore::readPreferences() {
    try {
        Transaction transaction(databasePath_, Operation::ReadPreferences);
        ensurePreferenceTable(transaction.db());
        auto current = readPreferenceRow(transaction.db());
        require(transaction.commit());
        return current;
    } catch (const StorageFailure&) {
        return {};
    } catch (const std::filesystem::filesystem_error&) {
        return {};
    }
}

std::optional<PreferenceSnapshot>
SqlitePreferenceStore::savePreferences(std::uint64_t expectedRevision,
                                       const PreferenceSnapshot& candidate) {
    try {
        {
            Transaction write(databasePath_, Operation::WritePreferences);
            writePreferenceRow(write.db(), expectedRevision, candidate);
            // 提交返回错误也可能已落盘。先关闭写连接，再用独立读事务确认，禁止重写。
            write.commit();
        }
        Transaction verify(databasePath_, Operation::ReadPreferences);
        auto saved = readPreferenceRow(verify.db());
        require(saved == candidate && verify.commit());
        return saved;
    } catch (const StorageFailure&) {
        return {};
    } catch (const std::filesystem::filesystem_error&) {
        return {};
    }
}

} // namespace nuclearboat::sdk::adapters
