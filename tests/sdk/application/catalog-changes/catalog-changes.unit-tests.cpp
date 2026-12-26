// U16 · 隔离清单解析与真实目录变更，提交未明时只按原 changeId 核查。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#include "catalog-changes.hpp"
#include "demo-list-catalog.hpp"
#include "demo-node-list.hpp"
#include "export-node-list.hpp"
#include "manual-catalog.hpp"
#include "ports/import-source-port.hpp"
#include "read-remote-source.hpp"
#include <stdexcept>

#include <QtTest/QTest>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>

using namespace nuclearboat::sdk::application;
using nuclearboat::foundation::ErrorCode;
namespace domain = nuclearboat::sdk::domain;

class CatalogChangesTests : public QObject {
    Q_OBJECT
    struct RemoteReader final : RemoteSourceReader {
        int calls{};
        RemoteSource received;
        std::stop_token observed;
        RemoteReadResult result = std::string{"payload"};
        std::stop_source* cancel{};
        bool throwOnRead{};
        RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
            ++calls;
            received = source;
            observed = stop;
            if (cancel)
                cancel->request_stop();
            if (throwOnRead)
                throw std::runtime_error("fixture private query and body");
            return result;
        }
    };

    struct Store : ProxyCatalogStore {
        std::optional<CommitReceipt> receipt;
        std::optional<CommitReceipt> inspectCommit(std::string_view) const override {
            return receipt;
        }
    };
    struct LocalStore : LocalCatalogStore {
        LocalCatalog data;
        CommitState outcome = CommitState::Committed;
        std::optional<CommitReceipt> receipt;
        int writes = 0;
        std::optional<LocalCatalog> readCatalog() override { return data; }
        CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& next) override {
            ++writes;
            receipt = CommitReceipt{write, outcome};
            if (outcome == CommitState::Committed) {
                data = next;
            }
            return outcome;
        }
        std::optional<CommitReceipt> inspectCommit(std::string_view id) const override {
            return receipt && receipt->write.changeId == id ? receipt : std::nullopt;
        }
    };

private slots:
    void clearAllRetainsBatchHighWatermarkAcrossReopen() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{3, 2},
                       {{2, "edge.invalid", 80, "Edge"}, {9, "river.invalid", 81, "River"}},
                       2,
                       {},
                       {{3, "River", 123, {7}}}};
        memory.data.nodes.back().subscriptionId = 3;
        memory.data.fallbackEnabled = true;
        memory.data.fallbackGroupId = 3;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        auto cleared = catalog.current();
        cleared.nodes.clear();
        cleared.selected.reset();
        cleared.subscriptions.clear();
        cleared.fallbackGroupId.reset();
        cleared.fallbackEnabled = false;
        auto forged = cleared;
        forged.highestRemovedNodeId = 100;
        QVERIFY(catalog.save(forged) == ErrorCode::InvalidInput);
        QVERIFY(!catalog.save(cleared));
        QVERIFY(!catalog.load());
        auto next = catalog.current();
        QCOMPARE(next.highestRemovedNodeId, 9u);
        QVERIFY((next.versions == CatalogVersions{4, 3}));
        next.nodes.push_back({5, "new.invalid", 80, "New"});
        next.selected = 5;
        QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
        next.nodes.front().id = 10;
        next.selected = 10;
        QVERIFY(!catalog.save(next));
        QCOMPARE(memory.writes, 2);
    }

    void fallbackPolicyIsIsolatedAndSelectedGroupDeletionRevokesAllAuthority() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{3, 2},
                       {{2, "a.invalid", 80, "A"}, {3, "b.invalid", 81, "B"}},
                       2,
                       {},
                       {{2, "Selected", 123, {1}}, {3, "Other", 124, {2}}}};
        memory.data.nodes.front().subscriptionId = 2;
        memory.data.nodes.back().subscriptionId = 3;
        const auto original = memory.data;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        auto next = original;
        next.fallbackGroupId = 3;
        QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
        next.fallbackEnabled = true;
        next.fallbackGroupId = 1;
        QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
        next.fallbackGroupId = 3;
        next.selected = 3;
        QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
        next.selected = 2;
        next.nodes.back().favorite = true;
        QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
        next.nodes.back().favorite = false;
        next.routeMode = ControlMode::Direct;
        QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
        QVERIFY(!memory.writes && catalog.current() == original);
        next.routeMode = ControlMode::Rule;
        memory.outcome = CommitState::Unknown;
        QVERIFY(catalog.save(next) == ErrorCode::Unconfirmed);
        QVERIFY(catalog.save(next) == ErrorCode::Unconfirmed);
        QVERIFY(memory.receipt && catalog.current() == original);
        next.versions.runtimeRevision = 3;
        memory.data = next;
        memory.receipt->state = CommitState::Committed;
        QCOMPARE(catalog.reconcile(), CommitState::Committed);
        QVERIFY(memory.writes == 1 && catalog.current() == next && !catalog.load());
        memory.data.fallbackGroupId = 4;
        QVERIFY(catalog.load() == ErrorCode::Unavailable && catalog.current() == next);
        memory.data = next;
        memory.outcome = CommitState::Committed;
        const auto removed =
            std::get<LocalCatalog>(catalog.prepareSubscriptionDeletion(2, next.versions));
        QVERIFY(!removed.selected && !removed.fallbackEnabled && !removed.fallbackGroupId &&
                removed.nodes.size() == 1 && removed.nodes.front().subscriptionId == 3);
        QVERIFY(!catalog.saveSubscriptionDeletion(2, removed));
        QVERIFY((memory.data.versions == CatalogVersions{4, 4}) && memory.writes == 2);
        auto unauthorized = catalog.current();
        unauthorized.fallbackEnabled = true;
        unauthorized.fallbackGroupId = 3;
        QVERIFY(catalog.save(unauthorized) == ErrorCode::InvalidInput);
    }

    void sceneWritesBindOneMappingToItsEffectiveModeAndRuntimeRevision() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{3, 2}, {{2, "a.invalid", 80, "A"}, {3, "b.invalid", 81, "B"}}, 2};
        const auto original = memory.data;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        auto invalid = original;
        invalid.selectedScene = 3;
        QVERIFY(catalog.save(invalid) == ErrorCode::InvalidInput);
        invalid.selectedScene = 1;
        invalid.routeMode = ControlMode::Global;
        QVERIFY(catalog.save(invalid) == ErrorCode::InvalidInput);
        invalid.sceneModes[1] = ControlMode::Global;
        QVERIFY(catalog.save(invalid) == ErrorCode::InvalidInput);
        invalid.selectedScene.reset();
        QVERIFY(catalog.save(invalid) == ErrorCode::InvalidInput);
        invalid.routeMode = ControlMode::Rule;
        invalid.sceneModes[2] = ControlMode::Direct;
        QVERIFY(catalog.save(invalid) == ErrorCode::InvalidInput);
        invalid.sceneModes[2] = ControlMode::Rule;
        invalid.selected = 3;
        QVERIFY(catalog.save(invalid) == ErrorCode::InvalidInput);
        QVERIFY(!memory.writes && memory.data == original);
        auto next = original;
        next.selectedScene = 0;
        QVERIFY(!catalog.save(next));
        next = catalog.current();
        QVERIFY((next.versions == CatalogVersions{3, 3}) && next.selectedScene == 0);
        next.sceneModes[0] = ControlMode::Direct;
        QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
        next.routeMode = ControlMode::Direct;
        memory.outcome = CommitState::Unknown;
        QVERIFY(catalog.save(next) == ErrorCode::Unconfirmed);
        QVERIFY(catalog.save(next) == ErrorCode::Unconfirmed);
        QVERIFY(memory.receipt && catalog.current().routeMode == ControlMode::Rule);
        next.versions.runtimeRevision = 4;
        memory.data = next;
        memory.receipt->state = CommitState::Committed;
        QCOMPARE(catalog.reconcile(), CommitState::Committed);
        QVERIFY(memory.writes == 2 && catalog.current() == next && !catalog.load());
        memory.data.routeMode = ControlMode::Global;
        QVERIFY(catalog.load() == ErrorCode::Unavailable && catalog.current() == next);
        memory.data = next;
        memory.data.sceneModes[1] = static_cast<ControlMode>(99);
        QVERIFY(catalog.load() == ErrorCode::Unavailable && catalog.current() == next);
    }

    void onlineHttpCandidateIsBoundToItsGenerationAndBothVersions() {
        auto store = std::make_unique<LocalStore>();
        store->data = {{12, 7}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 80, "B"}}, 2};
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const ManualCatalog::Time now{};
        const auto preview = [&](std::uint64_t generation) {
            return std::get<ManualPreview>(catalog.preview(
                "three.invalid", 81, "C", now, {}, {}, {}, {}, LocalPasswordProtocol::Http,
                {}, false, generation)).token;
        };
        const auto online = preview(9);
        QVERIFY(!catalog.redeem(online, now));
        QCOMPARE(std::get<ErrorCode>(catalog.redeemOnlineHttp(online, now, 9)),
                 ErrorCode::StaleCatalog);
        const auto offline = preview(0);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemOnlineHttp(offline, now, 9)),
                 ErrorCode::StaleRuntime);
        QVERIFY(!catalog.redeem(offline, now));
        const auto old = preview(9);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemOnlineHttp(old, now, 10)),
                 ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemOnlineHttp(old, now, 9)),
                 ErrorCode::StaleCatalog);
        const auto expired = preview(9);
        const auto after = now + std::chrono::minutes(5);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemOnlineHttp(expired, after, 9)),
                 ErrorCode::StaleCatalog);
        auto changed = catalog.current();
        changed.selected = 3;
        const auto stale = preview(9);
        QVERIFY(!catalog.save(changed));
        QCOMPARE(std::get<ErrorCode>(catalog.redeemOnlineHttp(stale, now, 9)),
                 ErrorCode::StaleRuntime);
        const auto valid = catalog.redeemOnlineHttp(preview(9), now, 9);
        QCOMPARE(std::get<LocalNode>(valid).id, 13u);
        const auto edited =
            catalog.preview("one.invalid", 80, "A", now, {}, {}, LocalNodeEdit{2, 12, false},
                            {}, LocalPasswordProtocol::Http, {}, false, 9);
        QCOMPARE(std::get<ErrorCode>(edited), ErrorCode::InvalidInput);
        const auto wrongProtocol = catalog.preview("three.invalid", 81, "C", now, {}, {}, {}, {},
                                                   LocalPasswordProtocol::Socks5, {}, false, 9);
        QCOMPARE(std::get<ErrorCode>(wrongProtocol), ErrorCode::InvalidInput);
    }

    void legacyHiddenNameCanBeCorrectedOnlyByItsOwnGroup() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{3, 2},
                       {{2, "a", 80, "A"}, {3, "b", 80, "B"}},
                       2,
                       {},
                       {{2, "\u061c　Of\u00adfice", 123, {1}}, {3, "Second", 456, {2}}}};
        memory.data.nodes[0].subscriptionId = 2;
        memory.data.nodes[1].subscriptionId = 3;
        auto expected = memory.data;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load() && catalog.current() == expected);
        QVERIFY(catalog.checkSubscription("office", {}) == ErrorCode::Conflict);
        QVERIFY(catalog.checkSubscription("New\u061c", {}) == ErrorCode::InvalidInput);
        QVERIFY(catalog.renameSubscription(3, " OFFICE ", {3, 2}) == ErrorCode::Conflict);
        QVERIFY(catalog.renameSubscription(2, "Off\u00adice", {3, 2}) == ErrorCode::InvalidInput);
        auto batch = expected;
        batch.subscriptions.push_back({4, "Office", 789, {3}});
        batch.nodes.push_back({4, "c", 80, "C"});
        batch.nodes.back().subscriptionId = 4;
        QVERIFY(catalog.save(batch) == ErrorCode::InvalidInput);
        batch.subscriptions.back().name = "Third\u00ad";
        QVERIFY(catalog.save(batch) == ErrorCode::InvalidInput);
        QVERIFY(!memory.writes && catalog.current() == expected);
        QVERIFY(!catalog.renameSubscription(2, "Office", {3, 2}));
        expected.subscriptions.front().name = "Office";
        ++expected.versions.catalogRevision;
        QVERIFY(memory.writes == 1 && memory.data == expected);
        QVERIFY(!catalog.load() && catalog.current() == expected);
    }

    void renameUsesTheOriginalSubscriptionAndReconcilesAnUnknownWriteOnlyOnce() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{4, 3},
                       {{2, "a", 80, "A"}, {3, "b", 80, "B"}, {4, "c", 80, "C"}},
                       3,
                       {},
                       {{2, "First", 123, {1, 2}}, {4, "Second", 456, {3, 4}}}};
        memory.data.nodes[0].subscriptionId = 2;
        memory.data.nodes[2].subscriptionId = 4;
        const auto before = memory.data;
        ManualCatalog catalog(std::move(store));
        const auto rename = [&](std::uint64_t id, std::string_view name) {
            return catalog.renameSubscription(id, name, before.versions);
        };
        QVERIFY(rename(2, "Changed") == ErrorCode::Unavailable);
        QVERIFY(!catalog.load());
        for (auto id : {0u, 1u, 3u, 99u})
            QVERIFY(rename(id, "Changed") == ErrorCode::InvalidInput);
        for (const auto* invalid : {"", "  ", "  FIRST ", "本地节点", "https://host/key"})
            QVERIFY(rename(2, invalid) == ErrorCode::InvalidInput);
        QVERIFY(rename(2, " second ") == ErrorCode::Conflict);
        QVERIFY(catalog.renameSubscription(2, "Changed", {3, 3}) == ErrorCode::StaleCatalog);
        QVERIFY(catalog.renameSubscription(2, "Changed", {4, 2}) == ErrorCode::StaleRuntime);
        QVERIFY(catalog.current() == before && !memory.writes);
        memory.outcome = CommitState::Unknown;
        QVERIFY(rename(4, "  Renamed　") == ErrorCode::Unconfirmed);
        QVERIFY(!catalog.settled() && catalog.current() == before && memory.writes == 1);
        QVERIFY(rename(4, "Other") == ErrorCode::Unconfirmed);
        auto confirmed = before;
        ++confirmed.versions.catalogRevision;
        confirmed.subscriptions.back().name = "Renamed";
        QVERIFY(memory.receipt && memory.receipt->write.expected == before.versions &&
                memory.receipt->write.proposed == confirmed.versions);
        memory.receipt->state = CommitState::Committed;
        memory.data = confirmed;
        QCOMPARE(catalog.reconcile(), CommitState::Committed);
        QVERIFY(catalog.settled() && catalog.current() == confirmed && memory.writes == 1);
        QVERIFY(catalog.verifyPublication(confirmed.versions));
        QVERIFY(rename(4, "Other") == ErrorCode::StaleCatalog);
        QVERIFY(!catalog.load() && catalog.current() == confirmed && memory.writes == 1);
    }

    void replacementPreviewBindsPurposeGroupVersionsAndExpiry() {
        struct ReplacementStore final : LocalStore {
            bool failSeal{};
            bool withSubscriptionSource(const LocalSubscription& group,
                                        const SubscriptionSourceReceiver& receive) override {
                if (group.id != 2 || group.protectedSource != ProtectedAuthentication{7})
                    return false;
                receive("https://fixture.invalid/old", "agent", "Keep", 1);
                return true;
            }
            std::optional<ProtectedAuthentication>
            protectSubscriptionSource(std::uint64_t id, std::string_view url,
                                      std::string_view agent, std::string_view filter,
                                      std::uint32_t limit) override {
                if (failSeal || id != 2 || url != "https://fixture.invalid/new" ||
                    agent != "agent" || filter != "Keep" || limit != 1)
                    return {};
                return ProtectedAuthentication{8};
            }
        };
        auto store = std::make_unique<ReplacementStore>();
        auto& saved = *store;
        saved.data = {{3, 2}, {{2, "one.invalid", 80, "A", true}, {3, "other.invalid", 80, "B"}},
                      2, {}, {{2, "Work", 123, {7}}, {3, "Other", 234, {9}}}};
        saved.data.nodes[0].subscriptionId = 2;
        saved.data.nodes[1].subscriptionId = 3;
        const auto original = saved.data;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const ManualCatalog::Time now{};
        RemoteReader reader;
        reader.result = std::string{
            "proxies:\n- {name: Skip, type: http, server: skip.invalid, port: 80}\n"
            "- {name: KeepA, type: http, server: one.invalid, port: 80}\n"
            "- {name: KeepB, type: http, server: two.invalid, port: 81}\n"};
        const auto preview = [&](std::string_view url = "https://fixture.invalid/new") {
            return catalog.previewReplacement(2, url, {3, 2}, reader, now, {}, 9);
        };
        const auto token = [&] { return std::get<ManualPreview>(preview()).token; };
        const auto redeem = [&](std::uint64_t value) {
            return catalog.redeemReplacement(2, value, {3, 2}, 9, now);
        };
        QCOMPARE(std::get<ErrorCode>(preview("http://fixture.invalid/new")), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(preview("https://fixture.invalid/old")), ErrorCode::Conflict);
        QCOMPARE(reader.calls, 0);
        saved.failSeal = true;
        QCOMPARE(std::get<ErrorCode>(preview()), ErrorCode::Unavailable);
        saved.failSeal = false;
        const auto first = std::get<ManualPreview>(preview());
        QVERIFY((first.token >> 61) == 7 && first.name == "Work" && first.nodeCount == 1 &&
                reader.received.url == "https://fixture.invalid/new" &&
                reader.received.userAgent == "agent");
        QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(first.token, now, 345, 9)),
                 ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemReplacement(3, first.token, {3, 2}, 9, now)),
                 ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(redeem(first.token)), ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemReplacement(2, token(), {3, 2}, 0, now)),
                 ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemReplacement(2, token(), {3, 1}, 9, now)),
                 ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemReplacement(2, token(), {2, 2}, 9, now)),
                 ErrorCode::StaleCatalog);
        const auto expiry = now + std::chrono::minutes(5);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemReplacement(2, token(), {3, 2}, 9, expiry)),
                 ErrorCode::StaleCatalog);
        const auto discarded = token();
        QVERIFY(catalog.discard(discarded, now) && !catalog.discard(discarded, now));
        for (int i = 0; i < 32; ++i)
            QVERIFY(token() != 0);
        const auto reads = reader.calls;
        QCOMPARE(std::get<ErrorCode>(preview()), ErrorCode::Busy);
        QCOMPARE(reader.calls, reads);
        catalog.discardPreviews();
        const auto older = token();
        auto candidate = std::get<LocalCatalog>(redeem(token()));
        candidate.subscriptions.front().updatedAtUtc = 345;
        QVERIFY(catalog.saveRefresh(2, candidate) == ErrorCode::InvalidInput);
        QVERIFY(catalog.save(candidate) == ErrorCode::InvalidInput);
        QVERIFY(saved.data == original && !saved.writes);
        QVERIFY(!catalog.saveRefresh(2, candidate, true));
        QCOMPARE(std::get<ErrorCode>(redeem(older)), ErrorCode::StaleCatalog);
        auto expected = original;
        ++expected.versions.catalogRevision;
        expected.subscriptions.front().updatedAtUtc = 345;
        expected.subscriptions.front().protectedSource = {8};
        expected.nodes.front().name = "KeepA";
        QVERIFY(saved.writes == 1 && saved.data == expected && reader.calls == reads + 2);
    }

    void refreshRestoresOneSourceAndRebindsAuthenticationBeforeSaving() {
        struct RefreshStore final : LocalStore {
            bool wrongSource{}, wrongAccount{}, failSeal{};
            int seals{};
            std::string boundHost;
            bool withSubscriptionSource(const LocalSubscription& group,
                                        const SubscriptionSourceReceiver& receive) override {
                if (wrongSource || group.id != 2 || group.protectedSource != ProtectedAuthentication{7})
                    return false;
                receive("https://fixture.invalid/saved", "agent", "Keep", 2);
                return true;
            }
            bool withSubscriptionAccount(const LocalNode& node,
                                         const std::function<void(std::string_view)>& receive) override {
                if (wrongAccount || node.authentication != ProtectedAuthentication{20})
                    return false;
                receive("User");
                return true;
            }
            std::optional<ProtectedAuthentication>
            protectAuthentication(const LocalNode& node, std::string_view user,
                                  std::string_view secret) override {
                ++seals;
                boundHost = node.host;
                if (failSeal || node.id != 2 || node.subscriptionId != 2 ||
                    user != "User" || secret != "new-secret")
                    return {};
                return ProtectedAuthentication{21};
            }
        };
        struct RefreshReader final : RemoteSourceReader {
            int calls{};
            RemoteReadResult readRemote(const RemoteSource& source, std::stop_token) override {
                ++calls;
                if (source.url != "https://fixture.invalid/saved" || source.userAgent != "agent")
                    return RemoteReadFailure::Unavailable;
                return std::string{
                    "proxies:\n- {name: Skip, type: http, server: skip.invalid, port: 80}\n"
                    "- {name: KeepNew, type: socks5, server: new.invalid, port: 81}\n"
                    "- {name: KeepOld, type: http, server: EDGE.invalid, port: 80, "
                    "username: User, password: new-secret}\n"
                    "- {name: KeepTail, type: http, server: tail.invalid, port: 82}\n"};
            }
        } reader;
        auto store = std::make_unique<RefreshStore>();
        auto& saved = *store;
        saved.data = {{3, 2}, {{2, "edge.invalid", 80, "A", true, {20}},
                               {3, "gone.invalid", 80, "B"}, {4, "other.invalid", 80, "C"}},
                      2, {}, {{2, "Work", 123, {7}}, {3, "Other", 234, {8}}}};
        saved.data.nodes[0].subscriptionId = 2;
        saved.data.nodes[1].subscriptionId = 2;
        saved.data.nodes[2].subscriptionId = 3;
        const auto original = saved.data;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const auto prepare = [&] { return catalog.prepareRefresh(2, {3, 2}, reader, {}); };
        saved.wrongSource = true;
        QCOMPARE(std::get<ErrorCode>(prepare()), ErrorCode::Unavailable);
        QCOMPARE(reader.calls, 0);
        saved.wrongSource = false;
        saved.wrongAccount = true;
        QCOMPARE(std::get<ErrorCode>(prepare()), ErrorCode::Unavailable);
        QVERIFY(!saved.seals);
        saved.wrongAccount = false;
        saved.failSeal = true;
        QCOMPARE(std::get<ErrorCode>(prepare()), ErrorCode::Unavailable);
        saved.failSeal = false;
        auto batch = std::get<LocalCatalog>(prepare());
        QVERIFY(saved.boundHost == "edge.invalid" && saved.seals == 2);
        QVERIFY(saved.data == original && !saved.writes);
        QVERIFY(batch.nodes.size() == 3 && batch.nodes.front().name == "KeepOld" &&
                batch.nodes.front().id == 2 && batch.nodes.front().favorite &&
                batch.nodes.front().authentication == ProtectedAuthentication{21} &&
                batch.nodes[1] == original.nodes.back() && batch.nodes.back().id == 5 &&
                batch.nodes.back().name == "KeepNew" && !batch.nodes.back().favorite);
        QVERIFY(catalog.saveRefresh(2, batch) == ErrorCode::InvalidInput);
        batch.subscriptions.front().updatedAtUtc = 345;
        auto forged = batch;
        forged.nodes[1].name = "Wrong group";
        QVERIFY(catalog.saveRefresh(2, forged) == ErrorCode::InvalidInput);
        forged = batch;
        forged.nodes.front().favorite = false;
        QVERIFY(catalog.saveRefresh(2, forged) == ErrorCode::InvalidInput);
        QVERIFY(catalog.save(batch) == ErrorCode::InvalidInput);
        QVERIFY(!catalog.saveRefresh(2, batch));
        QVERIFY(catalog.saveRefresh(2, batch) == ErrorCode::StaleCatalog);
        QVERIFY(saved.writes == 1 && saved.data.versions.catalogRevision == 4 &&
                saved.data.versions.runtimeRevision == 2 &&
                saved.data.subscriptions.back() == original.subscriptions.back());
    }

    void onlineSubscriptionIsBoundToItsGenerationAndBothVersions() {
        struct SourceStore final : LocalStore {
            int seals{};
            std::optional<ProtectedAuthentication>
            protectSubscriptionSource(std::uint64_t, std::string_view, std::string_view,
                                      std::string_view, std::uint32_t) override {
                ++seals;
                return ProtectedAuthentication{21};
            }
        };
        auto store = std::make_unique<SourceStore>();
        auto& saved = *store;
        saved.data = {{12, 7}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 81, "B"}}, 2};
        saved.data.nodes.front().subscriptionId = 2;
        saved.data.subscriptions = {{2, "Existing", 123, {7}}};
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const ManualCatalog::Time now{};
        const auto preview = [&](std::uint64_t generation) {
            return std::get<ManualPreview>(catalog.previewSubscription(
                "Next", {"https://fixture.invalid/list", "agent"},
                "proxies:\n- {name: Item, type: http, server: three.invalid, port: 82}\n",
                "", 500, now, {}, generation)).token;
        };
        for (auto generation : {0u, 10u}) {
            const auto online = preview(9);
            QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(online, now, 200, generation)),
                     ErrorCode::StaleRuntime);
            QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(online, now, 200, 9)),
                     ErrorCode::StaleCatalog);
        }
        QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(preview(0), now, 200, 9)),
                 ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(
                     preview(9), now + std::chrono::minutes(5), 200, 9)),
                 ErrorCode::StaleCatalog);
        const auto stale = preview(9);
        auto switched = catalog.current();
        switched.selected = 3;
        QVERIFY(!catalog.save(switched));
        // 选择推进运行版本。确认提交会立即清除订阅候选，旧令牌随后只能报告已失效。
        QVERIFY(catalog.check({12, 7}) == ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(stale, now, 200, 9)),
                 ErrorCode::StaleCatalog);
        QVERIFY(!saved.seals && saved.writes == 1);
        const auto sibling = preview(9);
        const auto next = std::get<LocalCatalog>(catalog.redeemSubscription(preview(9), now, 200, 9));
        QVERIFY(next.selected == 3 && next.subscriptions.size() == 2 &&
                next.subscriptions.front() == saved.data.subscriptions.front() &&
                next.subscriptions.back().updatedAtUtc == 200 && next.nodes.back().subscriptionId == 13);
        QVERIFY(!catalog.save(next));
        QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(sibling, now, 201, 9)),
                 ErrorCode::StaleCatalog);
        QVERIFY(saved.seals == 1 && saved.writes == 2 &&
                saved.data.versions.catalogRevision == 13 && saved.data.versions.runtimeRevision == 8);
    }

    void subscriptionRedemptionSealsTheBoundSourceOnceAndRequiresAnAtomicBatch() {
        struct SealedStore final : LocalStore {
            int seals{};
            std::size_t size = 2;
            std::optional<ProtectedAuthentication>
            protectSubscriptionSource(std::uint64_t id, std::string_view url,
                                      std::string_view agent, std::string_view filter,
                                      std::uint32_t limit) override {
                ++seals;
                if (id != 2 || url != "https://fixture.invalid/list?key=private" ||
                    agent != "test-agent" || filter != "Item" || limit != 2)
                    return {};
                if (size == 8194)
                    throw std::runtime_error("fixture source");
                return ProtectedAuthentication(size, 77);
            }
        };
        auto store = std::make_unique<SealedStore>();
        auto& memory = *store;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const ManualCatalog::Time now{};
        const auto preview = [&] {
            return std::get<ManualPreview>(
                       catalog.previewSubscription(
                           " Work ", {"https://fixture.invalid/list?key=private", "test-agent"},
                           "proxies:\n- {name: Item1, type: http, server: a, port: 80}\n"
                           "- {name: Item2, type: http, server: b, port: 80}\n",
                           "Item", 2, now, {}))
                .token;
        };
        const auto expired = preview();
        QCOMPARE(std::get<ErrorCode>(
                     catalog.redeemSubscription(expired, now + std::chrono::minutes(5), 123)),
                 ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(preview(), now, 0)),
                 ErrorCode::Unavailable);
        QVERIFY(!memory.seals && !memory.writes);
        for (auto size : {0u, 8193u, 8194u}) {
            memory.size = size;
            const auto token = preview();
            QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(token, now, 123)),
                     ErrorCode::Unavailable);
            QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(token, now, 123)),
                     ErrorCode::StaleCatalog);
        }
        memory.size = 8192;
        const auto ready = preview();
        auto candidate = std::get<LocalCatalog>(
            catalog.redeemSubscription(ready, now + std::chrono::seconds(299), 123));
        QVERIFY(memory.seals == 4 && !memory.writes && !candidate.selected);
        QVERIFY(candidate.nodes.size() == 2 && candidate.nodes.back().id == 3 &&
                candidate.nodes.back().subscriptionId == 2 && candidate.subscriptions.size() == 1);
        const auto& group = candidate.subscriptions.front();
        QVERIFY(group.id == 2 && group.name == "Work" && group.updatedAtUtc == 123 &&
                group.protectedSource == ProtectedAuthentication(8192, 77));
        QCOMPARE(std::get<ErrorCode>(catalog.redeemSubscription(ready, now, 123)),
                 ErrorCode::StaleCatalog);
        candidate.selected = 3;
        QVERIFY(catalog.save(candidate) == ErrorCode::InvalidInput);
        candidate.selected = 2;
        auto invalid = candidate;
        invalid.nodes.back().subscriptionId = 0;
        QVERIFY(catalog.save(invalid) == ErrorCode::InvalidInput);
        invalid = candidate;
        invalid.nodes.back().id = 4;
        QVERIFY(catalog.save(invalid) == ErrorCode::InvalidInput);
        QVERIFY(!catalog.save(candidate));
        QVERIFY(memory.writes == 1 && memory.data.versions.catalogRevision == 2 &&
                memory.data.versions.runtimeRevision == 2);
        QVERIFY(catalog.checkSubscription(" WORK ", now) == ErrorCode::Conflict);
        invalid = catalog.current();
        invalid.nodes.front().subscriptionId = 0;
        QVERIFY(catalog.save(invalid) == ErrorCode::InvalidInput);
        invalid = catalog.current();
        invalid.subscriptions.front().name = "Replaced";
        QVERIFY(catalog.save(invalid) == ErrorCode::InvalidInput);
        QCOMPARE(memory.writes, 1);
    }

    void deleteOnlyConfirmedSubscriptionAndRetireItsNodeIds() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{4, 2},
                       {{2, "a.invalid", 80, "A"},
                        {8, "manual.invalid", 80, "B", true},
                        {9, "c.invalid", 80, "C"}},
                       9,
                       {},
                       {{2, "First", 123, {1}}}};
        memory.data.nodes.front().subscriptionId = memory.data.nodes.back().subscriptionId = 2;
        const auto before = memory.data;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        QCOMPARE(std::get<ErrorCode>(catalog.prepareSubscriptionDeletion(2, {3, 2})),
                 ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.prepareSubscriptionDeletion(2, {4, 1})),
                 ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.prepareSubscriptionDeletion(3, {4, 2})),
                 ErrorCode::InvalidInput);
        const auto preview = [&] {
            return std::get<ManualPreview>(catalog.preview("new.invalid", 80, "New", {})).token;
        };
        const auto stale = preview();
        const auto next =
            std::get<LocalCatalog>(catalog.prepareSubscriptionDeletion(2, before.versions));
        QVERIFY(!next.selected && next.subscriptions.empty() && next.nodes.size() == 1 &&
                next.nodes.front() == before.nodes[1] && next.highestRemovedNodeId == 9);
        QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
        auto mixed = next;
        mixed.selected = 8;
        QVERIFY(catalog.saveSubscriptionDeletion(2, mixed) == ErrorCode::InvalidInput);
        mixed = next;
        mixed.nodes.front().favorite = false;
        QVERIFY(catalog.saveSubscriptionDeletion(2, mixed) == ErrorCode::InvalidInput);
        QVERIFY(!memory.writes && catalog.current() == before);
        QVERIFY(!catalog.saveSubscriptionDeletion(2, next));
        QVERIFY(memory.writes == 1 && (memory.data.versions == CatalogVersions{5, 3}) &&
                !memory.data.selected && !catalog.redeem(stale, {}));
        QVERIFY(!catalog.load());
        auto appended = catalog.current();
        const auto node = catalog.redeem(preview(), {});
        QVERIFY(node && node->id == 10);
        appended.nodes.push_back(*node);
        QVERIFY(!catalog.save(appended) && !catalog.load() && !catalog.current().selected);
        QVERIFY(memory.writes == 2 && (memory.data.versions == CatalogVersions{6, 3}));
    }

    void subscriptionReloadRejectsOrphansDuplicatesAndInvalidProtectedSources() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{3, 2},
                       {{2, "a", 80, "A"}, {3, "b", 80, "B"}, {4, "c", 80, "C"}},
                       2,
                       {},
                       {{2, "First", 123, {1}}, {3, "Second", 123, {2}}}};
        memory.data.nodes[0].subscriptionId = 2;
        memory.data.nodes[1].subscriptionId = 2;
        memory.data.nodes[2].subscriptionId = 3;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const auto original = catalog.current();
        for (const auto& bad :
             std::vector<LocalSubscription>{{1, "Second", 123, {1}},
                                            {2, "Second", 123, {1}},
                                            {4, "Second", 123, {1}},
                                            {3, "first", 123, {1}},
                                            {3, "Local", 123, {1}},
                                            {3, "  Second", 123, {1}},
                                            {3, "Second", 0, {1}},
                                            {3, "Second", 253402300800ULL, {1}},
                                            {3, "Second", 123, {}},
                                            {3, "Second", 123, ProtectedAuthentication(8193, 2)}}) {
            memory.data.subscriptions.back() = bad;
            QVERIFY(catalog.load() == ErrorCode::Unavailable);
            QVERIFY(catalog.current() == original);
        }
        memory.data = original;
        memory.data.nodes.back().subscriptionId = 0;
        QVERIFY(catalog.load() == ErrorCode::Unavailable);
        memory.data = original;
        memory.data.nodes.front().subscriptionId = 999;
        QVERIFY(catalog.load() == ErrorCode::Unavailable);
        memory.data = original;
        memory.data.nodes.front().subscriptionId = 3;
        QVERIFY(catalog.load() == ErrorCode::Unavailable);
        memory.data = original;
        memory.data.nodes.back().id = maxIssuedNodeId(3) + 1;
        QVERIFY(catalog.load() == ErrorCode::Unavailable);
        QVERIFY(catalog.current() == original && !memory.writes);
    }

    void subscriptionFilteringPreservesOrderAndAssignsDistinctProtectedBindings() {
        struct AuthStore final : LocalStore {
            std::vector<LocalNode> bound;
            std::optional<ProtectedAuthentication>
            protectAuthentication(const LocalNode& node, std::string_view user,
                                  std::string_view password) override {
                bound.push_back(node);
                if (node.vless ? (!user.empty() || password.size() != 36)
                               : (user != "user" || password != "test-password"))
                    return {};
                return ProtectedAuthentication{1, 2};
            }
        };
        auto store = std::make_unique<AuthStore>();
        auto& memory = *store;
        memory.data = {{4, 2}, {{2, "old.invalid", 80, "Local"}}, 2};
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const ManualCatalog::Time now{};
        const std::string body = "proxies:\n"
                                 "- {name: lower, type: http, server: ignored, port: 80}\n"
                                 "- {name: A1, type: socks5, server: first, port: 1080, username: "
                                 "user, password: test-password}\n"
                                 "- {name: a2, type: http, server: skipped, port: 80}\n"
                                 "- {name: B-A, type: vless, server: second, port: 443, tls: true, "
                                 "flow: xtls-rprx-vision, "
                                 "uuid: e3ad4f94-d093-4f09-a89f-4a6ac2526ede}\n"
                                 "- {name: A3, type: http, server: after-limit, port: 80}\n";
        const RemoteSource source{"https://fixture.invalid/sub?token=fixture", "fixture-agent"};
        const auto preview = [&](std::string input, std::string filter) {
            return catalog.previewSubscription("  Work  ", source, std::move(input),
                                               std::move(filter), 2, now, {});
        };
        QCOMPARE(std::get<ErrorCode>(preview(body + "- {name: Invalid}\n", "A")),
                 ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(preview(body, "none")), ErrorCode::InvalidInput);
        QVERIFY(memory.bound.empty());
        const auto plan = std::get<ManualPreview>(preview(body, "A"));
        QVERIFY((plan.token >> 62) == 3 && plan.name == "Work" && plan.nodeCount == 2 &&
                !plan.ruleCount && !plan.sizeBytes);
        QVERIFY(memory.bound.size() == 2 && memory.bound[0].id == 5 && memory.bound[1].id == 6);
        QVERIFY(memory.bound[0].host == "first" &&
                memory.bound[0].passwordProtocol == LocalPasswordProtocol::Socks5);
        QVERIFY(memory.bound[1].host == "second" && memory.bound[1].vless &&
                memory.bound[1].vless->tls && memory.bound[1].vless->vision);
        QVERIFY(!catalog.redeem(plan.token, now));
        QVERIFY(!catalog.redeemProfile(plan.token, now, 123));
        QVERIFY(catalog.discard(plan.token, now) && !catalog.discard(plan.token, now));
        QVERIFY(memory.writes == 0 && catalog.current() == memory.data);
    }

    void subscriptionCandidatesShareSlotsAndExpireOnTimeOrVersionChange() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{3, 2}, {{2, "a.invalid", 80, "A"}, {3, "b.invalid", 80, "B"}}, 2};
        ManualCatalog catalog(std::move(store));
        const ManualCatalog::Time now{};
        const auto create = [&](ManualCatalog::Time time) {
            return catalog.previewSubscription(
                "", {"https://fixture.invalid/list"},
                "proxies:\n- {name: A, type: http, server: x, port: 80}", "", 500, time, {});
        };
        QCOMPARE(std::get<ErrorCode>(create(now)), ErrorCode::Unavailable);
        QVERIFY(!catalog.load());
        const auto first = std::get<ManualPreview>(create(now));
        const auto second = std::get<ManualPreview>(create(now));
        QVERIFY(first.name == "Subscription 1" && second.name == "Subscription 2");
        QVERIFY(catalog.discard(first.token, now + std::chrono::seconds(299)));
        QVERIFY(!catalog.discard(second.token, now + std::chrono::minutes(5)));
        for (int i = 0; i < 32; ++i)
            QVERIFY(std::holds_alternative<ManualPreview>(create(now)));
        QCOMPARE(std::get<ErrorCode>(catalog.previewProfile("Work", "MATCH,PROXY", now)),
                 ErrorCode::Busy);
        QCOMPARE(std::get<ErrorCode>(create(now)), ErrorCode::Busy);
        const auto refreshed = std::get<ManualPreview>(create(now + std::chrono::minutes(5)));
        catalog.discardPreviews();
        QVERIFY(!catalog.discard(refreshed.token, now + std::chrono::minutes(5)));
        const auto pending = std::get<ManualPreview>(create(now));
        QVERIFY(memory.writes == 0);
        auto changed = catalog.current();
        changed.selected = 3;
        QVERIFY(!catalog.save(changed));
        QVERIFY(!catalog.discard(pending.token, now));
        const auto stale = std::get<ManualPreview>(create(now));
        changed = catalog.current();
        changed.nodes.front().favorite = true;
        QVERIFY(!catalog.save(changed));
        QVERIFY(!catalog.discard(stale.token, now));
        QCOMPARE(memory.writes, 2);
    }

    void subscriptionCancellationAndProtectionFailureCannotLeaveAPreview() {
        struct AuthStore final : LocalStore {
            std::stop_source cancel;
            int calls{};
            std::optional<ProtectedAuthentication>
            protectAuthentication(const LocalNode&, std::string_view, std::string_view) override {
                if (++calls == 1)
                    return {};
                cancel.request_stop();
                return ProtectedAuthentication{1};
            }
        };
        auto store = std::make_unique<AuthStore>();
        auto& memory = *store;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const auto preview = [&](std::string name, std::uint32_t limit) {
            return catalog.previewSubscription(std::move(name), {"https://fixture.invalid/list"},
                                               "proxies:\n- {name: A, type: http, server: x, port: "
                                               "80, username: user, password: pw}",
                                               "", limit, {}, memory.cancel.get_token());
        };
        QCOMPARE(std::get<ErrorCode>(preview("Local", 1)), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(preview("", 0)), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(preview("", 501)), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(preview("", 1)), ErrorCode::Unavailable);
        QCOMPARE(std::get<ErrorCode>(preview("", 1)), ErrorCode::Cancelled);
        QCOMPARE(std::get<ErrorCode>(preview("", 1)), ErrorCode::Cancelled);
        QVERIFY(memory.calls == 2 && !memory.writes && catalog.current().nodes.empty());
        for (int i = 0; i < 32; ++i)
            QVERIFY(std::holds_alternative<ManualPreview>(
                catalog.previewProfile("Other", "MATCH,DIRECT", {})));
    }

    void remoteProfileNamePreflightDoesNotReserveSlotsOrBypassTheFinalCheck() {
        const ManualCatalog::Time now{};
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        ManualCatalog catalog(std::move(store));
        const auto check = [&](std::string_view name) {
            return catalog.checkProfileName(name, now);
        };
        QCOMPARE(std::get<ErrorCode>(check("Work")), ErrorCode::Unavailable);
        QVERIFY(!catalog.load());
        QCOMPARE(std::get<ErrorCode>(check("default.conf")), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(check("../Work")), ErrorCode::InvalidInput);
        for (int i = 0; i < 64; ++i)
            QVERIFY(std::get<std::string>(check("　Work.CONF ")) == "Work.conf");
        QVERIFY(memory.writes == 0 && catalog.current().profiles.empty());
        const auto ready =
            std::get<ManualPreview>(catalog.previewProfile("Work", "MATCH,DIRECT", now));
        auto candidate = catalog.current();
        const auto profile = catalog.redeemProfile(ready.token, now, 123);
        QVERIFY(profile);
        candidate.profiles.push_back(*profile);
        QVERIFY(!catalog.save(candidate));
        QCOMPARE(std::get<ErrorCode>(check("work")), ErrorCode::Conflict);
        QCOMPARE(std::get<ErrorCode>(catalog.previewProfile("work", "MATCH,PROXY", now)),
                 ErrorCode::Conflict);
        QCOMPARE(memory.writes, 1);
    }

    void remoteInputIsBoundedBeforeReaderReceivesTheSource() {
        RemoteReader reader;
        const auto invalid = [&](const RemoteSource& source) {
            return readRemoteSource(reader, source, {}) ==
                   RemoteReadResult{RemoteReadFailure::InvalidInput};
        };
        for (const auto* url :
             {"", "http://fixture.invalid", "file:///fixture", "https://", "https:///file",
              "https://?token", "https://me@fixture.invalid", "https://fixture.invalid/#",
              "https://fixture.invalid/a b", "https://fixture.invalid/\\path",
              "https://fixture.invalid/\r\n", "https://fixture.invalid/\x7f",
              "https://fixture.invalid/\xc2\x80", "https://fixture.invalid/\xc0\x80",
              "https://fixture.invalid/\xe4", "https://fixture.invalid/\xe0\x80\x80",
              "https://fixture.invalid/\xed\xa0\x80", "https://fixture.invalid/\xf4\x90\x80\x80"})
            QVERIFY(invalid({url}));
        const std::string base = "https://fixture.invalid/";
        QVERIFY(invalid({base + '\0' + "tail"}));
        for (const auto* agent : {"\r\nInjected: value", "\t", "\x7f", "非 ASCII"})
            QVERIFY(invalid({base, agent}));
        QVERIFY(invalid({base, std::string{"a\0b", 3}}));
        RemoteSource source{"HtTpS://fixture.invalid/订阅?tag=@local", std::string(256, '~')};
        source.url.resize(4096, 'a');
        QVERIFY(invalid({source.url + "x", source.userAgent}));
        QVERIFY(invalid({source.url, source.userAgent + "x"}));
        QCOMPARE(reader.calls, 0);
        std::stop_source control;
        QVERIFY(readRemoteSource(reader, source, control.get_token()) == reader.result);
        QVERIFY(reader.received.url == source.url && reader.received.userAgent == source.userAgent);
        QVERIFY(reader.observed == control.get_token());
        QCOMPARE(reader.calls, 1);
    }

    void remoteReadReturnsOnlyCompleteBoundedBytesOrOneFailure() {
        RemoteReader reader;
        const RemoteSource source{"https://fixture.invalid/rules"};
        const auto read = [&] { return readRemoteSource(reader, source, {}); };
        for (auto size : {1024 * 1024 - 1, 1024 * 1024}) {
            reader.result = std::string(size, '\0');
            QVERIFY(read() == reader.result);
        }
        reader.result = std::string(1024 * 1024 + 1, 'x');
        QCOMPARE(std::get<RemoteReadFailure>(read()), RemoteReadFailure::TooLarge);
        for (auto error : {RemoteReadFailure::InvalidInput, RemoteReadFailure::Unauthorized,
                           RemoteReadFailure::Expired, RemoteReadFailure::TooLarge,
                           RemoteReadFailure::Cancelled, RemoteReadFailure::Unavailable}) {
            reader.result = error;
            QCOMPARE(std::get<RemoteReadFailure>(read()), error);
        }
        reader.throwOnRead = true;
        QCOMPARE(std::get<RemoteReadFailure>(read()), RemoteReadFailure::Unavailable);
        QCOMPARE(reader.calls, 10);
    }

    void remoteCancellationSkipsDispatchOrDiscardsALateResult() {
        for (int mode = 0; mode < 3; ++mode) {
            RemoteReader reader;
            std::stop_source cancel;
            reader.cancel = &cancel;
            if (mode == 1)
                reader.result = RemoteReadFailure::Expired;
            reader.throwOnRead = mode == 2;
            const auto read = [&] {
                return readRemoteSource(reader, {"https://fixture.invalid/list"},
                                        cancel.get_token());
            };
            QCOMPARE(std::get<RemoteReadFailure>(read()), RemoteReadFailure::Cancelled);
            // 第二次调用在入端口前已取消，不能再启动读取。
            QCOMPARE(std::get<RemoteReadFailure>(read()), RemoteReadFailure::Cancelled);
            QCOMPARE(reader.calls, 1);
        }
    }

    void profileFileReaderValidatesTheBoundPurposeFilenameAndEntireRuleSet() {
        struct Reader final : LocalFileReader {
            int ordinaryCalls{};
            int profileCalls{};
            ProfileFileResult result = ProfileFileContent{"Rules.CONF", "MATCH,DIRECT\r\n"};
            std::stop_source cancel;
            bool throwOnRead{};
            bool cancelDuringRead{};
            SourceContent readFile(AuthorizedFileRead, std::stop_token) override {
                ++ordinaryCalls;
                return ReadFailure::Unavailable;
            }
            ProfileFileResult readProfileFile(AuthorizedFileRead request,
                                              std::stop_token) override {
                ++profileCalls;
                if (request.instance != 88 || request.token.value != 9 ||
                    request.purpose != ImportFilePurpose::RoutingProfile)
                    return ReadFailure::Unauthorized;
                if (throwOnRead)
                    throw std::runtime_error("fixture path");
                if (cancelDuringRead)
                    cancel.request_stop();
                return result;
            }
        } reader;
        const auto read = [&](std::uint64_t token = 9, std::uint64_t instance = 88,
                              ImportFilePurpose purpose = ImportFilePurpose::RoutingProfile) {
            return readImportProfileFile(reader, {{token}, instance, purpose},
                                         reader.cancel.get_token());
        };
        QCOMPARE(std::get<ReadFailure>(read(0)), ReadFailure::Unauthorized);
        QCOMPARE(std::get<ReadFailure>(read(9, 0)), ReadFailure::Unauthorized);
        QCOMPARE(std::get<ReadFailure>(read(9, 88, ImportFilePurpose::NodeList)),
                 ReadFailure::Unauthorized);
        QCOMPARE(reader.profileCalls, 0);
        QVERIFY(read() == reader.result);
        for (const auto* bad : {"", "Rules", ".conf", "default.conf", "x.conf.bak", "x.conf ",
                                "A\n.conf", "C:\\x.conf", "/tmp/x.conf", "A\xff.conf"}) {
            reader.result = ProfileFileContent{bad, "MATCH,PROXY"};
            QCOMPARE(std::get<ReadFailure>(read()), ReadFailure::InvalidInput);
        }
        for (const auto* bad : {"", "MATCH,UNKNOWN", "DOMAIN,test,DIRECT",
                                "MATCH,DIRECT\n[Proxy]\nname=test", "[{\"name\":\"Node\"}]"}) {
            reader.result = ProfileFileContent{"A.conf", bad};
            QCOMPARE(std::get<ReadFailure>(read()), ReadFailure::InvalidInput);
        }
        reader.result = ProfileFileContent{"A.conf", std::string(32769, 'x')};
        QCOMPARE(std::get<ReadFailure>(read()), ReadFailure::TooLarge);
        reader.result = ReadFailure::Expired;
        QCOMPARE(std::get<ReadFailure>(read()), ReadFailure::Expired);
        reader.throwOnRead = true;
        QCOMPARE(std::get<ReadFailure>(read()), ReadFailure::Unavailable);
        reader.throwOnRead = false;
        reader.result = ProfileFileContent{"A.conf", "MATCH,PROXY"};
        const auto calls = reader.profileCalls;
        reader.cancelDuringRead = true;
        QCOMPARE(std::get<ReadFailure>(read()), ReadFailure::Cancelled);
        QCOMPARE(std::get<ReadFailure>(read()), ReadFailure::Cancelled);
        QCOMPARE(reader.profileCalls, calls + 2);
        QCOMPARE(reader.ordinaryCalls, 0);
    }

    void profileCandidatesExpireAreSingleUseAndShareTheManualLimit() {
        const ManualCatalog::Time now{};
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        ManualCatalog catalog(std::move(store));
        const auto create = [&] {
            return catalog.previewProfile("  Example  ", "MATCH,PROXY\n", now);
        };
        QCOMPARE(std::get<ErrorCode>(create()), ErrorCode::Unavailable);
        QVERIFY(!catalog.load());
        const auto manual = std::get<ManualPreview>(catalog.preview("a.example", 80, "", now));
        const auto profile = std::get<ManualPreview>(create());
        QVERIFY((manual.token >> 62) == 0 && (profile.token >> 62) == 1);
        QVERIFY(profile.name == "Example.conf" && profile.ruleCount == 1 &&
                profile.sizeBytes == 12);
        QVERIFY(!catalog.redeem(profile.token, now));
        QVERIFY(!catalog.redeemProfile(manual.token, now, 123));
        QVERIFY(catalog.discard(manual.token, now));
        const auto value =
            catalog.redeemProfile(profile.token, now + std::chrono::seconds(299), 123);
        const LocalRoutingProfile expected{2, "Example.conf", "MATCH,PROXY\n", 123};
        QVERIFY(value == expected);
        QVERIFY(!catalog.redeemProfile(profile.token, now, 124));
        const auto cancel = std::get<ManualPreview>(create());
        QVERIFY(catalog.discard(cancel.token, now));
        QVERIFY(!catalog.redeemProfile(cancel.token, now, 123));
        const auto expires = std::get<ManualPreview>(create());
        QVERIFY(!catalog.redeemProfile(expires.token, now + std::chrono::minutes(5), 123));
        for (int i = 0; i < 32; ++i)
            QVERIFY(std::holds_alternative<ManualPreview>(create()));
        QCOMPARE(std::get<ErrorCode>(catalog.preview("a.example", 80, "", now)), ErrorCode::Busy);
        QVERIFY(std::holds_alternative<ManualPreview>(
            catalog.preview("a.example", 80, "", now + std::chrono::minutes(5))));
        QVERIFY(memory.writes == 0 && memory.data.profiles.empty());
    }

    void modeChangesOnlyAdvanceRuntimeAndRequireTheirOwnReceipt() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{4, 2}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 81, "B"}},
                       2, {{4, "Work.conf", "MATCH,DIRECT", 123}}};
        const auto before = memory.data;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        auto next = before;
        for (auto mode : {static_cast<ControlMode>(-1), static_cast<ControlMode>(99)}) {
            next.routeMode = mode;
            memory.data = next;
            QVERIFY(catalog.load() == ErrorCode::Unavailable && catalog.current() == before);
            QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
        }
        memory.data = before;
        next.routeMode = ControlMode::Global;
        auto mixed = next;
        mixed.activeProfileId = 4;
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput);
        mixed = next;
        mixed.defaultProfileId = 4;
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput);
        mixed = next;
        mixed.selected = 3;
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput);
        mixed = next;
        mixed.nodes.front().favorite = true;
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput && !memory.writes);
        memory.outcome = CommitState::Unknown;
        QVERIFY(catalog.save(next) == ErrorCode::Unconfirmed && catalog.save(next) == ErrorCode::Unconfirmed);
        ++next.versions.runtimeRevision;
        QVERIFY(memory.writes == 1 && memory.receipt && !memory.receipt->write.changeId.empty() &&
                memory.receipt->write.expected == before.versions &&
                memory.receipt->write.proposed == next.versions && catalog.current() == before);
        memory.receipt->state = CommitState::Committed;
        memory.data = next;
        QCOMPARE(catalog.reconcile(), CommitState::Committed);
        QVERIFY(catalog.current() == next && catalog.save(before) == ErrorCode::StaleRuntime &&
                memory.writes == 1);
        memory.outcome = CommitState::Committed;
        next.routeMode = ControlMode::Rule;
        QVERIFY(!catalog.save(next));
        ++next.versions.runtimeRevision;
        QVERIFY(catalog.current() == next && memory.data == next && memory.writes == 2);
        next.routeMode = ControlMode::Direct;
        QVERIFY(!catalog.save(next));
        ++next.versions.runtimeRevision;
        QVERIFY(!catalog.load() && catalog.current() == next && memory.data == next && memory.writes == 3);
        next.selected = 3;
        QVERIFY(!catalog.save(next));
        ++next.versions.runtimeRevision;
        QVERIFY(catalog.current() == next && memory.data == next && memory.writes == 4);
    }

    void defaultReferenceOnlyAdvancesTheCatalogAndTracksConfirmedPlanVersions() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{4, 2}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 81, "B"}},
                       2, {{4, "Work.conf", "MATCH,DIRECT", 123}}};
        const auto before = memory.data;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load() && catalog.samePlanRevision(4) && !catalog.samePlanRevision(3));
        auto next = before;
        for (auto id : {0u, 2u, 5u}) {
            next.defaultProfileId = id;
            memory.data = next;
            QVERIFY(catalog.load() == ErrorCode::Unavailable && catalog.current() == before);
            QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
        }
        memory.data = before;
        next.defaultProfileId = 4;
        auto mixed = next;
        mixed.activeProfileId = 4;
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput);
        mixed = next;
        mixed.selected = 3;
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput);
        mixed = next;
        mixed.profiles.front().rules = "MATCH,REJECT";
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput);
        QVERIFY(!memory.writes);
        memory.outcome = CommitState::Unknown;
        QVERIFY(catalog.save(next) == ErrorCode::Unconfirmed && !catalog.samePlanRevision(4));
        ++next.versions.catalogRevision;
        QVERIFY(memory.receipt && memory.receipt->write.expected == before.versions &&
                memory.receipt->write.proposed == next.versions && catalog.current() == before);
        memory.data = next;
        memory.receipt->state = CommitState::Committed;
        QCOMPARE(catalog.reconcile(), CommitState::Committed);
        QVERIFY(memory.writes == 1 && catalog.current() == next && catalog.samePlanRevision(4) &&
                catalog.samePlanRevision(5) && !catalog.samePlanRevision(6));
        memory.outcome = CommitState::Committed;
        next.defaultProfileId = 1;
        QVERIFY(!catalog.save(next));
        ++next.versions.catalogRevision;
        QVERIFY(memory.data == next && catalog.samePlanRevision(4) && catalog.samePlanRevision(6));
        next.selected = 3;
        QVERIFY(!catalog.save(next));
        ++next.versions.runtimeRevision;
        QVERIFY(memory.data == next && catalog.samePlanRevision(4));
        next.activeProfileId = 4;
        QVERIFY(!catalog.save(next));
        ++next.versions.runtimeRevision;
        QVERIFY(memory.data == next && !catalog.samePlanRevision(5) && catalog.samePlanRevision(6));
        next.defaultProfileId = 4;
        QVERIFY(!catalog.save(next));
        ++next.versions.catalogRevision;
        QVERIFY(catalog.samePlanRevision(6));
        next.nodes.front().favorite = true;
        QVERIFY(!catalog.save(next));
        QVERIFY(!catalog.samePlanRevision(6) && !catalog.samePlanRevision(7) &&
                catalog.samePlanRevision(8));
    }

    void profileActivationChangesOnlyItsRuntimeReferenceAndRecoversByWriteId() {
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        memory.data = {{4, 2}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 81, "B"}},
                       2, {{4, "Work.conf", "MATCH,DIRECT", 123}}};
        const auto before = memory.data;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        auto next = before;
        for (const auto invalid : {0u, 2u, 5u}) {
            next.activeProfileId = invalid;
            QVERIFY(catalog.save(next) == ErrorCode::InvalidInput);
            memory.data = next;
            QVERIFY(catalog.load() == ErrorCode::Unavailable && catalog.current() == before);
        }
        memory.data = before;
        next.activeProfileId = 4;
        auto mixed = next;
        mixed.selected = 3;
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput);
        mixed = next;
        mixed.nodes.front().favorite = true;
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput);
        mixed = next;
        mixed.profiles.front().rules = "MATCH,PROXY";
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput);
        QVERIFY(!memory.writes && catalog.current() == before);
        memory.outcome = CommitState::Unknown;
        QVERIFY(catalog.save(next) == ErrorCode::Unconfirmed);
        QVERIFY(catalog.save(next) == ErrorCode::Unconfirmed && catalog.current() == before);
        ++next.versions.runtimeRevision;
        QVERIFY(memory.receipt && !memory.receipt->write.changeId.empty() &&
                memory.receipt->write.expected == before.versions &&
                memory.receipt->write.proposed == next.versions);
        const auto id = memory.receipt->write.changeId;
        memory.receipt->state = CommitState::Committed;
        memory.receipt->write.changeId += "-other";
        QCOMPARE(catalog.reconcile(), CommitState::Unknown);
        memory.receipt->write.changeId = id;
        memory.data = next;
        QCOMPARE(catalog.reconcile(), CommitState::Committed);
        QVERIFY(catalog.verifyPublication(next.versions) && catalog.current() == next &&
                memory.writes == 1 && !catalog.load());
        QVERIFY(catalog.save(before) == ErrorCode::StaleRuntime);
        memory.outcome = CommitState::Committed;
        next.activeProfileId = 1;
        QVERIFY(!catalog.save(next));
        ++next.versions.runtimeRevision;
        QVERIFY(memory.data == next && memory.writes == 2 && !catalog.load());
    }

    void profileAppendAndStartupRejectInvalidRowsAndChangesToExistingData() {
        const ManualCatalog::Time now{};
        auto store = std::make_unique<LocalStore>();
        auto& memory = *store;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const auto create = [&](std::string name, std::string rules = "MATCH,DIRECT") {
            return catalog.previewProfile(std::move(name), std::move(rules), now);
        };
        QCOMPARE(std::get<ErrorCode>(create("default")), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(create("A", "MATCH,BAD")), ErrorCode::InvalidInput);
        const auto preview = std::get<ManualPreview>(create("A"));
        const auto stale = std::get<ManualPreview>(create("B"));
        const auto profile = catalog.redeemProfile(preview.token, now, 123);
        QVERIFY(profile);
        auto candidate = catalog.current();
        candidate.profiles.push_back(*profile);
        auto mixed = candidate;
        mixed.nodes.push_back({2, "host", 80, "A"});
        mixed.selected = 2;
        QVERIFY(catalog.save(mixed) == ErrorCode::InvalidInput);
        QVERIFY(!catalog.save(candidate));
        QVERIFY(!catalog.redeemProfile(stale.token, now, 123));
        QVERIFY((catalog.current().versions == CatalogVersions{2, 1}));
        QCOMPARE(std::get<ErrorCode>(create("a.CONF")), ErrorCode::Conflict);
        auto modified = catalog.current();
        modified.profiles.front().name = "B.conf";
        QVERIFY(catalog.save(modified) == ErrorCode::InvalidInput);
        modified.profiles.clear();
        QVERIFY(catalog.save(modified) == ErrorCode::InvalidInput);
        QVERIFY(memory.writes == 1 && !catalog.load());
        const auto confirmed = catalog.current();
        for (const auto& bad :
             std::vector<LocalRoutingProfile>{{1, "A.conf", "MATCH,DIRECT", 123},
                                              {3, "A.conf", "MATCH,DIRECT", 123},
                                              {2, "A.conf", "MATCH,DIRECT", 0},
                                              {2, "A.conf", "MATCH,DIRECT", 253402300800ULL},
                                              {2, "A", "MATCH,DIRECT", 123},
                                              {2, "default.conf", "MATCH,DIRECT", 123},
                                              {2, "A.conf", "INVALID", 123}}) {
            memory.data.profiles.front() = bad;
            QVERIFY(catalog.load() == ErrorCode::Unavailable);
            QVERIFY(catalog.current() == confirmed);
        }
        memory.data = confirmed;
        memory.data.versions.catalogRevision = 3;
        memory.data.profiles.push_back({3, "a.conf", "MATCH,PROXY", 123});
        QVERIFY(catalog.load() == ErrorCode::Unavailable);
        memory.data = confirmed;
        while (memory.data.profiles.size() < maxLocalProfiles) {
            const auto id = ++memory.data.versions.catalogRevision;
            memory.data.profiles.push_back({id, std::to_string(id) + ".conf", "MATCH,PROXY", 123});
        }
        QVERIFY(!catalog.load());
        QCOMPARE(std::get<ErrorCode>(create("next")), ErrorCode::Busy);
        memory.data.profiles.push_back(
            {++memory.data.versions.catalogRevision, "extra.conf", "MATCH,PROXY", 123});
        QVERIFY(catalog.load() == ErrorCode::Unavailable);
    }

    void exportAcceptsOnlyACompleteVerifiedReceipt() {
        struct Sink final : NodeListExportWriter {
            int calls{};
            ExportOutcome outcome = ExportReceipt{1, 80};
            bool shouldThrow{};
            bool cancelled{};
            ExportOutcome writeNodeList(AuthorizedExport request,
                                        std::span<const PublicExportNode> nodes,
                                        std::stop_token stop) override {
                ++calls;
                cancelled = stop.stop_requested();
                if (shouldThrow)
                    throw std::runtime_error("secret fixture");
                if (request.instance != 8 || request.token.value != 9 || nodes.size() != 1 ||
                    nodes[0].protocol != "HTTP")
                    return ExportFailure::InvalidInput;
                return outcome;
            }
        } sink;
        const AuthorizedExport target{{9}, 8};
        std::vector<PublicExportNode> data{{"One", "HTTP", "Local"}};
        const auto good = exportNodeList(sink, target, data, {});
        QCOMPARE(std::get<ExportReceipt>(good).bytes, 80u);
        QVERIFY(std::holds_alternative<ErrorCode>(exportNodeList(sink, {{}, 8}, data, {})));
        QVERIFY(std::holds_alternative<ErrorCode>(exportNodeList(sink, target, {}, {})));
        auto invalid = data;
        invalid[0].protocol = "address";
        QVERIFY(std::holds_alternative<ErrorCode>(exportNodeList(sink, target, invalid, {})));
        invalid.assign(501, data[0]);
        QVERIFY(std::holds_alternative<ErrorCode>(exportNodeList(sink, target, invalid, {})));
        QCOMPARE(sink.calls, 1);
        for (auto receipt :
             {ExportReceipt{1, 0}, ExportReceipt{2, 80}, ExportReceipt{1, 1048577}}) {
            sink.outcome = receipt;
            QCOMPARE(std::get<ErrorCode>(exportNodeList(sink, target, data, {})),
                     ErrorCode::Unconfirmed);
        }
        std::stop_source cancel;
        cancel.request_stop();
        sink.outcome = ExportFailure::Cancelled;
        QCOMPARE(std::get<ErrorCode>(exportNodeList(sink, target, data, cancel.get_token())),
                 ErrorCode::Cancelled);
        QVERIFY(sink.cancelled);
        sink.shouldThrow = true;
        QCOMPARE(std::get<ErrorCode>(exportNodeList(sink, target, data, {})),
                 ErrorCode::Unconfirmed);
    }

    void simulatedReceptionUsesIndependentValidatedSamplesWithoutExternalPorts() {
        const DemoNodeList expected{{"Local 01", "SOCKS5", ""}, {"Local 02", "HTTP", ""}};
        auto sample = demoListSample();
        QVERIFY(sample && *sample == expected);
        sample->front().name.clear();
        const auto repeated = demoListSample();
        QVERIFY(repeated && *repeated == expected);
        const DemoListCatalog::Time now{};
        DemoListCatalog catalog;
        QVERIFY(!catalog.preview(*sample, DemoPolicy::Skip, now));
        const auto plan = catalog.preview(*repeated, DemoPolicy::Skip, now);
        QVERIFY(plan && plan->count == 2 && plan->added == 2);
        QVERIFY(catalog.discard(plan->token, now));
        QVERIFY(!catalog.commit(plan->token, now) && catalog.nodes().empty());
    }

    void repeatedSimulatedReceptionUsesTheRequestedConflictPolicy() {
        const DemoListCatalog::Time now{};
        DemoListCatalog catalog;
        const auto preview = [&](DemoPolicy policy) -> std::optional<DemoPlan> {
            const auto sample = demoListSample();
            if (!sample)
                return {};
            return catalog.preview(*sample, policy, now);
        };
        const auto first = preview(DemoPolicy::Skip);
        QVERIFY(first && first->added == 2 && catalog.commit(first->token, now));
        const auto skip = preview(DemoPolicy::Skip);
        QVERIFY(skip && skip->skipped == 2 && !skip->added && catalog.commit(skip->token, now));
        const auto overwrite = preview(DemoPolicy::Overwrite);
        QVERIFY(overwrite && overwrite->overwritten == 2 && !overwrite->added);
        QVERIFY(catalog.commit(overwrite->token, now) && catalog.nodes().size() == 2);
        const auto rename = preview(DemoPolicy::Rename);
        QVERIFY(rename && rename->renamed == 2 && rename->added == 2);
        QVERIFY(catalog.commit(rename->token, now) && !catalog.commit(rename->token, now));
        const DemoNodeList expected{{"Local 01", "SOCKS5", ""},
                                    {"Local 02", "HTTP", ""},
                                    {"Local 01 (2)", "SOCKS5", ""},
                                    {"Local 02 (2)", "HTTP", ""}};
        QVERIFY(catalog.nodes() == expected);
    }

    void demoPreviewIsScopedToOneCatalogAndOneConfirmation() {
        const DemoListCatalog::Time now{};
        DemoListCatalog catalog;
        DemoListCatalog other;
        DemoNodeList input{{" 第一项 ", "HTTP", "来源"}, {"第一项", "SOCKS5", "另一来源"}};
        const auto plan = catalog.preview(input, DemoPolicy::Skip, now);
        QVERIFY(plan && (plan->token >> 62) == 2 && plan->count == 2 && plan->added == 1 &&
                plan->skipped == 1 && !plan->overwritten && !plan->renamed);
        input.clear();
        QVERIFY(catalog.nodes().empty());
        QVERIFY(!other.commit(plan->token, now) && !other.discard(plan->token, now));
        QVERIFY(!catalog.commit(plan->token & ~(std::uint64_t{1} << 63), now));
        QVERIFY(catalog.commit(plan->token, now + std::chrono::seconds(299)));
        const DemoNodeList expected{{"第一项", "HTTP", ""}};
        QVERIFY(catalog.nodes() == expected && other.nodes().empty());
        QVERIFY(!catalog.commit(plan->token, now) && !catalog.discard(plan->token, now));
    }

    void demoPolicyChangesRequireFreshPlansAndStalePlansCannotReplaceNewerState() {
        const DemoListCatalog::Time now{};
        DemoListCatalog catalog;
        const DemoNodeList first{{"A", "HTTP", ""}};
        const auto initial = catalog.preview(first, DemoPolicy::Skip, now);
        QVERIFY(initial && catalog.commit(initial->token, now));
        const DemoNodeList next{{"A", "VLESS", "来源"}, {"A", "Trojan", ""}};
        const auto skipped = catalog.preview(next, DemoPolicy::Skip, now);
        const auto overwrite = catalog.preview(next, DemoPolicy::Overwrite, now);
        const auto rename = catalog.preview(next, DemoPolicy::Rename, now);
        QVERIFY(skipped && skipped->skipped == 2 && !skipped->added);
        QVERIFY(overwrite && overwrite->overwritten == 2 && !overwrite->added);
        QVERIFY(rename && rename->added == 2 && rename->renamed == 2 && !rename->skipped);
        QVERIFY(catalog.commit(skipped->token, now) && !catalog.commit(skipped->token, now));
        QVERIFY(catalog.nodes() == first);
        QVERIFY(catalog.commit(overwrite->token, now));
        QVERIFY(!catalog.commit(rename->token, now));
        const DemoNodeList overwritten{{"A", "Trojan", ""}};
        QVERIFY(catalog.nodes() == overwritten);
        const auto refreshed = catalog.preview(next, DemoPolicy::Rename, now);
        QVERIFY(refreshed && refreshed->token != rename->token);
        QVERIFY(catalog.commit(refreshed->token, now));
        const DemoNodeList renamed{
            {"A", "Trojan", ""}, {"A (2)", "VLESS", ""}, {"A (3)", "Trojan", ""}};
        QVERIFY(catalog.nodes() == renamed);
    }

    void demoPlansRespectCancellationExpirationAndCapacity() {
        const DemoListCatalog::Time now{};
        DemoListCatalog catalog;
        const DemoNodeList input{{"A", "HTTP", ""}};
        std::set<std::uint64_t> tokens;
        for (int i = 0; i < 8; ++i) {
            const auto plan = catalog.preview(input, DemoPolicy::Skip, now);
            QVERIFY(plan && tokens.insert(plan->token).second);
        }
        QVERIFY(!catalog.preview(input, DemoPolicy::Skip, now));
        const auto cancelled = *tokens.begin();
        QVERIFY(catalog.discard(cancelled, now) && !catalog.discard(cancelled, now));
        QVERIFY(!catalog.commit(cancelled, now));
        const auto expires = now + std::chrono::minutes(5);
        const auto pending = catalog.preview(input, DemoPolicy::Skip, now);
        QVERIFY(pending && !catalog.commit(pending->token, expires));
        QVERIFY(!catalog.discard(*tokens.rbegin(), expires));
        for (int i = 0; i < 8; ++i)
            QVERIFY(catalog.preview(input, DemoPolicy::Skip, expires));
        catalog.clearPreviews();
        const auto replacement = catalog.preview(input, DemoPolicy::Skip, expires);
        QVERIFY(replacement);
        catalog.clearPreviews();
        QVERIFY(!catalog.commit(replacement->token, expires) && catalog.nodes().empty());
    }

    void demoOversizedMergeRejectsTheWholeBatchWithoutChangingPendingPlans() {
        const DemoListCatalog::Time now{};
        DemoListCatalog catalog;
        DemoNodeList full;
        for (int i = 0; i < 500; ++i)
            full.push_back({std::to_string(i), "HTTP", ""});
        const auto plan = catalog.preview(full, DemoPolicy::Skip, now);
        QVERIFY(plan && plan->added == 500 && catalog.commit(plan->token, now));
        const auto skip = catalog.preview(full, DemoPolicy::Skip, now);
        QVERIFY(skip && skip->skipped == 500);
        const DemoNodeList extra{{"1", "VLESS", ""}, {"500", "HTTP", ""}};
        QVERIFY(!catalog.preview(extra, DemoPolicy::Overwrite, now));
        QVERIFY(!catalog.preview(full, DemoPolicy::Rename, now));
        QVERIFY(catalog.commit(skip->token, now) && catalog.nodes() == full);
    }

    void demoListDecodesFieldsWithoutBorrowingInputOrMergingNames() {
        // Qt moc 会把含转义引号的多行原始字符串误分词，保留等价的普通字符串。
        std::string input =
            "[\n{\"group\":\"\\u6765\\u6e90\",\"protocol\":\"\\u0048TTP\","
            "\"n\\u0061me\":\"节点\\ud83d\\udea2\"},\n"
            "{\"name\":\"节点🚢\",\"protocol\":\"SOCKS5\"},\n"
            "{\"name\":\"\\\"A\\\"\\/B\\\\C\",\"protocol\":\"Trojan\",\"group\":\"\\u00e9\"}\n]";
        const auto parsed = parseDemoNodeList(input);
        input.assign(input.size(), '?');
        const DemoNodeList expected{
            {"节点🚢", "HTTP", "来源"}, {"节点🚢", "SOCKS5", ""}, {"\"A\"/B\\C", "Trojan", "é"}};
        QVERIFY(parsed && *parsed == expected);
    }

    void demoListEnforcesItemAndFileBoundsWithoutTruncation() {
        const auto makeList = [](int count) {
            std::string list = "[";
            for (int i = 0; i < count; ++i) {
                if (i)
                    list += ',';
                list += R"({"name":"A","protocol":"VLESS"})";
            }
            return list + ']';
        };
        QVERIFY(!parseDemoNodeList(makeList(0)));
        const auto one = parseDemoNodeList(makeList(1));
        const auto many = parseDemoNodeList(makeList(500));
        QVERIFY(one && one->size() == 1 && many && many->size() == 500);
        QVERIFY(!parseDemoNodeList(makeList(501)));

        constexpr auto limitBytes = 1024 * 1024;
        auto document = makeList(1);
        document.resize(limitBytes - 1, ' ');
        QVERIFY(parseDemoNodeList(document) == one);
        document += '\n';
        QVERIFY(parseDemoNodeList(document) == one);
        document += '\t';
        QVERIFY(!parseDemoNodeList(document));
    }

    void demoListRejectsMalformedOrUnauthorizedFieldsAsOneBatch() {
        for (const auto* invalid : {R"({})",
                                    R"({"name":"a"})",
                                    R"({"protocol":"HTTP"})",
                                    R"({"name":"","protocol":"HTTP"})",
                                    R"({"name":" \u3000","protocol":"HTTP"})",
                                    R"({"name":2,"protocol":"HTTP"})",
                                    R"({"name":"a","protocol":false})",
                                    R"({"name":"a","protocol":"HTTP","group":null})",
                                    R"({"name":"a","protocol":"HTTP","group":[]})",
                                    R"({"name":"a","protocol":"HTTP","group":{}})",
                                    R"({"name":"a","protocol":"http"})",
                                    R"({"name":"a","protocol":"HTTP","server":"invalid"})",
                                    R"({"name":"a","protocol":"HTTP","\u0075uid":"invalid"})",
                                    R"({"name":"a","protocol":"HTTP","\u006eame":"b"})",
                                    R"({"name":"a","protocol":"HTTP","protocol":"HTTP"})",
                                    R"({"name":"a","protocol":"HTTP","group":"","group":"b"})",
                                    R"({"name":"a","protocol":"HTTP",})",
                                    R"({"name":"a" "protocol":"HTTP"})",
                                    R"({"name" "a","protocol":"HTTP"})",
                                    "null",
                                    "[]",
                                    ""}) {
            const std::string prefix = R"([{"name":"valid","protocol":"HTTP"},)";
            QVERIFY(!parseDemoNodeList(prefix + invalid + ']'));
        }
        const std::string valid = R"([{"name":"A","protocol":"HTTP"}])";
        QVERIFY(!parseDemoNodeList(valid + valid));
        QVERIFY(!parseDemoNodeList(valid + '\0'));
        QVERIFY(!parseDemoNodeList("/*comment*/" + valid));
        for (std::size_t end = 0; end < valid.size(); ++end)
            QVERIFY(!parseDemoNodeList(std::string_view{valid}.substr(0, end)));
    }

    void demoListChecksDecodedBytesAndUnicodeEscapes() {
        const auto parseName = [](const std::string& name) {
            return parseDemoNodeList(R"([{"name":")" + name + R"(","protocol":"HTTP"}])");
        };
        for (const auto* invalid :
             {"\n", "\xc0\x80", "\xf4\x90\x80\x80", "\xe4\xb8", R"(\b)", R"(\f)", R"(\n)", R"(\r)",
              R"(\t)", R"(\x21)", R"(\u12)", R"(\u0000)", R"(\u0085)", R"(\u12xz)", R"(\ud800)",
              R"(\udc00)", R"(\ud800\u0041)", R"(\udbff \udfff)"})
            QVERIFY(!parseName(std::string{"A"} + invalid));
        const std::string boundary = std::string(125, 'x') + R"(\u5b57)";
        const auto parsed = parseName(boundary);
        QVERIFY(parsed && parsed->front().name == std::string(125, 'x') + "字");
        QVERIFY(!parseName(boundary + 'x'));
    }

    void localImportNeverDeliversInvalidOrLateContent() {
        struct Reader final : LocalFileReader {
            int calls{};
            std::stop_source cancel;
            SourceContent readFile(AuthorizedFileRead request, std::stop_token) override {
                ++calls;
                if (request.token.value == 2)
                    return std::string(1024 * 1024 + 1, 'x');
                if (request.token.value == 3)
                    throw std::runtime_error("sensitive input");
                if (request.token.value == 4)
                    cancel.request_stop();
                return std::string{"[]"};
            }
        } reader;
        using Purpose = ImportFilePurpose;
        const auto read = [&](std::uint64_t token, std::uint64_t instance = 7,
                              Purpose purpose = Purpose::NodeList) {
            return readImportFile(reader, {{token}, instance, purpose}, reader.cancel.get_token());
        };
        QCOMPARE(std::get<ReadFailure>(read(0)), ReadFailure::Unauthorized);
        QCOMPARE(std::get<ReadFailure>(read(1, 0)), ReadFailure::Unauthorized);
        QCOMPARE(std::get<ReadFailure>(read(1, 7, static_cast<Purpose>(9))),
                 ReadFailure::Unauthorized);
        QCOMPARE(reader.calls, 0);
        QCOMPARE(std::get<std::string>(read(1)), std::string{"[]"});
        QCOMPARE(std::get<ReadFailure>(read(2)), ReadFailure::TooLarge);
        QCOMPARE(std::get<ReadFailure>(read(3)), ReadFailure::Unavailable);
        QCOMPARE(std::get<ReadFailure>(read(4)), ReadFailure::Cancelled);
        QCOMPARE(std::get<ReadFailure>(read(5)), ReadFailure::Cancelled);
        QCOMPARE(reader.calls, 5);
    }

    void trojanCannotOmitThePasswordOrChangeProtocol() {
        const auto tls = LocalPasswordProtocol::TrojanTls;
        auto store = std::make_unique<LocalStore>();
        store->data = {{2, 2}, {{2, "local.invalid", 443, "West", false, {9}, {}, tls}}, 2};
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const auto now = ManualCatalog::Time{};
        const LocalNodeEdit edit{2, 2, true};
        auto invalid = [](const auto& result) {
            return std::get<ErrorCode>(result) == ErrorCode::InvalidInput;
        };
        QVERIFY(invalid(catalog.preview("local.invalid", 443, "A", now, {}, {}, {}, {}, tls)));
        QVERIFY(invalid(
            catalog.preview("local.invalid", 443, "A", now, "user", "fixture", {}, {}, tls)));
        QVERIFY(invalid(catalog.preview("local.invalid", 443, "A", now, {}, "fixture", {},
                                        LocalVlessOptions{}, tls)));
        QVERIFY(invalid(catalog.preview("local.invalid", 443, "A", now, {}, {}, edit, {},
                                        LocalPasswordProtocol::ShadowsocksAes128Gcm)));
        QVERIFY(invalid(catalog.preview("local.invalid", 443, "A", now, {}, {}, edit, {}, tls,
                                        "edge.example")));
        QVERIFY(invalid(catalog.preview("local.invalid", 443, "A", now, {}, "fixture", {}, {}, tls,
                                        "edge..example")));
        QVERIFY(invalid(catalog.preview("local.invalid", 443, "A", now, {}, {}, {}, {},
                                        LocalPasswordProtocol::Socks5, "edge.example")));
        const auto preview = catalog.preview("local.invalid", 443, "A", now, {}, {}, edit, {}, tls);
        auto changed = catalog.redeem(std::get<ManualPreview>(preview).token, now);
        QVERIFY(changed && changed->authentication == ProtectedAuthentication{9} &&
                changed->passwordProtocol == tls);
    }
    void shadowsocksRequiresOnePasswordAndBindsItToTheEndpoint() {
        auto store = std::make_unique<LocalStore>();
        const auto ss = LocalPasswordProtocol::ShadowsocksAes128Gcm;
        store->data = {{2, 2}, {{2, "local.invalid", 8388, "A", false, {9}, {}, ss}}, 2};
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const auto now = ManualCatalog::Time{};
        const LocalNodeEdit edit{2, 2, true};
        auto invalid = [](const auto& result) {
            return std::get<ErrorCode>(result) == ErrorCode::InvalidInput;
        };
        QVERIFY(invalid(catalog.preview("local.invalid", 8388, "A", now, {}, {}, {}, {}, ss)));
        QVERIFY(invalid(
            catalog.preview("local.invalid", 8388, "A", now, "user", "fixture", {}, {}, ss)));
        QVERIFY(invalid(catalog.preview("local.invalid", 8388, "A", now, {}, "fixture", {},
                                        LocalVlessOptions{}, ss)));
        QVERIFY(invalid(catalog.preview("other.invalid", 8388, "A", now, {}, {}, edit, {}, ss)));
        QVERIFY(invalid(catalog.preview("local.invalid", 8388, "A", now, {}, "fixture", {}, {},
                                        static_cast<LocalPasswordProtocol>(27))));
        const auto preview =
            catalog.preview("local.invalid", 8388, "Other", now, {}, {}, edit, {}, ss);
        auto node = catalog.redeem(std::get<ManualPreview>(preview).token, now);
        QVERIFY(node && node->authentication == ProtectedAuthentication{9} &&
                node->passwordProtocol == ss);
    }
    void socks5RejectsProtocolChangesOrMalformedAuthentication() {
        auto store = std::make_unique<LocalStore>();
        const auto socks = LocalPasswordProtocol::Socks5;
        store->data = {{2, 2}, {{2, "local.invalid", 1080, "S", false, {9}, {}, socks}}, 2};
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const auto now = ManualCatalog::Time{};
        const LocalNodeEdit edit{2, 2, true};
        auto invalid = [](const auto& result) {
            return std::get<ErrorCode>(result) == ErrorCode::InvalidInput;
        };
        QVERIFY(invalid(catalog.preview("local.invalid", 1080, "S", now, {}, {}, edit)));
        QVERIFY(invalid(catalog.preview("other.invalid", 1080, "S", now, {}, {}, edit, {}, socks)));
        QVERIFY(
            invalid(catalog.preview("local.invalid", 1080, "S", now, "user", {}, {}, {}, socks)));
        QVERIFY(invalid(catalog.preview("local.invalid", 1080, "S", now, {}, {}, {},
                                        LocalVlessOptions{}, socks)));
        const auto fresh =
            catalog.preview("local.invalid", 1080, "S2", now, {}, {}, edit, {}, socks);
        auto item = catalog.redeem(std::get<ManualPreview>(fresh).token, now);
        QVERIFY(item && item->id == 2 && item->passwordProtocol == socks &&
                item->authentication == ProtectedAuthentication{9} && item->favorite);
    }

    void mismatchedProtocolsOrSecretsDoNotProduceCandidates() {
        auto store = std::make_unique<LocalStore>();
        store->data = {{2, 2}, {{2, "demo.invalid", 443, "A"}}, 2};
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const auto now = ManualCatalog::Time{};
        const std::string uuid = "e3ad4f94-d093-4f09-a89f-4a6ac2526ede";
        auto attempt = [&](std::string secret, std::string label, LocalVlessOptions options,
                           std::optional<LocalNodeEdit> edit = {}) {
            auto result =
                catalog.preview("demo.invalid", 443, label, now, {}, secret, edit, options);
            QCOMPARE(std::get<ErrorCode>(result), ErrorCode::InvalidInput);
        };
        attempt(uuid, "A", {}, LocalNodeEdit{2, 2, true});
        attempt("invalid", "A", {});
        attempt(uuid, "A", {false, true});
        attempt(uuid, "A", {true, true, true});
        attempt(uuid, "A", {true, false, false, false, true});
        attempt(uuid, "A " + uuid, {});
        attempt({}, "A", {});
    }
    void fastOpenDoesNotReplaceCredentialsOrChangeProtocol() {
        auto store = std::make_unique<LocalStore>();
        store->data = {{3, 2}, {{2, "demo.invalid", 8080, "A", false, {7, 6}}}, 2};
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const auto now = ManualCatalog::Time{};
        const auto current = std::get<ManualNodeDetails>(catalog.details(3, 2));
        QVERIFY(current.tcpFastOpen == false);
        auto result =
            catalog.preview("demo.invalid", 8080, "A", now, {}, {}, LocalNodeEdit{2, 3, false}, {},
                            LocalPasswordProtocol::Http, {}, true);
        const auto edited = catalog.redeem(std::get<ManualPreview>(result).token, now);
        QVERIFY(edited && edited->passwordTcpFastOpen &&
                edited->authentication == ProtectedAuthentication({7, 6}));
        auto mixed = catalog.preview("demo.invalid", 443, "B", now, {},
                                     "e3ad4f94-d093-4f09-a89f-4a6ac2526ede", {},
                                     LocalVlessOptions{}, LocalPasswordProtocol::Http, {}, true);
        QCOMPARE(std::get<ErrorCode>(mixed), ErrorCode::InvalidInput);
    }
    void removingVlessTlsRequiresExplicitAuthenticationEvenWithoutAName() {
        struct IdentityStore final : LocalStore {
            std::optional<ProtectedAuthentication>
            protectAuthentication(const LocalNode&, std::string_view, std::string_view) override {
                return ProtectedAuthentication{8};
            }
        };
        auto store = std::make_unique<IdentityStore>();
        store->data = {
            {3, 2}, {{2, "demo.invalid", 443, "A", false, {7, 6}, LocalVlessOptions{true}}}, 2};
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const LocalNodeEdit target{2, 3, true};
        auto preview = [&](bool tls, std::string secret = {}) {
            return catalog.preview("demo.invalid", 443, "A", ManualCatalog::Time{}, {}, secret,
                                   target, LocalVlessOptions{tls});
        };
        QVERIFY(std::holds_alternative<ManualPreview>(preview(true)));
        QCOMPARE(std::get<ErrorCode>(preview(false)), ErrorCode::InvalidInput);
        QVERIFY(std::holds_alternative<ManualPreview>(
            preview(false, "e3ad4f94-d093-4f09-a89f-4a6ac2526ede")));
    }
    void editingCannotTransferStoredAuthentication() {
        auto store = std::make_unique<LocalStore>();
        store->data = {{3, 2}, {{2, "demo.invalid", 8080, "A", false, {7, 6}}}, 2};
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        const auto now = ManualCatalog::Time{};
        auto preview = [&](const std::string& host, int port, LocalNodeEdit edit) {
            return catalog.preview(host, port, "B", now, {}, {}, edit);
        };
        QCOMPARE(std::get<ErrorCode>(preview("other.invalid", 8080, {2, 3, true})),
                 ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(preview("demo.invalid", 8800, {2, 3, true})),
                 ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(preview("demo.invalid", 8080, {2, 2, true})),
                 ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(preview("demo.invalid", 8080, {3, 3, true})),
                 ErrorCode::InvalidInput);
        auto token = std::get<ManualPreview>(preview("demo.invalid", 8080, {2, 3, true})).token;
        auto node = catalog.redeem(token, now);
        QVERIFY(node && node->favorite && node->name == "B" && node->id == 2);
        QVERIFY(node->authentication == catalog.current().nodes[0].authentication);
        QVERIFY(!catalog.redeem(token, now));
    }

    void onlyTheCommittedReceiptCanRebuildTheSameVersions() {
        auto store = std::make_unique<LocalStore>();
        auto& evidence = *store;
        ManualCatalog catalog(std::move(store));
        QVERIFY(!catalog.load());
        QVERIFY(!catalog.save(LocalCatalog{{1, 1}, {{2, "demo.invalid", 80, "A"}}, 2}));
        QVERIFY(catalog.verifyPublication({2, 2}));
        QCOMPARE(std::get<ManualNodeDetails>(catalog.details(2, 2)).name, std::string{"A"});
        QCOMPARE(std::get<ErrorCode>(catalog.details(1, 2)), ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.details(2, 99)), ErrorCode::InvalidInput);
        QVERIFY(!catalog.verifyPublication({1, 2}));
        QVERIFY(!catalog.verifyPublication({2, 1}));
        const auto saved = evidence.receipt;
        evidence.receipt->write.expected.catalogRevision++;
        QVERIFY(!catalog.verifyPublication({2, 2}));
        evidence.receipt = saved;
        evidence.receipt->write.changeId += "foreign";
        QVERIFY(!catalog.verifyPublication({2, 2}));
        QCOMPARE(evidence.writes, 1);
    }

    void unavailableCredentialProtectionCannotProduceAPlainPreview() {
        auto storage = std::make_unique<LocalStore>();
        auto* observed = storage.get();
        ManualCatalog catalog(std::move(storage));
        QVERIFY(!catalog.load());
        const auto now = ManualCatalog::Time{};
        auto missing = catalog.preview("example.test", 80, "", now, "u", "");
        QCOMPARE(std::get<ErrorCode>(missing), ErrorCode::InvalidInput);
        auto unsupported = catalog.preview("example.test", 80, "", now, "u", "p");
        QCOMPARE(std::get<ErrorCode>(unsupported), ErrorCode::Unavailable);
        QCOMPARE(observed->writes, 0);
        QVERIFY(catalog.current() == LocalCatalog{});
    }

    void releasedExpiredOrRedeemedPreviewsCannotBeReused() {
        auto storage = std::make_unique<LocalStore>();
        auto* observed = storage.get();
        ManualCatalog catalog(std::move(storage));
        QVERIFY(!catalog.load());
        const ManualCatalog::Time now{};
        auto preview = [&] {
            return std::get<ManualPreview>(catalog.preview("example.test", 80, "", now));
        };
        const auto released = preview();
        QVERIFY(catalog.discard(released.token, now));
        QVERIFY(!catalog.redeem(released.token, now));
        const auto expired = preview();
        QVERIFY(!catalog.redeem(expired.token, now + std::chrono::minutes(5)));
        const auto redeemed = preview();
        QVERIFY(redeemed.name.find("example.test") == std::string::npos);
        const auto node = catalog.redeem(redeemed.token, now);
        QVERIFY(node && node->host == "example.test");
        QCOMPARE(redeemed.name, "HTTP #" + std::to_string(node->id));
        QCOMPARE(node->name, redeemed.name);
        QVERIFY(!catalog.discard(redeemed.token, now));
        QVERIFY(!catalog.redeem(redeemed.token, now));
        QCOMPARE(observed->writes, 0);
    }

    void catalogChangesInvalidateOtherPreviewsAndLimitOutstandingEntries() {
        ManualCatalog catalog(std::make_unique<LocalStore>());
        QVERIFY(!catalog.load());
        const ManualCatalog::Time now{};
        std::vector<ManualPreview> previews;
        for (int i = 0; i < 32; ++i) {
            previews.push_back(std::get<ManualPreview>(catalog.preview("host", 80, "A", now)));
        }
        QCOMPARE(std::get<ErrorCode>(catalog.preview("host", 80, "A", now)), ErrorCode::Busy);
        auto node = catalog.redeem(previews[0].token, now);
        QVERIFY(node);
        QVERIFY(!catalog.save({{1, 1}, {*node}, node->id}));
        QVERIFY(!catalog.redeem(previews[1].token, now));
        QVERIFY(catalog.discard(previews[2].token, now));
        catalog.discardPreviews();
        QVERIFY(!catalog.redeem(previews[3].token, now));
    }

    void unknownWriteBlocksFurtherChangesUntilOriginalReceiptIsConfirmed() {
        auto storage = std::make_unique<LocalStore>();
        auto* observed = storage.get();
        observed->outcome = CommitState::Unknown;
        ManualCatalog catalog(std::move(storage));
        QVERIFY(!catalog.load());
        LocalCatalog first{{1, 1}, {{2, "example.test", 80, "first"}}, 2};
        QVERIFY(catalog.save(first) == ErrorCode::Unconfirmed);
        QVERIFY(!catalog.settled());
        QVERIFY(catalog.current().nodes.empty());
        QVERIFY(catalog.save(first) == ErrorCode::Unconfirmed);
        QVERIFY(catalog.load() == ErrorCode::Unconfirmed);
        QCOMPARE(observed->writes, 1);
        observed->receipt->state = CommitState::Committed;
        QCOMPARE(catalog.reconcile(), CommitState::Committed);
        QVERIFY(catalog.settled());
        QCOMPARE(catalog.current().nodes.size(), 1U);
        QCOMPARE(observed->writes, 1);
    }

    void malformedStoredNodesNeverReachSnapshot() {
        auto storage = std::make_unique<LocalStore>();
        storage->data = {{2, 2}, {{2, "http://user:password@host", 80, "hidden"}}, 2};
        ManualCatalog catalog(std::move(storage));
        QVERIFY(catalog.load() == ErrorCode::Unavailable);
        QVERIFY(catalog.check({2, 2}) == ErrorCode::Unavailable);
    }

    void localCatalogCapacityPreventsNewPreviewsButKeepsStoredEntries() {
        auto storage = std::make_unique<LocalStore>();
        for (std::size_t index = 0; index < maxLocalNodes; ++index) {
            storage->data.nodes.push_back({index + 2, "example.test", 80, "same"});
        }
        storage->data.selected = 2;
        storage->data.versions = {maxLocalNodes + 1, 2};
        ManualCatalog catalog(std::move(storage));
        QVERIFY(!catalog.load());
        QCOMPARE(std::get<ErrorCode>(catalog.preview("new.example", 80, "next", {})),
                 ErrorCode::Busy);
        QCOMPARE(catalog.current().nodes.size(), maxLocalNodes);
    }

    void eitherStaleVersionBlocksPreparation() {
        const domain::CatalogChange clear{domain::CatalogAction::Clear, true, {}, {}, {}, {}};
        const auto first = prepareCatalogChange({1, 2}, {2, 2}, clear);
        QCOMPARE(std::get<RevisionConflict>(first), RevisionConflict::Catalog);
        const auto second = prepareCatalogChange({1, 2}, {1, 3}, clear);
        QCOMPARE(std::get<RevisionConflict>(second), RevisionConflict::Runtime);
    }

    void mismatchedReceiptCannotResolveOriginalCommit() {
        Store store;
        CatalogWrite original{"c1", {2, 3}, {3, 3}};
        QCOMPARE(reconcileCommit(store, original), CommitState::Unknown);
        store.receipt = CommitReceipt{{"c2", {2, 3}, {3, 3}}, CommitState::Committed};
        QCOMPARE(reconcileCommit(store, original), CommitState::Unknown);
        store.receipt = CommitReceipt{original, CommitState::Committed};
        QCOMPARE(reconcileCommit(store, original), CommitState::Committed);
    }
};

QTEST_APPLESS_MAIN(CatalogChangesTests)
#include "catalog-changes.unit-tests.moc"
