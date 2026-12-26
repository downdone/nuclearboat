// U15 · 开启遵守停止截止与代次，关闭前遇到未明资源时不得放行。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#include "connection-session.hpp"
#include "../../../support/controlled-session-runtime.hpp"
#include "control-selection.hpp"
#include "control-session.hpp"
#include "core-inspection.hpp"
#include "fallback-selection.hpp"
#include "lease-release.hpp"
#include "loopback-forwarding.hpp"
#include "network-resume.hpp"
#include "network-work-gate.hpp"
#include "offline-catalog.hpp"
#include "pause-schedule.hpp"
#include "ports/active-exit-check.hpp"
#include "ports/import-source-port.hpp"
#include "session-admission.hpp"
#include <stdexcept>

#include <QtTest/QTest>

#include <chrono>
#include <functional>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

using namespace nuclearboat::sdk::application;
using nuclearboat::foundation::ErrorCode;
using nuclearboat::tests::ControlledSessionRuntime;

class ConnectionSessionTests : public QObject {
    Q_OBJECT
    struct MemoryCatalog : LocalCatalogStore {
        LocalCatalog data;
        bool fail = false;
        int writes = 0;

        std::optional<LocalCatalog> readCatalog() override { return data; }
        CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& next) override {
            ++writes;
            if (fail || data.versions != write.expected) {
                return CommitState::NotCommitted;
            }
            data = next;
            return CommitState::Committed;
        }
        std::optional<CommitReceipt> inspectCommit(std::string_view) const override { return {}; }
    };

    struct SubscriptionStore final : MemoryCatalog {
        int seals{};
        int opened{};
        bool failSeal{};
        bool withSubscriptionSource(const LocalSubscription& subscription,
                                    const SubscriptionSourceReceiver& receive) override {
            ++opened;
            if (subscription.protectedSource != ProtectedAuthentication{7})
                return false;
            receive("https://fixture.invalid/list?key=private", "agent", "", 500);
            return true;
        }
        std::optional<ProtectedAuthentication>
        protectSubscriptionSource(std::uint64_t id, std::string_view url,
                                  std::string_view userAgent, std::string_view filter,
                                  std::uint32_t limit) override {
            ++seals;
            if (failSeal || id != data.versions.catalogRevision + 1 ||
                url != "https://fixture.invalid/list?key=private" || userAgent != "agent" ||
                !filter.empty() || limit != 500)
                return {};
            return ProtectedAuthentication{12, 34};
        }
    };

    struct Resources : ProxyCorePort, SystemProxyLease {
        CoreState core = CoreState::Unknown;
        LeaseFacts lease{};
        CoreState inspectCore() const noexcept override { return core; }
        LeaseFacts inspectLease() const noexcept override { return lease; }
    };

    struct RemoteProfileReader final : RemoteSourceReader {
        int calls{};
        RemoteReadResult result = std::string{"DOMAIN,fixture.invalid,DIRECT\r\nMATCH,PROXY\r\n"};
        std::function<void()> duringRead;
        RemoteReadResult readRemote(const RemoteSource&, std::stop_token) override {
            ++calls;
            if (duringRead)
                duringRead();
            return result;
        }
    };

private slots:
    void explicitListenerPortRequiresAVerifiedReceipt(){
        SessionAdmission admission([](const auto& request){
            return request.nodeId==2 ? SessionStartReceipt::verified(7,7890):SessionStartReceipt::verified(8);
        });
        QCOMPARE(admission.localHttpPort(),0);
        QVERIFY(std::holds_alternative<std::uint64_t>(admission.start({1,1,2,2,2})));
        QCOMPARE(admission.localHttpPort(),7890);
        QVERIFY(std::holds_alternative<std::uint64_t>(admission.start({2,2,3,3,3})));
        QCOMPARE(admission.localHttpPort(),0);
    }
    void reconnectUsesFreshBindingAndCanBeRevoked() {
        NetworkResume plan;
        QVERIFY(!plan.arm(2, 3, 4, ControlMode::Rule));
        plan.connected(9);
        QVERIFY(plan.arm(2, 3, 4, ControlMode::Direct));
        QVERIFY(!plan.arm(5, 6, 7, ControlMode::Rule));
        const auto start = plan.take(11);
        QVERIFY(start && start->nodeId == 2 && start->catalogRevision == 3 &&
                start->runtimeRevision == 4 && start->requestId == 11 &&
                start->ingressSequence == 11 && start->routeMode == ControlMode::Direct);
        QVERIFY(!plan.take(12));
        plan.connected(11);
        QVERIFY(plan.arm(2, 3, 4, ControlMode::Rule));
        plan.cancel();
        QVERIFY(!plan.take(13));
    }

    void networkBurstPreservesCancellationBeforeNewestObservation() {
        NetworkWorkGate gate;
        QVERIFY(gate.accept({NetworkState::Unknown, 0}));
        QCOMPARE(gate.consume(), NetworkState::Unknown);
        QVERIFY(gate.accept({NetworkState::Offline, 1}));
        QVERIFY(gate.accept({NetworkState::Online, 2}));
        QVERIFY(!gate.accept({NetworkState::Online, 4}));
        QVERIFY(!gate.accept({NetworkState::Offline, 3}));
        QCOMPARE(gate.consume(), NetworkState::Offline);
        QVERIFY(gate.pending());
        QCOMPARE(gate.consume(), NetworkState::Online);
        QVERIFY(!gate.pending());
    }

    void oldPauseCannotConsumeANewPlan() {
        PauseSchedule timer([] { return 1500u; });
        SessionStartRequest start{2, 9, 2, 3, 4};
        QVERIFY(timer.arm(start));
        QVERIFY(!timer.takeMatching(8));
        auto saved = timer.takeMatching(9);
        QVERIFY(saved && !timer.takeMatching(9));
        ++start.ingressSequence;
        QVERIFY(timer.arm(start) && !timer.takeMatching(9));
        QVERIFY(timer.takeMatching(10));
    }

    void fiveMinutesBelongToOneAuthorizedResume() {
        std::uint64_t now = 100;
        PauseSchedule timer([&] { return now; });
        SessionStartRequest start{7, 51, 3, 8, 9};
        QVERIFY(!timer.remaining() && !timer.takeDue());
        auto plan = timer.arm(start);
        QVERIFY(plan && plan->pauseId == 51 && plan->resumeAtUtc == 300100 && !timer.arm(start));
        now = 300099;
        QVERIFY(timer.remaining() == std::chrono::milliseconds(1) && !timer.takeDue());
        ++now;
        auto act = timer.takeDue();
        QVERIFY(act && act->start.nodeId == 3 && act->start.runtimeRevision == 9 &&
                act->start.catalogRevision == 8 && !timer.takeDue() && !timer.remaining());
        start.ingressSequence++;
        QVERIFY(timer.arm(start));
        timer.cancel();
        now = 800000;
        QVERIFY(!timer.takeDue());
    }

    void fallbackCandidatesRequireTheAuthorizedGroupAndFreshIndependentEvidence() {
        using namespace std::chrono_literals;
        struct Monitor final : NetworkStatusMonitor {
            std::optional<NetworkSample> latest() const noexcept override {
                return NetworkSample{NetworkState::Online, 10};
            }
        };
        std::vector<std::uint64_t> measured;
        std::chrono::steady_clock::time_point now{};
        ActiveExitCheck check;
        check.now = [&] { return now; };
        check.monitor = std::make_shared<Monitor>();
        check.inspect = [] { return ActiveExitFacts{52, 3, true, true}; };
        check.fallbackTargetId = 45;
        check.fallbackMaxAge = 5ms;
        check.fallbackProbe.execute = [&](const ProbeTask& task, std::stop_token) {
            measured.push_back(task.target.nodeId);
            if (measured.size() == 2)
                now += 8ms;
            return LatencyResult{task.identity, LatencyStatus::Success, 12u};
        };
        FallbackScope scope{52, 22, 3, 3, true, {}, {{2, 3}, {2, 6}, {3, 7}, {2, 4}}};
        QVERIFY(verifiedFallbackCandidate(scope, check, {}) == 6);
        QVERIFY(measured == std::vector<std::uint64_t>({6, 4, 6}));
        scope.group = 3;
        QVERIFY(verifiedFallbackCandidate(scope, check, {}) == 7);
        scope.group = 5;
        QVERIFY(!verifiedFallbackCandidate(scope, check, {}));
        scope.group = 2;
        scope.enabled = false;
        QVERIFY(!verifiedFallbackCandidate(scope, check, {}));
        QCOMPARE(measured.size(), 4u);
        scope.enabled = true;
        check.fallbackProbe.execute = [](const ProbeTask& task, std::stop_token) {
            return LatencyResult{task.identity, LatencyStatus::Timeout, {}};
        };
        QVERIFY(!verifiedFallbackCandidate(scope, check, {}));
        scope.generation = 54;
        QVERIFY(!verifiedFallbackCandidate(scope, check, {}));
    }

    void activeExitCheckRequiresContinuousOnlineOwnershipOfTheSameExit() {
        struct Monitor final : NetworkStatusMonitor {
            std::optional<NetworkSample> sample;
            std::optional<NetworkSample> latest() const noexcept override { return sample; }
        };
        auto network = std::make_shared<Monitor>();
        ActiveExitFacts facts{9, 2, true, true};
        int probes{};
        std::function<void()> duringProbe;
        ActiveExitCheck check;
        check.monitor = network;
        check.inspect = [&] { return facts; };
        check.probe.execute = [&](const ProbeTask& task, std::stop_token) {
            ++probes;
            if (duringProbe)
                duringProbe();
            return LatencyResult{task.identity, LatencyStatus::Failed, {}};
        };
        const auto confirm = [&] { return confirmExitInterruption(check, 9, 2, 17, {}); };
        QVERIFY(!confirm() && !probes);
        for (const auto state : {NetworkState::Unknown, NetworkState::Offline}) {
            network->sample = NetworkSample{state, 100};
            QVERIFY(!confirm() && !probes);
        }
        network->sample = NetworkSample{NetworkState::Online, 100};
        const auto valid = facts;
        for (const auto invalid :
             {ActiveExitFacts{8, 2, true, true}, ActiveExitFacts{9, 3, true, true},
              ActiveExitFacts{9, 0, true, true}, ActiveExitFacts{9, 2, false, true},
              ActiveExitFacts{9, 2, true, false}}) {
            probes = 0;
            facts = invalid;
            QVERIFY(!confirm() && !probes);
            facts = valid;
            duringProbe = [&] { facts = invalid; };
            QVERIFY(!confirm() && probes == 1);
            probes = 0;
            facts = valid;
            duringProbe = [&] {
                if (probes == 2)
                    facts = invalid;
            };
            QVERIFY(!confirm() && probes == 2);
        }
        facts = valid;
        for (const auto changed :
             {NetworkSample{NetworkState::Offline, 101}, NetworkSample{NetworkState::Unknown, 101},
              NetworkSample{NetworkState::Online, 99}}) {
            probes = 0;
            network->sample = NetworkSample{NetworkState::Online, 100};
            duringProbe = [&] { network->sample = changed; };
            QVERIFY(!confirm() && probes == 1);
        }
        probes = 0;
        network->sample = NetworkSample{NetworkState::Online, 102};
        duringProbe = [&] { ++network->sample->observedAtMs; };
        QVERIFY(confirm() && probes == 2);
        probes = 0;
        duringProbe = [] { throw std::runtime_error("fixture"); };
        QVERIFY(!confirm() && probes == 1);
        check.inspect = []() -> ActiveExitFacts { throw std::runtime_error("fixture"); };
        QVERIFY(!confirm() && probes == 1);
    }

    void renameSubscriptionPublishesOnlyTheNewLabelAndRetainsProtectedMaterial() {
        auto store = std::make_unique<SubscriptionStore>();
        auto& memory = *store;
        memory.data = {
            {4, 3},
            {{2, "a.invalid", 80, "A", true, {12}},
             {3, "local.invalid", 80, "Local"},
             {4, "b.invalid", 1080, "B", false, {34}, {}, LocalPasswordProtocol::Socks5}},
            4,
            {},
            {{2, "First", 123, {9}}, {4, "Second", 456, {10}}}};
        memory.data.nodes[0].subscriptionId = 2;
        memory.data.nodes[2].subscriptionId = 4;
        const auto original = memory.data;
        auto reader = std::make_shared<RemoteProfileReader>();
        OfflineCatalog catalog(std::move(store), nullptr, nullptr, reader);
        const auto before = catalog.load();
        const auto plan = std::get<DemoPlan>(catalog.previewDemoSample(DemoPolicy::Skip, {}));
        const auto profile =
            std::get<HttpPreview>(catalog.previewProfile("Pending", "MATCH,DIRECT"));
        const auto rename = [&](std::uint64_t id, std::string name) {
            return catalog.renameSubscription(id, std::move(name), original.versions);
        };
        QCOMPARE(std::get<ErrorCode>(rename(1, "Other")), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(rename(3, "Other")), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(rename(4, "  SECOND ")), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(rename(4, "first")), ErrorCode::Conflict);
        QCOMPARE(std::get<ErrorCode>(catalog.renameSubscription(4, "Other", {4, 2})),
                 ErrorCode::StaleRuntime);
        QVERIFY(memory.writes == 0 && catalog.reconcile() == before);
        memory.fail = true;
        QCOMPARE(std::get<ErrorCode>(rename(4, "Changed")), ErrorCode::Unavailable);
        QVERIFY(memory.writes == 1 && memory.data == original && catalog.reconcile() == before);
        memory.fail = false;
        auto expected = std::get<OfflineSnapshot>(before);
        expected.subscriptions.back().name = "新名称";
        ++expected.catalogRevision;
        QVERIFY(std::get<OfflineSnapshot>(rename(4, "　新名称 ")) == expected);
        auto saved = original;
        saved.subscriptions.back().name = "新名称";
        ++saved.versions.catalogRevision;
        QVERIFY(memory.data == saved && memory.writes == 2 && !memory.seals && !reader->calls);
        QCOMPARE(std::get<ErrorCode>(rename(4, "Late")), ErrorCode::StaleCatalog);
        QVERIFY(catalog.commitDemoNodeList(plan.token, saved.versions) == ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(profile.token, saved.versions)),
                 ErrorCode::StaleCatalog);
        QVERIFY(memory.writes == 2 && memory.data == saved);
        auto reopened = std::make_unique<SubscriptionStore>();
        reopened->data = memory.data;
        OfflineCatalog restored(std::move(reopened));
        QVERIFY(std::get<OfflineSnapshot>(restored.load()) == expected);
    }

    void firstSubscriptionSelectsOnceAndPreservesGroupIdentityAcrossMixedEdits() {
        struct Writer final : NodeListExportWriter {
            std::vector<PublicExportNode> exported;
            ExportOutcome writeNodeList(AuthorizedExport, std::span<const PublicExportNode> nodes,
                                        std::stop_token) override {
                exported.assign(nodes.begin(), nodes.end());
                return ExportReceipt{static_cast<std::uint32_t>(nodes.size()), 300};
            }
        };
        auto reader = std::make_shared<RemoteProfileReader>();
        reader->result =
            std::string{"proxies:\n- {name: A, type: http, server: a.invalid, port: 80}\n"
                        "- {name: B, type: socks5, server: b.invalid, port: 1080}\n"
                        "- {name: C, type: http, server: c.invalid, port: 8080}\n"};
        auto writer = std::make_shared<Writer>();
        auto store = std::make_unique<SubscriptionStore>();
        auto& memory = *store;
        OfflineCatalog catalog(std::move(store), nullptr, writer, reader);
        const RemoteSource source{"https://fixture.invalid/list?key=private", "agent"};
        const auto preview = [&](std::string name) {
            return catalog.previewSubscription(std::move(name), source, "", 500, {});
        };
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        const auto first = std::get<HttpPreview>(preview(""));
        const auto stale = std::get<HttpPreview>(preview("Second"));
        QVERIFY(!memory.writes && !memory.seals);
        const auto added =
            std::get<OfflineSnapshot>(catalog.commitSubscription(first.token, {1, 1}));
        QVERIFY(added.catalogRevision == 2 && added.runtimeRevision == 2 && added.selected == 2);
        QVERIFY(added.subscriptions.size() == 1 && added.subscriptions.front().id == 2 &&
                added.subscriptions.front().name == "Subscription 1" &&
                added.subscriptions.front().updatedAtUtc > 0);
        QVERIFY(added.nodes.size() == 3 && added.nodes.back().id == 4 &&
                added.nodes.back().subscriptionId == 2);
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscription(first.token, {2, 2})),
                 ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscription(stale.token, {2, 2})),
                 ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(preview(" subscription 1 ")), ErrorCode::Conflict);
        QVERIFY(reader->calls == 2 && memory.seals == 1 && memory.writes == 1);
        // 节点 3 恰为当前目录版本加一。编辑必须替换原成员，不能追加同 ID 的副本。
        const auto edit = std::get<HttpPreview>(catalog.preview("b.invalid", 1080, "Edited", {}, {},
                                                                LocalNodeEdit{3, 2, true}, {},
                                                                LocalPasswordProtocol::Socks5));
        const auto edited = std::get<OfflineSnapshot>(catalog.commit(edit.token, {2, 2}));
        QVERIFY(edited.nodes.size() == 3 && edited.nodes[1].name == "Edited" &&
                edited.nodes[1].subscriptionId == 2 && edited.nodes[1].favorite);
        QVERIFY(std::get<OfflineNodeDetails>(catalog.details(3, 3)).node == edited.nodes[1]);
        const auto manual = std::get<HttpPreview>(catalog.preview("d.invalid", 80, "Local item"));
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscription(manual.token, {3, 2})),
                 ErrorCode::InvalidInput);
        const auto mixed = std::get<OfflineSnapshot>(catalog.commit(manual.token, {3, 2}));
        QVERIFY(mixed.nodes.back().id == 5 && !mixed.nodes.back().subscriptionId &&
                mixed.selected == 2);
        const auto second = std::get<HttpPreview>(preview(""));
        QVERIFY(second.name == "Subscription 2");
        const auto after =
            std::get<OfflineSnapshot>(catalog.commitSubscription(second.token, {4, 2}));
        QVERIFY(after.catalogRevision == 5 && after.runtimeRevision == 2 && after.selected == 2);
        QVERIFY(after.subscriptions.size() == 2 && after.nodes.size() == 7 &&
                after.nodes.back().id == 8 && after.nodes.back().subscriptionId == 5);
        QVERIFY(memory.seals == 2 && memory.writes == 4);
        QVERIFY(std::holds_alternative<ExportReceipt>(catalog.exportNodes({{9}, 1}, 5, {})));
        QVERIFY(writer->exported.size() == 7 && writer->exported[1].group == "Subscription 1" &&
                writer->exported[3].group == "Local" &&
                writer->exported[6].group == "Subscription 2");
        auto reopened = std::make_unique<SubscriptionStore>();
        reopened->data = memory.data;
        OfflineCatalog restored(std::move(reopened));
        QVERIFY(std::get<OfflineSnapshot>(restored.load()) == after);
        const auto clear = std::get<OfflineSnapshot>(catalog.clear({5, 2}));
        QVERIFY(clear.nodes.empty() && !clear.selected && clear.subscriptions.empty());
        QVERIFY(memory.data.nodes.empty() && memory.data.subscriptions.empty());
    }

    void subscriptionVersionProtectionAndWriteFailuresEachConsumeTheToken() {
        auto store = std::make_unique<SubscriptionStore>();
        auto& memory = *store;
        memory.data = {{2, 2}, {{2, "old.invalid", 80, "Old"}}, 2};
        auto reader = std::make_shared<RemoteProfileReader>();
        reader->result =
            std::string{"proxies:\n- {name: A, type: http, server: a.invalid, port: 80}"};
        OfflineCatalog catalog(std::move(store), nullptr, nullptr, reader);
        const auto before = catalog.load();
        const auto prepare = [&] {
            return std::get<HttpPreview>(catalog.previewSubscription(
                                             "Work",
                                             {"https://fixture.invalid/list?key=private", "agent"},
                                             "", 500, {}))
                .token;
        };
        const auto stale = prepare();
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscription(stale, {2, 1})),
                 ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscription(stale, {2, 2})),
                 ErrorCode::StaleCatalog);
        QVERIFY(!memory.seals && !memory.writes);
        memory.failSeal = true;
        const auto noProtection = prepare();
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscription(noProtection, {2, 2})),
                 ErrorCode::Unavailable);
        memory.failSeal = false;
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscription(noProtection, {2, 2})),
                 ErrorCode::StaleCatalog);
        QVERIFY(memory.seals == 1 && !memory.writes);
        memory.fail = true;
        const auto failed = prepare();
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscription(failed, {2, 2})),
                 ErrorCode::Unavailable);
        memory.fail = false;
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscription(failed, {2, 2})),
                 ErrorCode::StaleCatalog);
        QVERIFY(catalog.reconcile() == before && memory.seals == 2 && memory.writes == 1);
        const auto retry = std::get<OfflineSnapshot>(catalog.commitSubscription(prepare(), {2, 2}));
        QVERIFY(retry.nodes.size() == 2 && retry.selected == 2 && retry.runtimeRevision == 2 &&
                retry.subscriptions.size() == 1 && memory.seals == 3 && memory.writes == 2);
    }

    void subscriptionChecksOptionsBeforeReadingAndCannotCommitAnyOtherPurpose() {
        auto reader = std::make_shared<RemoteProfileReader>();
        reader->result = std::string{
            "proxies:\n"
            "  - {name: Alpha, type: http, server: fixture.invalid, port: 8080}\n"
            "  - name: Beta\n    type: socks5\n    server: other.invalid\n    port: 1080\n"};
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        OfflineCatalog catalog(std::move(store), nullptr, nullptr, reader);
        const RemoteSource source{"https://fixture.invalid/feed", "Fixture"};
        const auto preview = [&](std::string name, std::string filter, std::uint32_t limit) {
            return catalog.previewSubscription(std::move(name), source, std::move(filter), limit,
                                               {});
        };
        QCOMPARE(std::get<ErrorCode>(preview("", "", 500)), ErrorCode::Unavailable);
        const auto before = catalog.load();
        for (auto count : {0u, 501u})
            QCOMPARE(std::get<ErrorCode>(preview("", "", count)), ErrorCode::InvalidInput);
        const std::string longField(129, 'x');
        QCOMPARE(std::get<ErrorCode>(preview(longField, "", 1)), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(preview("", longField, 1)), ErrorCode::InvalidInput);
        auto invalid = source;
        invalid.userAgent += '\n';
        QCOMPARE(std::get<ErrorCode>(catalog.previewSubscription("", invalid, "", 1, {})),
                 ErrorCode::InvalidInput);
        QCOMPARE(reader->calls, 0);
        const auto summary = std::get<HttpPreview>(preview("", "", 500));
        QVERIFY((summary.token >> 62) == 3 && !summary.name.empty() && summary.nodeCount == 2);
        QCOMPARE(std::get<ErrorCode>(catalog.commit(summary.token, {1, 1})),
                 ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(summary.token, {1, 1})),
                 ErrorCode::InvalidInput);
        QVERIFY(catalog.commitDemoNodeList(summary.token, {1, 1}) == ErrorCode::InvalidInput);
        QVERIFY(catalog.discard(summary.token) && !catalog.discard(summary.token));
        const auto filtered = std::get<HttpPreview>(preview("Choice", "Beta", 1));
        QVERIFY(filtered.name == "Choice" && filtered.nodeCount == 1 && !filtered.ruleCount &&
                !filtered.sizeBytes);
        QCOMPARE(std::get<ErrorCode>(preview("None", "missing", 500)), ErrorCode::InvalidInput);
        catalog.discardPreviews();
        QVERIFY(!catalog.discard(filtered.token));
        std::stop_source stop;
        reader->duringRead = [&] { stop.request_stop(); };
        for (int i = 0; i < 2; ++i)
            QCOMPARE(std::get<ErrorCode>(
                         catalog.previewSubscription("", source, "", 500, stop.get_token())),
                     ErrorCode::Cancelled);
        QVERIFY(reader->calls == 4 && memory.writes == 0 && catalog.reconcile() == before);
    }

    void subscriptionReadCannotRebindToEitherNewRevision() {
        auto reader = std::make_shared<RemoteProfileReader>();
        reader->result = std::string{
            "proxies:\n  - {name: Alpha, type: http, server: fixture.invalid, port: 8080}\n"};
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {{3, 2}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 80, "B"}}, 2};
        OfflineCatalog catalog(std::move(store), nullptr, nullptr, reader);
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        const auto preview = [&] {
            return catalog.previewSubscription("Fixture", {"https://fixture.invalid/feed"}, "", 500,
                                               {});
        };
        // 用同一线程的受控回调改变一个版本，避免靠时序竞争制造陈旧结果。
        reader->duringRead = [&] {
            QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.select(3, {3, 2})));
        };
        QCOMPARE(std::get<ErrorCode>(preview()), ErrorCode::StaleRuntime);
        reader->duringRead = [&] {
            QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.favorite(2, true, {3, 3})));
        };
        QCOMPARE(std::get<ErrorCode>(preview()), ErrorCode::StaleCatalog);
        QVERIFY(memory.writes == 2 && reader->calls == 2 && memory.data.selected == 3 &&
                memory.data.nodes.front().favorite && memory.data.nodes.size() == 2);
    }

    void remoteProfilesUseExplicitNamesAndPersistOnlyTheConfirmedRules() {
        auto reader = std::make_shared<RemoteProfileReader>();
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {
            {3, 2}, {{2, "node.invalid", 443, "A"}}, 2, {{3, "Saved.conf", "MATCH,DIRECT", 123}}};
        OfflineCatalog catalog(std::move(store), nullptr, nullptr, reader);
        const RemoteSource source{"https://fixture.invalid/private?key=fixture", "fixture-agent"};
        const auto preview = [&](std::string name) {
            return catalog.previewRemoteProfile(std::move(name), source, {});
        };
        QCOMPARE(std::get<ErrorCode>(preview("Work")), ErrorCode::Unavailable);
        const auto before = std::get<OfflineSnapshot>(catalog.load());
        for (const auto* invalid : {"", "　", "default", "folder/rules", "http://host/path"})
            QCOMPARE(std::get<ErrorCode>(preview(invalid)), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(preview(" saved.CONF ")), ErrorCode::Conflict);
        QCOMPARE(std::get<ErrorCode>(catalog.previewRemoteProfile("Work", {"http://host"}, {})),
                 ErrorCode::InvalidInput);
        QCOMPARE(reader->calls, 0);
        const auto cancelled = std::get<HttpPreview>(preview("Work"));
        QVERIFY(catalog.discard(cancelled.token));
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(cancelled.token, {3, 2})),
                 ErrorCode::StaleCatalog);
        const auto original = std::get<std::string>(reader->result);
        const auto ready = std::get<HttpPreview>(preview(" Work "));
        QVERIFY((ready.token >> 62) == 1 && ready.name == "Work.conf" && ready.ruleCount == 2 &&
                ready.sizeBytes == original.size());
        QCOMPARE(std::get<ErrorCode>(catalog.commit(ready.token, {3, 2})), ErrorCode::InvalidInput);
        QVERIFY(memory.writes == 0 && std::get<OfflineSnapshot>(catalog.reconcile()) == before);
        reader->result = std::string{"MATCH,REJECT"};
        const auto saved = std::get<OfflineSnapshot>(catalog.commitProfile(ready.token, {3, 2}));
        QVERIFY(saved.catalogRevision == 4 && saved.runtimeRevision == before.runtimeRevision &&
                saved.nodes == before.nodes && saved.selected == before.selected);
        QVERIFY(saved.profiles.size() == 3 && saved.profiles.back().name == "Work.conf");
        QVERIFY(memory.data.profiles.size() == 2 && memory.data.profiles.back().rules == original);
        QVERIFY(catalog.routing().enabledId == "builtin" &&
                catalog.routing().defaultId == "builtin");
        QCOMPARE(std::get<ErrorCode>(preview("work.CONF")), ErrorCode::Conflict);
        QVERIFY(memory.writes == 1 && reader->calls == 2);
    }

    void remoteProfilesRejectMixedContentNestedDownloadsAndLateSuccess() {
        auto reader = std::make_shared<RemoteProfileReader>();
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        OfflineCatalog catalog(std::move(store), nullptr, nullptr, reader);
        const auto before = catalog.load();
        const RemoteSource source{"https://fixture.invalid/rules"};
        const auto preview = [&](std::stop_token stop = {}) {
            return catalog.previewRemoteProfile("Work", source, stop);
        };
        for (const auto* invalid : {"", "MATCH,PROXY\n[Proxy]\nnode=x", "proxies:\n- name: node",
                                    "RULE-SET,https://other.invalid/file,DIRECT\nMATCH,PROXY",
                                    "DOMAIN,https://other.invalid,REJECT\nMATCH,DIRECT"}) {
            const int calls = reader->calls;
            reader->result = std::string{invalid};
            QCOMPARE(std::get<ErrorCode>(preview()), ErrorCode::InvalidInput);
            QCOMPARE(reader->calls, calls + 1);
        }
        reader->result = std::string(32769, 'x');
        QCOMPARE(std::get<ErrorCode>(preview()), ErrorCode::InvalidInput);
        reader->result = RemoteReadFailure::Unauthorized;
        QCOMPARE(std::get<ErrorCode>(preview()), ErrorCode::InvalidInput);
        reader->result = RemoteReadFailure::Expired;
        QCOMPARE(std::get<ErrorCode>(preview()), ErrorCode::RequestExpired);
        reader->result = RemoteReadFailure::Unavailable;
        QCOMPARE(std::get<ErrorCode>(preview()), ErrorCode::Unavailable);
        std::stop_source cancel;
        const auto calls = reader->calls;
        reader->result = std::string{"MATCH,PROXY"};
        reader->duringRead = [&] { cancel.request_stop(); };
        QCOMPARE(std::get<ErrorCode>(preview(cancel.get_token())), ErrorCode::Cancelled);
        QCOMPARE(std::get<ErrorCode>(preview(cancel.get_token())), ErrorCode::Cancelled);
        QCOMPARE(reader->calls, calls + 1);
        // 失败和迟到成功均不能占用候选位。占满后拒绝在网络侧发起新请求。
        reader->duringRead = {};
        for (int i = 0; i < 32; ++i)
            QVERIFY(std::holds_alternative<HttpPreview>(
                catalog.previewProfile("Other", "MATCH,PROXY")));
        QCOMPARE(std::get<ErrorCode>(preview()), ErrorCode::Busy);
        QCOMPARE(reader->calls, calls + 1);
        catalog.discardPreviews();
        QVERIFY(catalog.reconcile() == before && memory.writes == 0);
    }

    void remoteProfileCompletionCannotRebindToAChangedRuntime() {
        auto reader = std::make_shared<RemoteProfileReader>();
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {{3, 2}, {{2, "a.invalid", 80, "A"}, {3, "b.invalid", 80, "B"}}, 2};
        OfflineCatalog catalog(std::move(store), nullptr, nullptr, reader);
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        reader->duringRead = [&] { (void)catalog.select(3, {3, 2}); };
        const auto late =
            catalog.previewRemoteProfile("Work", {"https://fixture.invalid/rules"}, {});
        QCOMPARE(std::get<ErrorCode>(late), ErrorCode::StaleRuntime);
        QVERIFY(memory.writes == 1 && memory.data.selected == 3 && memory.data.profiles.empty());
    }

    void remoteReadingRequiresInjectionAndLeavesTheLocalPreviewUsable() {
        struct Reader final : RemoteSourceReader {
            int calls{};
            RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
                ++calls;
                if (source.url != "https://fixture.invalid/list" || source.userAgent != "Fixture" ||
                    !stop.stop_possible())
                    return RemoteReadFailure::Unauthorized;
                return std::string{"fixture body"};
            }
        };
        const RemoteSource source{"https://fixture.invalid/list", "Fixture"};
        OfflineCatalog local(std::make_unique<MemoryCatalog>());
        QCOMPARE(std::get<RemoteReadFailure>(local.readRemote(source, {})),
                 RemoteReadFailure::Unavailable);
        auto reader = std::make_shared<Reader>();
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        OfflineCatalog catalog(std::move(store), nullptr, nullptr, reader);
        const auto before = catalog.load();
        const auto node = std::get<HttpPreview>(catalog.preview("local.invalid", 80, "Local"));
        QCOMPARE(reader->calls, 0);
        std::stop_source control;
        QCOMPARE(std::get<RemoteReadFailure>(catalog.readRemote({"http://fixture.invalid"}, {})),
                 RemoteReadFailure::InvalidInput);
        QVERIFY(catalog.readRemote(source, control.get_token()) ==
                RemoteReadResult{std::string{"fixture body"}});
        control.request_stop();
        QCOMPARE(std::get<RemoteReadFailure>(catalog.readRemote(source, control.get_token())),
                 RemoteReadFailure::Cancelled);
        QCOMPARE(reader->calls, 1);
        QVERIFY(catalog.reconcile() == before && memory.writes == 0);
        QVERIFY(catalog.discard(node.token));
    }

    void profileFilesUseOneGrantAndTheSameVersionBoundPreviewAsNewProfiles() {
        struct Reader final : LocalFileReader {
            int ordinaryCalls{};
            std::uint64_t next{1};
            ProfileFileContent input{"导入.CoNF", "DOMAIN,a.invalid,DIRECT\r\nMATCH,PROXY\r\n"};
            SourceContent readFile(AuthorizedFileRead, std::stop_token) override {
                ++ordinaryCalls;
                return ReadFailure::Unavailable;
            }
            ProfileFileResult readProfileFile(AuthorizedFileRead request,
                                              std::stop_token stop) override {
                if (request.token.value != next || request.instance != 8 ||
                    request.purpose != ImportFilePurpose::RoutingProfile)
                    return ReadFailure::Unauthorized;
                ++next;
                if (stop.stop_requested())
                    return ReadFailure::Cancelled;
                return input;
            }
        };
        auto files = std::make_shared<Reader>();
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        OfflineCatalog catalog(std::move(store), files);
        const auto initial = catalog.load();
        std::stop_source stop;
        stop.request_stop();
        QCOMPARE(std::get<ErrorCode>(catalog.previewProfileFile(1, 8, stop.get_token())),
                 ErrorCode::Cancelled);
        QCOMPARE(std::get<ErrorCode>(catalog.previewProfileFile(1, 8, {})),
                 ErrorCode::InvalidInput);
        const auto cancelled = std::get<HttpPreview>(catalog.previewProfileFile(2, 8, {}));
        QVERIFY(catalog.discard(cancelled.token));
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(cancelled.token, {1, 1})),
                 ErrorCode::StaleCatalog);
        const auto stale = std::get<HttpPreview>(catalog.previewProfileFile(3, 8, {}));
        const auto ready = std::get<HttpPreview>(catalog.previewProfileFile(4, 8, {}));
        QVERIFY(ready.name == "导入.conf" && ready.ruleCount == 2 &&
                ready.sizeBytes == files->input.rules.size());
        QVERIFY(memory.writes == 0 && catalog.reconcile() == initial);
        QCOMPARE(std::get<ErrorCode>(catalog.previewProfileFile(4, 8, {})),
                 ErrorCode::InvalidInput);
        const auto original = files->input.rules;
        files->input.rules = "MATCH,REJECT";
        const auto saved = std::get<OfflineSnapshot>(catalog.commitProfile(ready.token, {1, 1}));
        QVERIFY(saved.catalogRevision == 2 && saved.runtimeRevision == 1 && saved.nodes.empty());
        QVERIFY(saved.profiles.size() == 2 && saved.profiles.back().name == ready.name);
        QVERIFY(memory.data.profiles.size() == 1 && memory.data.profiles.front().rules == original);
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(stale.token, {2, 1})),
                 ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.previewProfileFile(5, 8, {})), ErrorCode::Conflict);
        QCOMPARE(std::get<ErrorCode>(catalog.previewProfile("导入", "MATCH,DIRECT")),
                 ErrorCode::Conflict);
        files->input = {"Other.conf", "MATCH,DIRECT\n[Proxy]\nname=fake"};
        QCOMPARE(std::get<ErrorCode>(catalog.previewProfileFile(6, 8, {})),
                 ErrorCode::InvalidInput);
        QVERIFY(files->ordinaryCalls == 0 && files->next == 7 && memory.writes == 1);
        QVERIFY(catalog.routing().defaultId == "builtin" &&
                catalog.routing().enabledId == "builtin");
    }

    void profileFilesNeverFallBackToUnnamedFileReads() {
        struct Legacy final : LocalFileReader {
            int calls{};
            SourceContent readFile(AuthorizedFileRead, std::stop_token) override {
                ++calls;
                return std::string{"MATCH,PROXY"};
            }
        };
        OfflineCatalog absent(std::make_unique<MemoryCatalog>());
        QCOMPARE(std::get<ErrorCode>(absent.previewProfileFile(1, 8, {})), ErrorCode::Unsupported);
        auto legacy = std::make_shared<Legacy>();
        OfflineCatalog catalog(std::make_unique<MemoryCatalog>(), legacy);
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        QCOMPARE(std::get<ErrorCode>(catalog.previewProfileFile(1, 8, {})), ErrorCode::Unsupported);
        QCOMPARE(legacy->calls, 0);
    }

    void directStartRequiresAnObservedRequestWithNoProxyAtEitherInspection() {
        struct Unverified final : ControlledSessionRuntime {
            bool after{};
            int fault{};
            SessionRouteFacts inspectRoute(const SessionStartRequest& input,
                                           LeaseBinding binding) override {
                auto facts = ControlledSessionRuntime::inspectRoute(input, binding);
                if (facts.held == after) {
                    switch (fault) {
                    case 0:
                        facts.proxyHits.reset();
                        break;
                    case 1:
                        facts.proxyHits = 1;
                        break;
                    case 2:
                        facts.activeNodeId = input.nodeId;
                        break;
                    default:
                        facts.requestSucceeded = false;
                    }
                }
                return facts;
            }
        };
        for (bool after : {false, true}) {
            for (int fault = 0; fault != 4; ++fault) {
                Unverified runtime;
                runtime.after = after;
                runtime.fault = fault;
                VerifiedSession session(runtime);
                QVERIFY(!session.start({1, 9, 2, 3, 2, {}, ControlMode::Direct}));
                QVERIFY(!runtime.requests.load() &&
                        runtime.directRequests.load() == (after ? 2u : 1u) &&
                        runtime.writes.load() == (after ? 2u : 0u) && runtime.idle());
            }
        }
    }

    void directSelectionDefersProxyWorkUntilReturningToGlobalOrRules() {
        for (auto destination : {ControlMode::Rule, ControlMode::Global}) {
            struct Service final : ControlledSessionRuntime {
                std::stop_source stop;
                bool stopAfterRead{}, hideHits{}, wrongTarget{};
                OnlineReloadFacts inspectReload(std::stop_token token) override {
                    auto facts = ControlledSessionRuntime::inspectReload(token);
                    if (hideHits)
                        facts.proxyHits.reset();
                    if (wrongTarget)
                        ++facts.selectedId;
                    if (stopAfterRead)
                        stop.request_stop();
                    return facts;
                }
            } runtime;
            VerifiedSession session(runtime);
            auto store = std::make_unique<MemoryCatalog>();
            auto& saved = *store;
            saved.data = {{3, 2}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 81, "B"}}, 2};
            saved.data.routeMode = ControlMode::Direct;
            runtime.initialMembers = {2, 3};
            runtime.rejectedNode = 2;
            runtime.timeoutNode = 3;
            OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
            const auto initial = std::get<OfflineSnapshot>(catalog.load());
            QVERIFY(session.start({1, 9, 2, 3, 2, {}, ControlMode::Direct}));
            const auto binding = runtime.inspectReload({}).binding;
            QVERIFY(runtime.held.load() && !runtime.activeNode.load() &&
                    runtime.selectedNode.load() == 2 && !runtime.requestFor(routingProbeDomain) &&
                    !runtime.requests.load());
            QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {3, 2}, 9, {})),
                     ErrorCode::StaleRuntime);
            QCOMPARE(std::get<ErrorCode>(catalog.selectDirect(3, {3, 2}, 8, {})),
                     ErrorCode::StaleRuntime);
            QCOMPARE(std::get<ErrorCode>(catalog.selectDirect(3, {3, 1}, 9, {})),
                     ErrorCode::StaleRuntime);
            QCOMPARE(std::get<ErrorCode>(catalog.selectDirect(3, {2, 2}, 9, {})),
                     ErrorCode::StaleCatalog);
            QCOMPARE(std::get<ErrorCode>(catalog.selectDirect(4, {3, 2}, 9, {})),
                     ErrorCode::InvalidInput);
            runtime.stopAfterRead = true;
            QCOMPARE(
                std::get<ErrorCode>(catalog.selectDirect(3, {3, 2}, 9, runtime.stop.get_token())),
                ErrorCode::Cancelled);
            runtime.stopAfterRead = false;
            runtime.hideHits = true;
            QCOMPARE(std::get<ErrorCode>(catalog.selectDirect(3, {3, 2}, 9, {})),
                     ErrorCode::StaleRuntime);
            runtime.hideHits = false;
            QVERIFY(!saved.writes && std::get<OfflineSnapshot>(catalog.reconcile()) == initial);
            const auto select = [&](std::uint64_t id, std::uint64_t revision) {
                return std::get<OfflineSnapshot>(catalog.selectDirect(id, {3, revision}, 9, {}));
            };
            QVERIFY(select(3, 2).runtimeRevision == 3 && select(2, 3).runtimeRevision == 4);
            const auto selected = select(3, 4);
            const auto held = runtime.inspectReload({});
            QVERIFY(selected.routeMode == ControlMode::Direct && selected.runtimeRevision == 5 &&
                    selected.selected == 3 && selected.nodes == initial.nodes &&
                    selected.catalogRevision == 3 && held.selectedId == 2 && !held.activeNodeId &&
                    held.runtimeRevision == 2 && held.proxyHits == 0 && held.requestSucceeded &&
                    held.binding == binding && !runtime.preflights.load() &&
                    !runtime.selectionWrites.load() && !runtime.reloadWrites.load() &&
                    !runtime.requests.load() && saved.writes == 3);
            const auto change = [&] {
                return catalog.setRouteMode(destination, {3, 5}, 9, {}, {});
            };
            runtime.wrongTarget = true;
            QCOMPARE(std::get<ErrorCode>(change()), ErrorCode::StaleRuntime);
            runtime.wrongTarget = false;
            QCOMPARE(std::get<ErrorCode>(change()), ErrorCode::Unavailable);
            QVERIFY(!runtime.reloadWrites.load() && runtime.lastPreparedNode.load() == 3 &&
                    !runtime.requests.load() && saved.writes == 3);
            runtime.timeoutNode = 0;
            runtime.failProbeNode = true;
            QCOMPARE(std::get<ErrorCode>(change()), ErrorCode::Unavailable);
            QVERIFY(runtime.reloadWrites.load() == 2 &&
                    runtime.routeMode.load() == ControlMode::Direct &&
                    runtime.selectedNode.load() == 2 && !runtime.activeNode.load() &&
                    runtime.routeFor(routingProbeDomain) == "DIRECT" &&
                    std::get<OfflineSnapshot>(catalog.reconcile()) == selected);
            saved.fail = true;
            QCOMPARE(std::get<ErrorCode>(change()), ErrorCode::Unavailable);
            QVERIFY(runtime.reloadWrites.load() == 4 && runtime.selectedNode.load() == 2 &&
                    runtime.inspectReload({}).runtimeRevision == 2 && !runtime.activeNode.load());
            saved.fail = false;
            const auto returned = std::get<OfflineSnapshot>(change());
            QVERIFY(returned.routeMode == destination && returned.runtimeRevision == 6 &&
                    returned.selected == 3 && runtime.inspectReload({}).binding == binding &&
                    runtime.requestFor(routingProbeDomain) == 3 && runtime.activeNode.load() == 3 &&
                    runtime.reloadWrites.load() == 5 && runtime.acquisitions.load() == 1);
            QVERIFY(session.stop() && runtime.idle());
        }
    }

    void directAppendAndRestartUseTheLastConfirmedChoiceWithoutAProxyRequest() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{3, 2}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 81, "B"}}, 2};
        saved.data.routeMode = ControlMode::Direct;
        runtime.initialMembers = {2, 3};
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).routeMode == ControlMode::Direct);
        QVERIFY(session.start({1, 9, 2, 3, 2, {}, ControlMode::Direct}));
        QVERIFY(std::get<OfflineSnapshot>(catalog.selectDirect(3, {3, 2}, 9, {})).selected == 3);
        const auto node = std::get<HttpPreview>(catalog.preview(
            "three.invalid", 82, "C", {}, {}, {}, {}, LocalPasswordProtocol::Http, {}, false, 9));
        const auto added =
            std::get<OfflineSnapshot>(catalog.commitOnline(node.token, {3, 3}, 9, {}));
        const auto facts = runtime.inspectReload({});
        QVERIFY(added.routeMode == ControlMode::Direct && added.selected == 3 &&
                facts.selectedId == 3 && !facts.activeNodeId && facts.runtimeRevision == 3 &&
                facts.catalogRevision == 4 && facts.proxyHits == 0 &&
                runtime.loadedMembers.load() == 3 && !runtime.requests.load());
        QVERIFY(std::get<OfflineSnapshot>(catalog.selectDirect(4, {4, 3}, 9, {})).selected == 4);
        QVERIFY(session.stop() && runtime.idle());
        runtime.initialMembers.push_back(4);
        QVERIFY(session.start({2, 10, 4, 4, 4, {}, ControlMode::Direct}));
        QVERIFY(!runtime.requests.load() && !runtime.activeNode.load() &&
                runtime.selectedNode.load() == 4);
        const auto confirmed = std::get<OfflineSnapshot>(
            catalog.setRouteMode(ControlMode::Global, {4, 4}, 10, {}, {}));
        QVERIFY(confirmed.selected == 4 && runtime.lastPreparedNode.load() == 4 &&
                runtime.request() == 4);
        QVERIFY(session.stop() && runtime.idle());
    }

    void startRequiresTheRequestedModeBeforeAndAfterAcquisition() {
        struct WrongMode final : ControlledSessionRuntime {
            bool after{};
            bool missing{};
            SessionRouteFacts inspectRoute(const SessionStartRequest& input,
                                           LeaseBinding binding) override {
                auto facts = ControlledSessionRuntime::inspectRoute(input, binding);
                if (facts.held == after) {
                    if (missing)
                        facts.routeMode.reset();
                    else
                        facts.routeMode = input.routeMode == ControlMode::Rule ? ControlMode::Global
                                                                               : ControlMode::Rule;
                }
                return facts;
            }
        };
        for (bool after : {false, true}) {
            for (auto mode : {ControlMode::Rule, ControlMode::Global, ControlMode::Direct}) {
                for (bool missing : {false, true}) {
                    WrongMode runtime;
                    runtime.after = after;
                    runtime.missing = missing;
                    VerifiedSession session(runtime);
                    QVERIFY(!session.start({1, 8, 2, 3, 2, {}, static_cast<ControlMode>(99)}));
                    QVERIFY(runtime.plans.load() == 0);
                    QVERIFY(!session.start({2, 9, 2, 3, 2, {}, mode}));
                    QVERIFY(runtime.acquisitions.load() == (after ? 1u : 0u) &&
                            runtime.writes.load() == (after ? 2u : 0u) &&
                            runtime.stops.load() == 1 && runtime.idle());
                }
            }
        }
    }

    void predictionNeedsTheActiveProfileAndBothVersionsWithoutTouchingTheRuntime() {
        ControlledSessionRuntime runtime;
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{3, 2},
                      {{2, "one.invalid", 80, "A"}},
                      2,
                      {{3, "Work.conf", "DOMAIN-SUFFIX,office.example,DIRECT\nMATCH,PROXY", 123}}};
        saved.data.activeProfileId = 3;
        saved.data.routeMode = ControlMode::Global;
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        const auto predict = [&](std::uint64_t id, CatalogVersions versions) {
            return catalog.predictDomainRoute(id, versions,
                                              "https://API.Office.Example:443/path?q=x");
        };
        QCOMPARE(std::get<ErrorCode>(predict(3, {3, 2})), ErrorCode::Unavailable);
        const auto before = std::get<OfflineSnapshot>(catalog.load());
        QCOMPARE(before.defaultProfileId, 1u);
        QCOMPARE(std::get<ErrorCode>(predict(1, {3, 2})), ErrorCode::Conflict);
        QCOMPARE(std::get<ErrorCode>(predict(0, {3, 2})), ErrorCode::Conflict);
        QCOMPARE(std::get<ErrorCode>(predict(3, {2, 2})), ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(predict(3, {3, 3})), ErrorCode::StaleRuntime);
        const auto hit = std::get<LocalRoutePrediction>(predict(3, {3, 2}));
        QVERIFY(hit.mode == ControlMode::Global && hit.ruleLine == 1 &&
                hit.host == "api.office.example" && hit.matched == LocalRouteAction::direct &&
                hit.effective == LocalRouteAction::proxy);
        const auto unknown = std::get<LocalRoutePrediction>(
            catalog.predictDomainRoute(3, {3, 2}, "https://user@api.office.example"));
        QVERIFY(unknown.mode == ControlMode::Global && unknown.ruleLine == 0 &&
                unknown.host.empty() && unknown.matched == LocalRouteAction::unknown &&
                unknown.effective == LocalRouteAction::unknown);
        QVERIFY(std::get<OfflineSnapshot>(catalog.reconcile()) == before && !saved.writes);
        const auto restored =
            std::get<OfflineSnapshot>(catalog.setRouteMode(ControlMode::Rule, {3, 2}, 0, {}, {}));
        QVERIFY(restored.catalogRevision == 3 && restored.runtimeRevision == 3);
        QCOMPARE(std::get<ErrorCode>(predict(3, {3, 2})), ErrorCode::StaleRuntime);
        const auto retest =
            std::get<LocalRoutePrediction>(catalog.predictDomainRoute(3, {3, 3}, hit.host));
        QVERIFY(retest.mode == ControlMode::Rule && retest.ruleLine == hit.ruleLine &&
                retest.matched == hit.matched && retest.effective == LocalRouteAction::direct);
        QVERIFY(saved.writes == 1 && runtime.idle() && !runtime.requests.load() &&
                !runtime.plans.load() && !runtime.reloadReads.load() &&
                !runtime.reloadWrites.load());
    }

    void fallbackRechecksTheScopeAndManualSelectionStartsFromTheActualExit() {
        ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3, 4};
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{5, 2},
                      {{2, "one.invalid", 80, "A"},
                       {3, "two.invalid", 81, "B"},
                       {4, "other.invalid", 82, "C"}},
                      2,
                      {},
                      {{3, "Other", 123, {7}}}};
        saved.data.nodes.back().subscriptionId = 3;
        saved.data.fallbackEnabled = true;
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        const auto before = std::get<OfflineSnapshot>(catalog.load());
        QVERIFY(session.start({1, 9, 2, 5, 2}));
        const auto original = runtime.openRequest();
        const OnlineSelection change{9, 5, 2, 2, 3};
        std::stop_source cancelled;
        cancelled.request_stop();
        QVERIFY(!catalog.applyFallback(change, cancelled.get_token()));
        QVERIFY(!catalog.applyFallback({8, 5, 2, 2, 3}, {}));
        QVERIFY(!catalog.applyFallback({9, 4, 2, 2, 3}, {}));
        QVERIFY(!catalog.applyFallback({9, 5, 1, 2, 3}, {}));
        QVERIFY(!catalog.applyFallback({9, 5, 2, 3, 2}, {}));
        QVERIFY(!catalog.applyFallback({9, 5, 2, 2, 4}, {}));
        QVERIFY(!catalog.applyFallback({9, 5, 2, 2, 99}, {}));
        runtime.externalSetting = true;
        QVERIFY(!catalog.applyFallback(change, {}));
        runtime.externalSetting = false;
        runtime.liveServices = 0;
        QVERIFY(!catalog.applyFallback(change, {}));
        runtime.liveServices = 1;
        QVERIFY(!runtime.selectionWrites.load() && !saved.writes);

        runtime.rejectedNode = 2;
        QVERIFY(catalog.applyFallback(change, {}));
        runtime.rejectedNode = 0;
        QVERIFY(!catalog.applyFallback(change, {}));
        QVERIFY(runtime.selectedNode.load() == 2 && original.request() == 2 &&
                runtime.request() == 3 && runtime.inspectReload({}).runtimeRevision == 2 &&
                runtime.selectionWrites.load() == 1 && !runtime.preflights.load() &&
                !saved.writes && std::get<OfflineSnapshot>(catalog.reconcile()) == before);

        // 手选 C 条件写失败，恢复的是 A 的选择和 B 的出口。手选 A 只切出口。
        saved.fail = true;
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(4, {5, 2}, 9, {})),
                 ErrorCode::Unavailable);
        QVERIFY(runtime.selectedNode.load() == 2 && runtime.request() == 3 &&
                runtime.inspectReload({}).runtimeRevision == 2 && saved.writes == 1);
        saved.fail = false;
        QCOMPARE(std::get<ErrorCode>(
                     catalog.selectOnline(2, {5, 2}, 9, {}, OnlineSelection{9, 5, 2, 2, 2})),
                 ErrorCode::StaleRuntime);
        const auto restored =
            catalog.selectOnline(2, {5, 2}, 9, {}, OnlineSelection{9, 5, 2, 3, 2});
        QVERIFY(std::get<OfflineSnapshot>(restored) == before && runtime.request() == 2 &&
                runtime.inspectReload({}).runtimeRevision == 2 && saved.writes == 1);

        // 直接选中当前出口 B 仍须持久化，只有这一步推进运行版本。
        QVERIFY(catalog.applyFallback(change, {}));
        const auto promoted = std::get<OfflineSnapshot>(
            catalog.selectOnline(3, {5, 2}, 9, {}, OnlineSelection{9, 5, 2, 3, 3}));
        QVERIFY(promoted.selected == 3 && promoted.runtimeRevision == 3 &&
                promoted.catalogRevision == 5 && saved.writes == 2 && saved.data.selected == 3 &&
                runtime.request() == 3 && runtime.selectedNode.load() == 3 &&
                runtime.inspectReload({}).runtimeRevision == 3 && runtime.acquisitions.load() == 1);
        QVERIFY(session.stop() && runtime.idle());
    }

    void fallbackSurvivesFailedModeChangesAndEndsOnSuccessfulModeChangeOrStop() {
        ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{3, 2},
                      {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 81, "B"}},
                      2,
                      {},
                      {{3, "Work", 123, {7}}}};
        saved.data.nodes.back().subscriptionId = 3;
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        QVERIFY(!std::get<OfflineSnapshot>(catalog.load()).fallbackEnabled);
        QVERIFY(session.start({1, 9, 2, 3, 2}));
        QVERIFY(!catalog.applyFallback({9, 3, 2, 2, 3}, {}));
        const auto enabled =
            std::get<OfflineSnapshot>(catalog.setFallbackPolicy(true, 3, {3, 2}, 9, {}, {}));
        QVERIFY(enabled.runtimeRevision == 3 && catalog.applyFallback({9, 3, 3, 2, 3}, {}));
        const auto scene = std::get<OfflineSnapshot>(
            catalog.setRouteMode(ControlMode::Rule, {3, 3}, 9, {}, {}, 0));
        QVERIFY(scene.selectedScene == 0 && runtime.request() == 3 &&
                runtime.inspectReload({}).runtimeRevision == 2 && !runtime.reloadWrites.load());
        runtime.failModeReadback = true;
        QCOMPARE(std::get<ErrorCode>(catalog.setRouteMode(ControlMode::Global, {3, 4}, 9, {}, {})),
                 ErrorCode::Unavailable);
        QVERIFY(runtime.reloadWrites.load() == 2 && runtime.request() == 3 &&
                runtime.selectedNode.load() == 2 &&
                runtime.inspectReload({}).runtimeRevision == 2 &&
                std::get<OfflineSnapshot>(catalog.reconcile()) == scene);
        const auto global =
            std::get<OfflineSnapshot>(catalog.setRouteMode(ControlMode::Global, {3, 4}, 9, {}, {}));
        QVERIFY(global.selected == 2 && global.runtimeRevision == 5 && runtime.request() == 2 &&
                runtime.inspectReload({}).runtimeRevision == 5 && saved.writes == 3);

        // 新请求核对失败后不再写回已中断的旧出口，交给同一代归还。
        runtime.rejectedNode = 3;
        QVERIFY(!catalog.applyFallback({9, 3, 5, 2, 3}, {}));
        QVERIFY(!runtime.request() && runtime.selectionWrites.load() == 2 && saved.writes == 3);
        QVERIFY(session.stop() && runtime.idle());
        runtime.rejectedNode = 0;
        QVERIFY(session.start({2, 10, 2, 3, 5, {}, ControlMode::Global}));
        QVERIFY(runtime.request() == 2 && runtime.selectedNode.load() == 2);
        QVERIFY(session.stop() && runtime.idle());
    }

    void fallbackPolicyDoesNotReloadAndLosesItsScopeWhenTheGroupIsRemoved() {
        ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{3, 2},
                      {{2, "manual.invalid", 80, "A"}, {3, "work.invalid", 81, "B"}},
                      2,
                      {},
                      {{3, "Work", 123, {7}}}};
        saved.data.nodes.back().subscriptionId = 3;
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        const auto before = std::get<OfflineSnapshot>(catalog.load());
        QVERIFY(!before.fallbackEnabled && !before.fallbackGroupId);
        QVERIFY(session.start({1, 9, 2, 3, 2}));
        const auto change = [&](bool enabled, std::optional<std::uint64_t> group,
                                CatalogVersions expected = {3, 2}) {
            return catalog.setFallbackPolicy(enabled, group, expected, 9, {}, {});
        };
        QCOMPARE(std::get<ErrorCode>(change(false, 3)), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(change(true, 0)), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(change(true, 2)), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(change(true, 1, {2, 2})), ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(change(true, 1, {3, 1})), ErrorCode::StaleRuntime);
        std::stop_source cancelled;
        cancelled.request_stop();
        QCOMPARE(std::get<ErrorCode>(
                     catalog.setFallbackPolicy(true, 3, {3, 2}, 9, {}, cancelled.get_token())),
                 ErrorCode::Cancelled);
        QVERIFY(!saved.writes);
        const auto current = std::get<OfflineSnapshot>(change(true, {}));
        QVERIFY(current.fallbackEnabled && !current.fallbackGroupId &&
                current.runtimeRevision == 3);
        QCOMPARE(std::get<ErrorCode>(change(true, {}, {3, 3})), ErrorCode::Conflict);
        const auto local = std::get<OfflineSnapshot>(change(true, 1, {3, 3}));
        QVERIFY(local.fallbackEnabled && local.fallbackGroupId == 1 && local.runtimeRevision == 4);
        saved.fail = true;
        QCOMPARE(std::get<ErrorCode>(change(true, 3, {3, 4})), ErrorCode::Unavailable);
        QVERIFY(std::get<OfflineSnapshot>(catalog.reconcile()) == local);
        saved.fail = false;
        const auto work = std::get<OfflineSnapshot>(change(true, 3, {3, 4}));
        QVERIFY(work.fallbackEnabled && work.fallbackGroupId == 3 && work.runtimeRevision == 5 &&
                work.catalogRevision == 3 && work.nodes == before.nodes && work.selected == 2 &&
                !runtime.reloadReads.load() && !runtime.reloadWrites.load() &&
                !runtime.selectionWrites.load() && runtime.request() == 2);
        const auto deleted =
            std::get<OfflineSnapshot>(catalog.deleteSubscription(3, {3, 5}, 9, {}, {}));
        QVERIFY(!deleted.fallbackEnabled && !deleted.fallbackGroupId && deleted.selected == 2 &&
                deleted.catalogRevision == 4 && deleted.runtimeRevision == 5 &&
                runtime.reloadWrites.load() == 1 &&
                runtime.inspectReload({}).runtimeRevision == 5 && runtime.request() == 2 &&
                runtime.acquisitions.load() == 1);
        QVERIFY(session.stop() && runtime.idle());
        const auto enabled =
            std::get<OfflineSnapshot>(catalog.setFallbackPolicy(true, {}, {4, 5}, 0, {}, {}));
        QVERIFY(enabled.fallbackEnabled && std::get<OfflineSnapshot>(catalog.load()) == enabled);
        const auto cleared = std::get<OfflineSnapshot>(catalog.clear({4, 6}));
        QVERIFY(!cleared.fallbackEnabled && !cleared.fallbackGroupId && !cleared.selected &&
                cleared.catalogRevision == 5 && cleared.runtimeRevision == 7);
        QCOMPARE(std::get<ErrorCode>(catalog.setFallbackPolicy(true, {}, {5, 7}, 0, {}, {})),
                 ErrorCode::InvalidInput);
    }

    void simulatedScenesPersistAllNineMappingsAndExitWithoutChangingTheProfile() {
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {
            {3, 2}, {{2, "one.invalid", 80, "A"}}, 2, {{3, "Work.conf", "MATCH,PROXY", 123}}};
        saved.data.activeProfileId = saved.data.defaultProfileId = 3;
        OfflineCatalog catalog(std::move(store));
        const auto before = std::get<OfflineSnapshot>(catalog.load());
        QVERIFY(!before.selectedScene && before.routeMode == ControlMode::Rule);
        const auto invalid = static_cast<ControlMode>(99);
        QCOMPARE(std::get<ErrorCode>(
                     catalog.setSceneRouteMode(3, ControlMode::Global, {3, 2}, 0, {}, {})),
                 ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(catalog.setSceneRouteMode(0, invalid, {3, 2}, 0, {}, {})),
                 ErrorCode::InvalidInput);
        QCOMPARE(
            std::get<ErrorCode>(catalog.setRouteMode(ControlMode::Global, {3, 2}, 0, {}, {}, 0)),
            ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(
                     catalog.setSceneRouteMode(0, ControlMode::Global, {3, 1}, 0, {}, {})),
                 ErrorCode::StaleRuntime);
        std::stop_source cancelled;
        cancelled.request_stop();
        QCOMPARE(std::get<ErrorCode>(catalog.setSceneRouteMode(0, ControlMode::Direct, {3, 2}, 0,
                                                               {}, cancelled.get_token())),
                 ErrorCode::Cancelled);
        QVERIFY(!saved.writes);
        CatalogVersions versions{3, 2};
        for (std::size_t scene = 0; scene < before.sceneModes.size(); ++scene) {
            const auto enter = std::get<OfflineSnapshot>(
                catalog.setRouteMode(ControlMode::Rule, versions, 0, {}, {}, scene));
            ++versions.runtimeRevision;
            QVERIFY(enter.selectedScene == scene && enter.routeMode == ControlMode::Rule &&
                    enter.runtimeRevision == versions.runtimeRevision);
            for (const auto mode : {ControlMode::Global, ControlMode::Direct, ControlMode::Rule}) {
                const auto next = std::get<OfflineSnapshot>(
                    catalog.setSceneRouteMode(scene, mode, versions, 0, {}, {}));
                ++versions.runtimeRevision;
                QVERIFY(next.selectedScene == scene && next.sceneModes[scene] == mode &&
                        next.routeMode == mode && next.catalogRevision == 3 &&
                        next.runtimeRevision == versions.runtimeRevision &&
                        next.selected == before.selected && next.profiles == before.profiles &&
                        next.activeProfileId == 3 && next.defaultProfileId == 3 &&
                        std::get<OfflineSnapshot>(catalog.load()) == next);
                QCOMPARE(std::get<ErrorCode>(
                             catalog.setSceneRouteMode(scene, mode, versions, 0, {}, {})),
                         ErrorCode::Conflict);
            }
        }
        const auto exit =
            std::get<OfflineSnapshot>(catalog.setRouteMode(ControlMode::Rule, versions, 0, {}, {}));
        QVERIFY(!exit.selectedScene && exit.routeMode == ControlMode::Rule &&
                exit.runtimeRevision == versions.runtimeRevision + 1 && saved.writes == 13);
    }

    void sceneEditsPreserveExactLoadedVersionUntilAConfirmedReload() {
        struct Runtime final : ControlledSessionRuntime {
            bool wrongVersion{};
            OnlineReloadFacts inspectReload(std::stop_token stop) override {
                auto facts = ControlledSessionRuntime::inspectReload(stop);
                if (wrongVersion)
                    ++facts.runtimeRevision;
                return facts;
            }
        } runtime;
        runtime.initialMembers = {2, 3};
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{3, 2}, {{2, "a.invalid", 80, "A"}, {3, "b.invalid", 81, "B"}}, 2};
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 2);
        QVERIFY(session.start({1, 9, 2, 3, 2}));
        const auto global = ControlMode::Global;
        const auto direct = ControlMode::Direct;
        const auto rules = ControlMode::Rule;
        QVERIFY(std::get<OfflineSnapshot>(catalog.setSceneRouteMode(1, global, {3, 2}, 9, {}, {}))
                    .routeMode == rules);
        const auto mapped =
            std::get<OfflineSnapshot>(catalog.setSceneRouteMode(2, direct, {3, 3}, 9, {}, {}));
        QVERIFY(mapped.runtimeRevision == 4 && !mapped.selectedScene && mapped.routeMode == rules &&
                !runtime.reloadReads.load() && !runtime.reloadWrites.load());
        runtime.wrongVersion = true;
        QCOMPARE(std::get<ErrorCode>(catalog.setRouteMode(global, {3, 4}, 9, {}, {}, 1)),
                 ErrorCode::StaleRuntime);
        runtime.wrongVersion = false;
        const auto entered =
            std::get<OfflineSnapshot>(catalog.setRouteMode(rules, {3, 4}, 9, {}, {}, 0));
        QVERIFY(entered.selectedScene == 0 && !runtime.reloadWrites.load());
        QVERIFY(std::get<OfflineSnapshot>(catalog.selectOnline(3, {3, 5}, 9, {})).selected == 3);
        const auto selected = std::get<OfflineSnapshot>(catalog.selectOnline(2, {3, 6}, 9, {}));
        QVERIFY(selected.selected == 2 && selected.runtimeRevision == 7 &&
                runtime.inspectReload({}).runtimeRevision == 4);
        saved.fail = true;
        QCOMPARE(std::get<ErrorCode>(catalog.setSceneRouteMode(0, direct, {3, 7}, 9, {}, {})),
                 ErrorCode::Unavailable);
        QVERIFY(runtime.inspectReload({}).runtimeRevision == 4 && runtime.request() == 2 &&
                std::get<OfflineSnapshot>(catalog.reconcile()) == selected);
        saved.fail = false;
        const auto applied =
            std::get<OfflineSnapshot>(catalog.setSceneRouteMode(0, direct, {3, 7}, 9, {}, {}));
        QVERIFY(applied.selectedScene == 0 && applied.routeMode == direct &&
                applied.runtimeRevision == 8 && !runtime.request() &&
                runtime.inspectReload({}).runtimeRevision == 8);
        QVERIFY(std::get<OfflineSnapshot>(catalog.selectDirect(3, {3, 8}, 9, {})).selected == 3);
        QVERIFY(std::get<OfflineSnapshot>(catalog.setSceneRouteMode(2, rules, {3, 9}, 9, {}, {}))
                    .routeMode == direct);
        const auto work =
            std::get<OfflineSnapshot>(catalog.setRouteMode(global, {3, 10}, 9, {}, {}, 1));
        QVERIFY(work.selectedScene == 1 && work.sceneModes[1] == global &&
                work.routeMode == global && work.selected == 3 && runtime.request() == 3 &&
                runtime.inspectReload({}).runtimeRevision == 11 &&
                runtime.acquisitions.load() == 1);
        QVERIFY(session.stop() && runtime.idle());
    }

    void globalModeNeedsBothSelectorsAndAConfirmedProbeAndPreservesTheProfile() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{3, 2},
                      {{2, "one.invalid", 80, "A"}},
                      2,
                      {{3, "Work.conf", "DOMAIN,profile-probe.invalid,DIRECT\nMATCH,REJECT", 123}}};
        saved.data.activeProfileId = saved.data.defaultProfileId = 3;
        runtime.initialProfileId = 3;
        runtime.initialRoutingRules = saved.data.profiles.front().rules;
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        const auto before = std::get<OfflineSnapshot>(catalog.load());
        QVERIFY(session.start({1, 9, 2, 3, 2}));
        QVERIFY(runtime.routeFor(routingProbeDomain) == "DIRECT" &&
                !runtime.requestFor(routingProbeDomain));
        const auto change = [&](ControlMode mode, CatalogVersions expected = {3, 2}) {
            return catalog.setRouteMode(mode, expected, 9, {}, {});
        };
        const auto global = ControlMode::Global;
        const auto rules = ControlMode::Rule;
        QCOMPARE(std::get<ErrorCode>(change(static_cast<ControlMode>(99))),
                 ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(change(rules)), ErrorCode::Conflict);
        QCOMPARE(std::get<ErrorCode>(change(global, {2, 2})), ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(change(global, {3, 1})), ErrorCode::StaleRuntime);
        std::stop_source cancelled;
        cancelled.request_stop();
        QCOMPARE(
            std::get<ErrorCode>(catalog.setRouteMode(global, {3, 2}, 9, {}, cancelled.get_token())),
            ErrorCode::Cancelled);
        QVERIFY(!runtime.reloadReads.load() && !saved.writes);
        QCOMPARE(std::get<ErrorCode>(catalog.setRouteMode(global, {3, 2}, 8, {}, {})),
                 ErrorCode::StaleRuntime);
        runtime.reloadTimeout = true;
        QCOMPARE(std::get<ErrorCode>(change(global)), ErrorCode::Unavailable);
        runtime.reloadTimeout = false;
        QVERIFY(!runtime.reloadWrites.load());
        for (auto* fault :
             {&runtime.failModeReadback, &runtime.failGlobalBinding, &runtime.failRouteProbe,
              &runtime.failProbeNode, &runtime.failRoutingReadback}) {
            *fault = true;
            const auto writes = runtime.reloadWrites.load();
            QCOMPARE(std::get<ErrorCode>(change(global)), ErrorCode::Unavailable);
            QVERIFY(runtime.reloadWrites.load() == writes + 2 &&
                    runtime.routeMode.load() == rules &&
                    runtime.routeFor(routingProbeDomain) == "DIRECT" && !saved.writes &&
                    std::get<OfflineSnapshot>(catalog.reconcile()) == before);
        }
        saved.fail = true;
        QCOMPARE(std::get<ErrorCode>(change(global)), ErrorCode::Unavailable);
        QVERIFY(runtime.routeMode.load() == rules &&
                std::get<OfflineSnapshot>(catalog.reconcile()) == before);
        saved.fail = false;
        const auto changed = std::get<OfflineSnapshot>(change(global));
        const auto plan = std::get<ManagedRoutePlan>(catalog.prepareRouting({3, 3}, 1));
        const auto facts = runtime.inspectReload({});
        QVERIFY(changed.routeMode == global && changed.activeProfileId == 3 &&
                changed.defaultProfileId == 3 && changed.nodes == before.nodes &&
                changed.selected == before.selected && changed.profiles == before.profiles &&
                changed.catalogRevision == 3 && changed.runtimeRevision == 3 &&
                plan.routeMode == global && plan.routingRules == runtime.initialRoutingRules &&
                facts.globalSelectsGroup && facts.selectedId == 2 && facts.probeNodeId == 2 &&
                !facts.probeRuleLine && runtime.requestFor(routingProbeDomain) == 2);
        const auto node = std::get<HttpPreview>(catalog.preview(
            "two.invalid", 81, "B", {}, {}, {}, {}, LocalPasswordProtocol::Http, {}, false, 9));
        const auto added =
            std::get<OfflineSnapshot>(catalog.commitOnline(node.token, {3, 3}, 9, {}));
        QVERIFY(added.routeMode == global && added.selected == 2 &&
                runtime.requestFor(routingProbeDomain) == 2);
        runtime.failProbeNode = true;
        QCOMPARE(std::get<ErrorCode>(change(rules, {4, 3})), ErrorCode::Unavailable);
        QVERIFY(runtime.routeMode.load() == global && runtime.requestFor(routingProbeDomain) == 2);
        const auto restored = std::get<OfflineSnapshot>(change(rules, {4, 3}));
        QVERIFY(restored.routeMode == rules && restored.catalogRevision == 4 &&
                restored.runtimeRevision == 4 && restored.activeProfileId == 3 &&
                restored.defaultProfileId == 3 &&
                runtime.routeFor(routingProbeDomain) == "DIRECT" &&
                runtime.routeFor("other.invalid") == "REJECT" && runtime.held.load() &&
                runtime.request() == 2);
        QVERIFY(session.stop() && runtime.idle());
        const auto offline =
            std::get<OfflineSnapshot>(catalog.setRouteMode(global, {4, 4}, 0, {}, {}));
        QVERIFY(offline.routeMode == global && offline.runtimeRevision == 5 &&
                offline.catalogRevision == 4 &&
                std::get<OfflineSnapshot>(catalog.load()) == offline && runtime.idle());
    }

    void settingDefaultLeavesTheRunningPlanUntouchedUntilAnExplicitReload() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{3, 2},
                      {{2, "one.invalid", 80, "A"}},
                      2,
                      {{3, "Work.conf", "DOMAIN,edge.invalid,DIRECT\nMATCH,PROXY", 123}}};
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        const auto before = std::get<OfflineSnapshot>(catalog.load());
        QVERIFY(session.start({1, 9, 2, 3, 2}));
        QCOMPARE(std::get<ErrorCode>(catalog.setDefaultProfile(1, {3, 2})), ErrorCode::Conflict);
        QCOMPARE(std::get<ErrorCode>(catalog.setDefaultProfile(7, {3, 2})),
                 ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(catalog.setDefaultProfile(3, {3, 1})),
                 ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.setDefaultProfile(3, {2, 2})),
                 ErrorCode::StaleCatalog);
        QCOMPARE(saved.writes, 0);
        saved.fail = true;
        QCOMPARE(std::get<ErrorCode>(catalog.setDefaultProfile(3, {3, 2})), ErrorCode::Unavailable);
        QVERIFY(std::get<OfflineSnapshot>(catalog.reconcile()) == before);
        saved.fail = false;
        const auto changed = std::get<OfflineSnapshot>(catalog.setDefaultProfile(3, {3, 2}));
        QVERIFY(changed.defaultProfileId == 3 && changed.activeProfileId == 1 &&
                changed.catalogRevision == 4 && changed.runtimeRevision == 2 &&
                changed.nodes == before.nodes && changed.profiles == before.profiles &&
                changed.selected == before.selected && catalog.routing().defaultId == "3" &&
                catalog.routing().enabledId == "builtin");
        QVERIFY(!runtime.reloadReads.load() && !runtime.reloadWrites.load() &&
                !runtime.reloadPreflights.load() && runtime.loadedRevision.load() == 3 &&
                runtime.routeFor("edge.invalid") == "PROXY");
        // 只容许从已确认的原计划水位过渡，不能放宽到任意旧版本或未来版本。
        for (auto old : {2u, 5u}) {
            runtime.loadedRevision = old;
            QCOMPARE(std::get<ErrorCode>(catalog.activateProfile(3, {4, 2}, 9, {}, {})),
                     ErrorCode::StaleRuntime);
        }
        runtime.loadedRevision = 3;
        runtime.failRoutingReadback = true;
        QCOMPARE(std::get<ErrorCode>(catalog.activateProfile(3, {4, 2}, 9, {}, {})),
                 ErrorCode::Unavailable);
        QVERIFY(runtime.loadedRevision.load() == 3 && runtime.activeProfileId.load() == 1 &&
                runtime.routeFor("edge.invalid") == "PROXY" && runtime.reloadWrites.load() == 2 &&
                std::get<OfflineSnapshot>(catalog.reconcile()) == changed);
        const auto restored =
            std::get<OfflineSnapshot>(catalog.activateProfile(3, {4, 2}, 9, {}, {}));
        QVERIFY(restored.activeProfileId == 3 && restored.defaultProfileId == 3 &&
                restored.runtimeRevision == 3 && restored.catalogRevision == 4 &&
                runtime.routeFor("edge.invalid") == "DIRECT" && runtime.loadedRevision.load() == 4);
        const auto builtin = std::get<OfflineSnapshot>(catalog.setDefaultProfile(1, {4, 3}));
        QVERIFY(builtin.activeProfileId == 3 && builtin.defaultProfileId == 1 &&
                runtime.loadedRevision.load() == 4 && runtime.reloadWrites.load() == 3);
        const auto node = std::get<HttpPreview>(catalog.preview(
            "two.invalid", 81, "B", {}, {}, {}, {}, LocalPasswordProtocol::Http, {}, false, 9));
        const auto added =
            std::get<OfflineSnapshot>(catalog.commitOnline(node.token, {5, 3}, 9, {}));
        QVERIFY(added.activeProfileId == 3 && added.defaultProfileId == 1 &&
                added.catalogRevision == 6 && added.runtimeRevision == 3 &&
                runtime.loadedRevision.load() == 6 && runtime.routeFor("edge.invalid") == "DIRECT");
        QVERIFY(session.stop() && runtime.idle());
        const auto offline = std::get<OfflineSnapshot>(catalog.setDefaultProfile(3, {6, 3}));
        QVERIFY(offline.activeProfileId == 3 && offline.defaultProfileId == 3 &&
                std::get<OfflineSnapshot>(catalog.load()) == offline && runtime.idle());
    }

    void profileDetailsAndOfflineActivationPreserveTheOrderedRulesAndDefault() {
        ControlledSessionRuntime runtime;
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        QCOMPARE(std::get<ErrorCode>(catalog.profileRules(1, 1)), ErrorCode::Unavailable);
        QCOMPARE(std::get<OfflineSnapshot>(catalog.load()).activeProfileId, 1u);
        const std::string rules = "DOMAIN,edge.invalid,DIRECT\r\nMATCH,REJECT\r\n";
        const auto preview = std::get<HttpPreview>(catalog.previewProfile("Work", rules));
        const auto before = std::get<OfflineSnapshot>(catalog.commitProfile(preview.token, {1, 1}));
        QCOMPARE(std::get<ErrorCode>(catalog.profileRules(2, 1)), ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.profileRules(3, 2)), ErrorCode::InvalidInput);
        QVERIFY(std::get<std::string>(catalog.profileRules(2, 2)) == rules);
        QVERIFY(std::get<std::string>(catalog.profileRules(1, 2)) == "MATCH,PROXY\n");
        const auto activate = [&](std::uint64_t id, CatalogVersions expected) {
            return catalog.activateProfile(id, expected, 0, {}, {});
        };
        QCOMPARE(std::get<ErrorCode>(activate(3, {2, 1})), ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(activate(1, {2, 1})), ErrorCode::Conflict);
        QCOMPARE(std::get<ErrorCode>(activate(2, {1, 1})), ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(activate(2, {2, 2})), ErrorCode::StaleRuntime);
        QCOMPARE(memory.writes, 1);
        const auto enabled = std::get<OfflineSnapshot>(activate(2, {2, 1}));
        QVERIFY(!enabled.selected && enabled.profiles == before.profiles &&
                enabled.activeProfileId == 2 && enabled.catalogRevision == 2 &&
                enabled.runtimeRevision == 2 && catalog.routing().enabledId == "2" &&
                catalog.routing().defaultId == "builtin" && memory.writes == 2);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()) == enabled);
        const auto node = std::get<HttpPreview>(catalog.preview("one.invalid", 80, "A"));
        QCOMPARE(std::get<OfflineSnapshot>(catalog.commit(node.token, {2, 2})).activeProfileId, 2u);
        const auto plan = std::get<ManagedRoutePlan>(catalog.prepareRouting({3, 3}, 1));
        QVERIFY(plan.activeProfileId == 2 && plan.routingRules == rules && plan.selectedId == 3);
        const auto extra = std::get<HttpPreview>(catalog.previewProfile("More", "MATCH,DIRECT"));
        QCOMPARE(
            std::get<OfflineSnapshot>(catalog.commitProfile(extra.token, {3, 3})).activeProfileId,
            2u);
        const auto empty = std::get<OfflineSnapshot>(catalog.clear({4, 3}));
        QVERIFY(empty.nodes.empty() && empty.profiles.size() == 3 && empty.activeProfileId == 2);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()) == empty);
        const auto builtin = std::get<OfflineSnapshot>(activate(1, {5, 4}));
        QVERIFY(builtin.activeProfileId == 1 && builtin.runtimeRevision == 5 &&
                builtin.catalogRevision == 5 && builtin.profiles == empty.profiles);
        QVERIFY(!runtime.plans.load() && !runtime.reloadWrites.load() && runtime.idle());
    }

    void activeRuleAndObservedRouteMustAgreeBeforeSavingOrAppending() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        const std::string rules = "DOMAIN,profile-probe.invalid,DIRECT\r\nDOMAIN-SUFFIX,invalid,"
                                  "REJECT\r\nMATCH,DIRECT\r\n";
        saved.data = {{3, 2}, {{2, "one.invalid", 80, "A"}}, 2, {{3, "Work.conf", rules, 123}}};
        const auto before = saved.data;
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        QCOMPARE(std::get<OfflineSnapshot>(catalog.load()).activeProfileId, 1u);
        QVERIFY(session.start({1, 9, 2, 3, 2}));
        const auto activate = [&] { return catalog.activateProfile(3, {3, 2}, 9, {}, {}); };
        QVERIFY(runtime.routeFor(routingProbeDomain) == "PROXY");
        std::stop_source cancel;
        cancel.request_stop();
        QCOMPARE(std::get<ErrorCode>(catalog.activateProfile(3, {3, 2}, 9, {}, cancel.get_token())),
                 ErrorCode::Cancelled);
        QCOMPARE(std::get<ErrorCode>(catalog.activateProfile(3, {3, 2}, 10, {}, {})),
                 ErrorCode::StaleRuntime);
        runtime.reloadTimeout = true;
        QCOMPARE(std::get<ErrorCode>(activate()), ErrorCode::Unavailable);
        runtime.reloadTimeout = false;
        QCOMPARE(runtime.reloadWrites.load(), 0u);
        for (auto* fault :
             {&runtime.failRoutingReadback, &runtime.failRouteProbe, &runtime.failReloadReadback}) {
            *fault = true;
            QCOMPARE(std::get<ErrorCode>(activate()), ErrorCode::Unavailable);
            QVERIFY(catalog.settled() && !saved.writes && saved.data == before &&
                    runtime.activeProfileId.load() == 1 &&
                    runtime.routeFor(routingProbeDomain) == "PROXY");
        }
        saved.fail = true;
        QCOMPARE(std::get<ErrorCode>(activate()), ErrorCode::Unavailable);
        QVERIFY(saved.data == before && runtime.reloadWrites.load() == 8 &&
                runtime.routeFor(routingProbeDomain) == "PROXY");
        saved.fail = false;
        const auto activated = std::get<OfflineSnapshot>(activate());
        QVERIFY(activated.activeProfileId == 3 && activated.catalogRevision == 3 &&
                activated.runtimeRevision == 3 && activated.selected == 2 && saved.writes == 2);
        QVERIFY(runtime.activeProfileId.load() == 3 && runtime.request() == 2 &&
                runtime.routeFor(routingProbeDomain) == "DIRECT" &&
                runtime.routeFor("edge.invalid") == "REJECT" &&
                runtime.routeFor("outside.test") == "DIRECT");
        const auto node = std::get<HttpPreview>(catalog.preview(
            "two.invalid", 81, "B", {}, {}, {}, {}, LocalPasswordProtocol::Http, {}, false, 9));
        const auto appended =
            std::get<OfflineSnapshot>(catalog.commitOnline(node.token, {3, 3}, 9, {}));
        QVERIFY(appended.activeProfileId == 3 && appended.catalogRevision == 4 &&
                appended.runtimeRevision == 3 && runtime.routeFor("edge.invalid") == "REJECT");
        const auto restored =
            std::get<OfflineSnapshot>(catalog.activateProfile(1, {4, 3}, 9, {}, {}));
        QVERIFY(restored.activeProfileId == 1 && restored.catalogRevision == 4 &&
                restored.runtimeRevision == 4 && runtime.routeFor("edge.invalid") == "PROXY" &&
                runtime.acquisitions.load() == 1 && runtime.generation.load() == 9);
        QVERIFY(session.stop() && runtime.idle());
    }

    void newProfilesRemainInactiveAndSurviveNodeClearingAndReopening() {
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {{2, 2}, {{2, "fixture.invalid", 80, "Node"}}, 2};
        OfflineCatalog catalog(std::move(store));
        const auto initial = std::get<OfflineSnapshot>(catalog.load());
        const std::vector<OfflineProfile> builtin{{1, "default.conf", 0, 12}};
        QVERIFY(initial.profiles == builtin && memory.data.profiles.empty());
        const std::string rules = "DOMAIN,fixture.invalid,REJECT\r\nMATCH,DIRECT\r\n";
        const auto preview = std::get<HttpPreview>(catalog.previewProfile(" Work ", rules));
        QVERIFY(preview.name == "Work.conf" && preview.ruleCount == 2 &&
                preview.sizeBytes == rules.size());
        QCOMPARE(std::get<ErrorCode>(catalog.commit(preview.token, {2, 2})),
                 ErrorCode::InvalidInput);
        QVERIFY(catalog.commitDemoNodeList(preview.token, {2, 2}) == ErrorCode::InvalidInput);
        const auto manual = std::get<HttpPreview>(catalog.preview("node.invalid", 80, "Other"));
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(manual.token, {2, 2})),
                 ErrorCode::InvalidInput);
        QVERIFY(catalog.discard(manual.token));
        QVERIFY(memory.writes == 0 && std::get<OfflineSnapshot>(catalog.reconcile()) == initial);
        const auto next = std::get<OfflineSnapshot>(catalog.commitProfile(preview.token, {2, 2}));
        QVERIFY(next.catalogRevision == 3 && next.runtimeRevision == initial.runtimeRevision);
        QVERIFY(next.selected == initial.selected && next.nodes == initial.nodes);
        QVERIFY(next.profiles.size() == 2 && next.profiles.front() == builtin.front());
        const auto& summary = next.profiles.back();
        QVERIFY(summary.id == 3 && summary.name == preview.name && summary.updatedAtUtc > 0 &&
                summary.sizeBytes == rules.size());
        const std::vector<LocalRoutingProfile> saved{
            {3, summary.name, rules, summary.updatedAtUtc}};
        QVERIFY(memory.data.profiles == saved && memory.writes == 1);
        QVERIFY(catalog.routing().defaultId == "builtin" &&
                catalog.routing().enabledId == "builtin" && catalog.routing().revision == 1);
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(preview.token, {3, 2})),
                 ErrorCode::StaleCatalog);
        const auto cleared = std::get<OfflineSnapshot>(catalog.clear({3, 2}));
        QVERIFY(cleared.nodes.empty() && !cleared.selected && cleared.profiles == next.profiles);
        QVERIFY(memory.data.profiles == saved && memory.writes == 2);
        auto reopened = std::make_unique<MemoryCatalog>();
        reopened->data = memory.data;
        OfflineCatalog restored(std::move(reopened));
        QVERIFY(std::get<OfflineSnapshot>(restored.load()) == cleared);
    }

    void profilePreviewRejectsCancellationStaleVersionsAndFailedWritesWithoutReplay() {
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {{3, 2}, {{2, "a.invalid", 80, "A"}, {3, "b.invalid", 80, "B"}}, 2};
        OfflineCatalog catalog(std::move(store));
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        const auto create = [&] {
            return std::get<HttpPreview>(catalog.previewProfile("Work", "MATCH,PROXY")).token;
        };
        const auto cancel = create();
        QVERIFY(catalog.discard(cancel) && !catalog.discard(cancel));
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(cancel, {3, 2})),
                 ErrorCode::StaleCatalog);
        const auto badRevision = create();
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(badRevision, {3, 1})),
                 ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(badRevision, {3, 2})),
                 ErrorCode::StaleCatalog);
        QCOMPARE(memory.writes, 0);
        const auto beforeSelection = create();
        const auto selected = catalog.select(3, {3, 2});
        QVERIFY(std::holds_alternative<OfflineSnapshot>(selected));
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(beforeSelection, {3, 3})),
                 ErrorCode::StaleCatalog);
        const auto failed = create();
        memory.fail = true;
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(failed, {3, 3})),
                 ErrorCode::Unavailable);
        memory.fail = false;
        QCOMPARE(std::get<ErrorCode>(catalog.commitProfile(failed, {3, 3})),
                 ErrorCode::StaleCatalog);
        QVERIFY(catalog.reconcile() == selected && memory.data.profiles.empty() &&
                memory.writes == 2);
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.commitProfile(create(), {3, 3})));
        QVERIFY(memory.data.profiles.size() == 1 && memory.writes == 3);
    }

    void exportProjectsOnlyConfirmedPublicNamesAndProtocolTypes() {
        struct Writer final : NodeListExportWriter {
            std::vector<PublicExportNode> received;
            int calls{};
            ExportOutcome writeNodeList(AuthorizedExport target,
                                        std::span<const PublicExportNode> nodes,
                                        std::stop_token) override {
                ++calls;
                if (target.token.value != 7 || target.instance != 6)
                    return ExportFailure::Unauthorized;
                received.assign(nodes.begin(), nodes.end());
                return ExportReceipt{static_cast<std::uint32_t>(nodes.size()), 267};
            }
        };
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        memory.data = {{5, 2},
                       {{2, "private.invalid", 80, "Public", true, {42}},
                        {3,
                         "test.invalid",
                         1080,
                         "test.invalid:1080",
                         false,
                         {43},
                         {},
                         LocalPasswordProtocol::Socks5},
                        {4,
                         "2001:db8::1",
                         443,
                         "[2001:db8::1]:443",
                         true,
                         {44},
                         LocalVlessOptions{true, true}},
                        {5, "hidden.invalid", 8080, "hidden.invalid"}},
                       2};
        auto writer = std::make_shared<Writer>();
        OfflineCatalog catalog(std::move(store), {}, writer);
        const AuthorizedExport target{{7}, 6};
        QCOMPARE(std::get<ErrorCode>(catalog.exportNodes(target, 5, {})), ErrorCode::Unavailable);
        const auto before = catalog.load();
        QVERIFY(std::holds_alternative<OfflineSnapshot>(before));
        QCOMPARE(std::get<ErrorCode>(catalog.exportNodes(target, 4, {})), ErrorCode::StaleCatalog);
        QCOMPARE(writer->calls, 0);
        const auto demo = std::get<DemoPlan>(catalog.previewDemoSample(DemoPolicy::Skip, {}));
        QVERIFY(!catalog.commitDemoNodeList(demo.token, {5, 2}));
        const auto receipt = std::get<ExportReceipt>(catalog.exportNodes(target, 5, {}));
        QVERIFY(receipt.count == 4 && receipt.bytes == 267);
        const std::vector<PublicExportNode> expected{{"Public", "HTTP", "Local"},
                                                     {"SOCKS5 #3", "SOCKS5", "Local"},
                                                     {"VLESS #4", "VLESS", "Local"},
                                                     {"HTTP #5", "HTTP", "Local"}};
        QVERIFY(writer->received == expected);
        QCOMPARE(memory.writes, 0);
        QVERIFY(catalog.reconcile() == before);
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.favorite(2, false, {5, 2})));
        QCOMPARE(std::get<ErrorCode>(catalog.exportNodes(target, 5, {})), ErrorCode::StaleCatalog);
        QCOMPARE(writer->calls, 1);
    }

    void exportChecksTrimmedEndpointsAndPreservesOtherPublicLabels() {
        struct Writer final : NodeListExportWriter {
            std::vector<std::string> names;
            ExportOutcome writeNodeList(AuthorizedExport, std::span<const PublicExportNode> nodes,
                                        std::stop_token) override {
                for (const auto& node : nodes)
                    names.push_back(node.name);
                return ExportReceipt{static_cast<std::uint32_t>(nodes.size()), 304};
            }
        };
        auto store = std::make_unique<MemoryCatalog>();
        // 旧手动目录接收过窄不换行空格 U+202F，清单回读却会把纯空格名判为空。
        store->data = {{6, 2},
                       {{2, "private.invalid", 80, "\u3000private.invalid\u2009"},
                        {3, "test.invalid", 1080, " test.invalid:1080\u00a0"},
                        {4, "2001:db8::1", 443, "\u202f[2001:db8::1]:443\u205f"},
                        {5, "hidden.invalid", 8080, "\u202f"},
                        {6, "other.invalid", 1080, "\u3000Public name\u00a0"}},
                       2};
        auto writer = std::make_shared<Writer>();
        OfflineCatalog catalog(std::move(store), {}, writer);
        const auto before = catalog.load();
        QVERIFY(std::holds_alternative<OfflineSnapshot>(before));
        const auto result = catalog.exportNodes({{7}, 6}, 6, {});
        QVERIFY(std::holds_alternative<ExportReceipt>(result));
        const std::vector<std::string> expected{"HTTP #2", "HTTP #3", "HTTP #4", "HTTP #5",
                                                "\u3000Public name\u00a0"};
        QVERIFY(writer->names == expected);
        QVERIFY(catalog.reconcile() == before);
    }

    void demoSampleBypassesFileReaderAndSharesOnlyTheIsolatedGroup() {
        struct Reader final : LocalFileReader {
            int reads{};
            SourceContent readFile(AuthorizedFileRead, std::stop_token) override {
                ++reads;
                return std::string{R"([{"name":"Local 01","protocol":"HTTP"}])"};
            }
        };
        auto files = std::make_shared<Reader>();
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        OfflineCatalog catalog(std::move(store), files);
        const auto before = catalog.load();
        std::stop_source stopped;
        stopped.request_stop();
        const auto cancelled = catalog.previewDemoSample(DemoPolicy::Skip, stopped.get_token());
        QCOMPARE(std::get<ErrorCode>(cancelled), ErrorCode::Cancelled);
        const auto initial = std::get<DemoPlan>(catalog.previewDemoSample(DemoPolicy::Skip, {}));
        QVERIFY(initial.added == 2 && initial.count == 2);
        QVERIFY(catalog.discard(initial.token));
        QVERIFY(catalog.commitDemoNodeList(initial.token, {1, 1}) == ErrorCode::StaleCatalog);
        const auto next = std::get<DemoPlan>(catalog.previewDemoSample(DemoPolicy::Skip, {}));
        QCOMPARE(next.added, 2u);
        QCOMPARE(std::get<ErrorCode>(catalog.commit(next.token, {1, 1})), ErrorCode::InvalidInput);
        QVERIFY(!catalog.commitDemoNodeList(next.token, {1, 1}));
        QCOMPARE(files->reads, 0);
        // 独立发起文件查询，确认其同名判定可见已接收样例。
        const auto file = std::get<DemoPlan>(catalog.previewDemoNodeList(4, 7, {}));
        QCOMPARE(files->reads, 1);
        QCOMPARE(file.skipped, 1u);
        QCOMPARE(memory.writes, 0);
        QVERIFY(catalog.reconcile() == before);
    }

    void demoNodeListLeavesManualCandidateAndRealCatalogAlone() {
        struct Reader final : LocalFileReader {
            SourceContent input;
            int reads{};
            SourceContent readFile(AuthorizedFileRead request, std::stop_token stop) override {
                ++reads;
                if (request.instance != 7 || request.purpose != ImportFilePurpose::NodeList)
                    return ReadFailure::Unauthorized;
                if (request.token.value == 99)
                    throw std::runtime_error("private input");
                return stop.stop_requested() ? SourceContent{ReadFailure::Cancelled} : input;
            }
        };
        auto files = std::make_shared<Reader>();
        auto store = std::make_unique<MemoryCatalog>();
        auto& memory = *store;
        OfflineCatalog catalog(std::move(store), files);
        const auto before = catalog.load();
        QVERIFY(std::holds_alternative<OfflineSnapshot>(before));
        auto manual = std::get<HttpPreview>(catalog.preview("manual.invalid", 80, "A"));
        files->input = R"([{"name":"A","protocol":"HTTP"},{"name":"B","protocol":"VLESS"}])";
        const auto result = catalog.previewDemoNodeList(1, 7, {});
        const auto plan = std::get<DemoPlan>(result);
        QCOMPARE(plan.count, 2u);
        QCOMPARE(plan.added, 2u);
        QVERIFY((plan.token >> 62) == 2);
        QCOMPARE(std::get<ErrorCode>(catalog.commit(plan.token, {1, 1})), ErrorCode::InvalidInput);
        QVERIFY(catalog.commitDemoNodeList(manual.token, {1, 1}) == ErrorCode::InvalidInput);
        std::stop_source stopped;
        stopped.request_stop();
        const auto cancelled = catalog.previewDemoNodeList(2, 7, stopped.get_token());
        QCOMPARE(std::get<ErrorCode>(cancelled), ErrorCode::Cancelled);
        QCOMPARE(files->reads, 2);
        const auto wrongVersion = std::get<DemoPlan>(catalog.previewDemoNodeList(9, 7, {}));
        QVERIFY(catalog.commitDemoNodeList(wrongVersion.token, {2, 1}) == ErrorCode::StaleCatalog);
        QVERIFY(catalog.commitDemoNodeList(wrongVersion.token, {1, 1}) == ErrorCode::StaleCatalog);
        const auto stale = std::get<DemoPlan>(catalog.previewDemoNodeList(10, 7, {}));
        QVERIFY(catalog.commitDemoNodeList(stale.token, {1, 2}) == ErrorCode::StaleRuntime);
        QVERIFY(!catalog.discard(stale.token));
        const auto another = std::get<DemoPlan>(catalog.previewDemoNodeList(7, 7, {}));
        QVERIFY(!catalog.commitDemoNodeList(plan.token, {1, 1}));
        QVERIFY(catalog.commitDemoNodeList(plan.token, {1, 1}) == ErrorCode::StaleCatalog);
        QVERIFY(catalog.commitDemoNodeList(another.token, {1, 1}) == ErrorCode::StaleCatalog);
        const auto duplicate = std::get<DemoPlan>(catalog.previewDemoNodeList(8, 7, {}));
        QCOMPARE(duplicate.skipped, 2u);
        QVERIFY(catalog.discard(duplicate.token));
        QVERIFY(!catalog.discard(duplicate.token));
        QVERIFY(catalog.commitDemoNodeList(duplicate.token, {1, 1}) == ErrorCode::StaleCatalog);
        const auto old = std::get<DemoPlan>(catalog.previewDemoNodeList(11, 7, {}));
        const auto error = [&](std::uint64_t token) {
            return std::get<ErrorCode>(catalog.previewDemoNodeList(token, 7, {}));
        };
        files->input = R"([{"name":"A","protocol":"HTTP","password":"private"}])";
        QCOMPARE(error(3), ErrorCode::InvalidInput);
        files->input = ReadFailure::Unauthorized;
        QCOMPARE(error(4), ErrorCode::InvalidInput);
        files->input = ReadFailure::Expired;
        QCOMPARE(error(5), ErrorCode::RequestExpired);
        files->input = ReadFailure::TooLarge;
        QCOMPARE(error(6), ErrorCode::InvalidInput);
        QCOMPARE(error(99), ErrorCode::Unavailable);
        QCOMPARE(memory.writes, 0);
        QVERIFY(catalog.reconcile() == before);
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.commit(manual.token, {1, 1})));
        QCOMPARE(memory.writes, 1);
        QCOMPARE(memory.data.nodes.size(), 1u);
        QVERIFY(memory.data.nodes.front().host == "manual.invalid");
        QVERIFY(catalog.commitDemoNodeList(old.token, {2, 2}) == ErrorCode::StaleCatalog);
    }

    void shadowsocksPlanKeepsItsProtectedCredentialAndMethod() {
        struct PublicFields final : NodeListExportWriter {
            std::vector<PublicExportNode> received;
            ExportOutcome writeNodeList(AuthorizedExport, std::span<const PublicExportNode> nodes,
                                        std::stop_token) override {
                received.assign(nodes.begin(), nodes.end());
                return ExportReceipt{1, 55};
            }
        };
        auto writer = std::make_shared<PublicFields>();
        auto store = std::make_unique<MemoryCatalog>();
        store->data = {{2, 2},
                       {{2,
                         "local.invalid",
                         8388,
                         "West",
                         false,
                         {9},
                         {},
                         LocalPasswordProtocol::ShadowsocksAes128Gcm}},
                       2};
        OfflineCatalog catalog(std::move(store), {}, writer);
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        auto plan = catalog.prepareRouting({2, 2}, 1);
        auto* ready = std::get_if<ManagedRoutePlan>(&plan);
        QVERIFY(ready && ready->members.size() == 1 &&
                ready->members.front().passwordProtocol ==
                    ManagedPasswordProtocol::ShadowsocksAes128Gcm);
        QVERIFY(std::holds_alternative<ExportReceipt>(catalog.exportNodes({{7}, 6}, 2, {})));
        const std::vector<PublicExportNode> expected{{"West", "Shadowsocks", "Local"}};
        QVERIFY(writer->received == expected);
        QVERIFY(ready->members.front().authentication == ProtectedAuthentication{9} &&
                !ready->members.front().vless);
    }
    void trojanPlanCannotUseTheOtherPasswordContext() {
        auto store = std::make_unique<MemoryCatalog>();
        store->data = {{2, 2},
                       {{2,
                         "local.invalid",
                         443,
                         "West",
                         false,
                         {9},
                         {},
                         LocalPasswordProtocol::TrojanTls,
                         0,
                         "edge.example",
                         true}},
                       2};
        OfflineCatalog catalog(std::move(store));
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        auto plan = catalog.prepareRouting({2, 2}, 1);
        const auto* ready = std::get_if<ManagedRoutePlan>(&plan);
        QVERIFY(ready && ready->members.size() == 1 &&
                ready->members.front().passwordProtocol == ManagedPasswordProtocol::TrojanTls &&
                ready->members.front().certificateName == "edge.example" &&
                ready->members.front().passwordTcpFastOpen &&
                ready->members.front().authentication == ProtectedAuthentication{9});
    }
    void anonymousSocks5ArrivesAtThePlanWithItsType() {
        OfflineCatalog catalog(std::make_unique<MemoryCatalog>());
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        auto preview =
            catalog.preview("127.0.0.1", 1080, {}, {}, {}, {}, {}, LocalPasswordProtocol::Socks5);
        auto* issued = std::get_if<HttpPreview>(&preview);
        QVERIFY(issued && issued->name == "SOCKS5 #2");
        auto done = catalog.commit(issued->token, {1, 1});
        QVERIFY(std::holds_alternative<OfflineSnapshot>(done));
        auto plan = catalog.prepareRouting({2, 2}, 1);
        const auto* ready = std::get_if<ManagedRoutePlan>(&plan);
        QVERIFY(ready && ready->members.size() == 1 &&
                ready->members.front().passwordProtocol == ManagedPasswordProtocol::Socks5);
        QVERIFY(ready->members.front().authentication.empty() && !ready->members.front().vless);
    }
    void legacyUdpMustBeExplicitlyDisabledBeforePreparingTheFullPlan() {
        auto store = std::make_unique<MemoryCatalog>();
        auto* records = store.get();
        LocalVlessOptions legacy{};
        legacy.xudp = true;
        records->data = {
            {3, 2},
            {{2, "local.invalid", 8080, "H"}, {3, "old.invalid", 443, "V", true, {91}, legacy}},
            2};
        OfflineCatalog catalog(std::move(store));
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        QCOMPARE(std::get<ErrorCode>(catalog.prepareRouting({3, 2}, 1)), ErrorCode::Unsupported);
        const auto old = std::get<OfflineNodeDetails>(catalog.details(3, 3));
        QVERIFY(!old.udpForwarding && old.node.vless && old.node.vless->xudp);
        const LocalNodeEdit edit{3, 3, true};
        auto save = [&] {
            return catalog.preview(old.host, old.port, old.node.name, {}, {}, edit, legacy);
        };
        QCOMPARE(std::get<ErrorCode>(save()), ErrorCode::InvalidInput);
        QVERIFY(records->writes == 0 && records->data.nodes.back().vless->xudp);
        legacy.xudp = false;
        const auto token = std::get<HttpPreview>(save()).token;
        const auto result = std::get<OfflineSnapshot>(catalog.commit(token, {3, 2}));
        QVERIFY(result.selected == 2 && records->writes == 1 &&
                records->data.nodes.back().favorite);
        const auto plan =
            std::get<ManagedRoutePlan>(catalog.prepareRouting(records->data.versions, 1));
        auto& recovered = plan.members.back();
        QVERIFY(recovered.id == 3 && recovered.vless && !recovered.vless->xudp &&
                recovered.authentication == ProtectedAuthentication{91});
    }

    void favoriteRemovalSurvivesReopenButNeverMovesSelection() {
        auto store = std::make_unique<MemoryCatalog>();
        auto& observed = *store;
        observed.data = {
            {3, 2}, {{2, "a.example", 443, "同名", true}, {3, "b.example", 80, "同名"}}, 3};
        OfflineCatalog catalog(std::move(store));
        auto initial = std::get<OfflineSnapshot>(catalog.load());
        observed.fail = true;
        QCOMPARE(std::get<ErrorCode>(catalog.favorite(2, false, {3, 2})), ErrorCode::Unavailable);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()) == initial);
        observed.fail = false;
        QCOMPARE(std::get<ErrorCode>(catalog.favorite(2, false, {2, 2})), ErrorCode::StaleCatalog);
        auto after = std::get<OfflineSnapshot>(catalog.favorite(2, false, {3, 2}));
        QVERIFY(after.selected == 3 && !after.nodes[0].favorite && !after.nodes[1].favorite);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()) == after);
        QVERIFY(std::get<OfflineSnapshot>(catalog.favorite(2, false, {4, 2})) == after);
        QCOMPARE(observed.writes, 2);
    }
    void editingUpdatesOnlyTheOriginalSlot() {
        auto store = std::make_unique<MemoryCatalog>();
        auto& source = *store;
        source.data = {{3, 2}, {{2, "a.example", 100, "A"}, {3, "b.example", 200, "B"}}, 3};
        OfflineCatalog catalog(std::move(store));
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        auto preview = catalog.preview("new.example", 8080, "C", {}, {}, LocalNodeEdit{2, 3, true});
        auto token = std::get<HttpPreview>(preview).token;
        QCOMPARE(std::get<ErrorCode>(catalog.commit(token, {3, 1})), ErrorCode::StaleRuntime);
        auto saved = std::get<OfflineSnapshot>(catalog.commit(token, {3, 2}));
        QVERIFY(saved.selected == 3 && saved.nodes.size() == 2 && saved.nodes[0].id == 2 &&
                saved.nodes[0].name == "C" && saved.nodes[0].favorite);
        QCOMPARE(saved.runtimeRevision, 2u);
        QCOMPARE(source.data.nodes[0].host, "new.example");
        QCOMPARE(source.data.nodes[1].name, "B");
        QCOMPARE(std::get<ErrorCode>(catalog.commit(token, {4, 2})), ErrorCode::StaleCatalog);
        QCOMPARE(source.writes, 1);
    }

    void leaseAuthorizationIsSingleUseAndRequiresFreshReturn() {
        struct Port final : LeaseRecoveryPort, LeasedServicePort {
            LeaseBinding binding{1, 2, 3, 8080, 8888};
            ReturnFacts first{binding, ReturnState::Restored, EndpointReference::Absent, true};
            ReturnFacts last = first;
            unsigned delivered{};
            Acquisition acquire(LeaseBinding, std::stop_token) override {
                return Acquisition::Held;
            }
            ReturnFacts restore(LeaseBinding) override { return first; }
            ReturnFacts inspectReturn(LeaseBinding) override { return last; }
            bool stopAfterReturn(ReleasedLeasePermit permit) noexcept override {
                ++delivered;
                return permit.consume(binding) && !permit.consume(binding);
            }
        } port;
        LeaseRelease release(port.binding, port, port);
        for (auto state : {ReturnState::Unknown, ReturnState::StillOwned, ReturnState::Restored,
                           ReturnState::ExternalChange}) {
            port.first.state = state;
            for (auto ref : {EndpointReference::Unknown, EndpointReference::Present,
                             EndpointReference::Absent}) {
                port.first.reference = ref;
                port.first.settled = false;
                port.last = port.first;
                QVERIFY(!release.release());
                port.first.settled = true;
                port.last = port.first;
                port.last.reference = EndpointReference::Present;
                QVERIFY(!release.release());
            }
        }
        port.last = port.first;
        ++port.last.binding.watchId;
        QVERIFY(!release.release());
        port.last = port.first;
        port.last.settled = false;
        QVERIFY(!release.release());
        QCOMPARE(port.delivered, 0u);
        port.last = port.first;
        QVERIFY(release.release() && release.release());
        QCOMPARE(port.delivered, 1u);
    }

    void noProbeBeforeTwoDistinctOwnedPortsAndNoRetryBeforeRelease() {
        struct Lease final : SystemProxyLease {
            LeaseFacts inspectLease() const noexcept override {
                return {EndpointReference::Absent, true, true, true};
            }
        } lease;
        struct Stub final : ControlServicePort, CoreInspectionPort {
            int& checks;
            bool& clear;
            explicit Stub(int& c, bool& safe) : checks(c), clear(safe) {}
            std::optional<ControlIdentity> id;
            CoreInspectionPort& preflight() noexcept override { return *this; }
            InspectionResult inspect(InspectionPurpose) override {
                ++checks;
                return InspectionResult::Passed;
            }
            std::optional<InspectionIdentity> active() const noexcept override { return {}; }
            bool noListeners(InspectionIdentity) const noexcept override { return false; }
            bool stop(InspectionStopPermit) noexcept override { return false; }
            ControlResult launch(std::uint64_t generation) override {
                id = ControlIdentity{generation, 9999, 9999};
                return checks <= 2 ? ControlResult::PortInUse : ControlResult::Ready;
            }
            std::optional<ControlIdentity> activeService() const noexcept override { return id; }
            bool ownsController(ControlIdentity target) const noexcept override {
                return target == id;
            }
            bool listenersAccountedFor(ControlIdentity target) const noexcept override {
                return target == id && clear;
            }
            bool stopService(ControlStopPermit permit) noexcept override {
                if (!id || !permit.consume(*id))
                    return false;
                id.reset();
                return true;
            }
        };
        int checks = 0, probes = 0;
        bool safe = false;
        LoopbackForwarding flow(lease);
        auto create = [&](unsigned) { return std::make_unique<Stub>(checks, safe); };
        auto probe = [&](std::uint16_t) {
            ++probes;
            return true;
        };
        QCOMPARE(flow.verify(create, probe), ForwardingResult::RecoveryRequired);
        QCOMPARE(flow.verify(create, probe), ForwardingResult::RecoveryRequired);
        QCOMPARE(checks, 2);
        safe = true;
        QVERIFY(flow.release());
        checks = 0;
        QCOMPARE(flow.verify(create, probe), ForwardingResult::Failed);
        QCOMPARE(checks, 4);
        QCOMPARE(probes, 0);
    }

    void planRequiresExactSelectionAndBothRevisions() {
        auto store = std::make_unique<MemoryCatalog>();
        auto* observer = store.get();
        OfflineCatalog catalog(std::move(store));
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        QCOMPARE(std::get<ErrorCode>(catalog.prepareRouting({1, 1}, 1)), ErrorCode::Unavailable);
        for (auto port : {8080, 8081}) {
            const auto versions = observer->data.versions;
            auto preview = catalog.preview("127.0.0.1", port, "same");
            QVERIFY(std::holds_alternative<HttpPreview>(preview));
            QVERIFY(std::holds_alternative<OfflineSnapshot>(
                catalog.commit(std::get<HttpPreview>(preview).token, versions)));
        }
        const auto previous = observer->data.versions;
        QVERIFY(std::holds_alternative<OfflineSnapshot>(
            catalog.select(observer->data.nodes.back().id, previous)));
        QCOMPARE(std::get<ErrorCode>(catalog.prepareRouting(previous, 1)), ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.prepareRouting({1, 1}, 1)), ErrorCode::StaleCatalog);
        const auto prepared = catalog.prepareRouting(observer->data.versions, 1);
        auto* plan = std::get_if<ManagedRoutePlan>(&prepared);
        QVERIFY(plan && plan->members.size() == 2 && plan->selectedId == plan->members.back().id);
        QCOMPARE(observer->writes, 3);
    }

    void publicationWithoutMatchingEvidenceDoesNotOpenAnotherWrite() {
        auto store = std::make_unique<MemoryCatalog>();
        auto& evidence = *store;
        OfflineCatalog catalog(std::move(store));
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
        const auto preview = std::get<HttpPreview>(catalog.preview("demo.invalid", 80, "A"));
        QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.commit(preview.token, {1, 1})));
        const auto details = std::get<OfflineNodeDetails>(catalog.details(2, 2));
        QCOMPARE(details.node.name, std::string{"A"});
        QCOMPARE(std::get<ErrorCode>(catalog.rebuildPublication({2, 2})), ErrorCode::Unconfirmed);
        QCOMPARE(std::get<ErrorCode>(catalog.details(2, 2)), ErrorCode::Unconfirmed);
        QVERIFY(!catalog.settled());
        QCOMPARE(std::get<ErrorCode>(catalog.clear({2, 2})), ErrorCode::Unconfirmed);
        QCOMPARE(std::get<ErrorCode>(catalog.reconcile()), ErrorCode::Unconfirmed);
        QCOMPARE(evidence.writes, 1);
    }

    void controlWritesMustMatchTheObservedSelectionAndMode() {
        struct Observations final : ControlSelectionPort {
            ControlSelection state{ControlMode::Rule, ControlMember::Drop, ControlMember::Reject,
                                   true};
            WriteResponse response = WriteResponse::Accepted;
            int writes{}, reads{};
            bool mutate{};
            std::optional<ControlSelection> readSelection(ControlIdentity) override {
                ++reads;
                return state;
            }
            WriteResponse changeSelection(ControlIdentity, const ControlChange&) override {
                ++writes;
                if (mutate)
                    state.mode = ControlMode::Direct;
                return response;
            }
        } observations;
        ControlSelectionCheck check(observations, {3, 5000});
        QCOMPARE(check.apply(ControlMember::Reject), ReadbackResult::Unconfirmed);
        QCOMPARE(observations.writes, 1);
        QCOMPARE(observations.reads, 2);
        observations.response = WriteResponse::Rejected;
        QCOMPARE(check.apply(ControlMode::Global), ReadbackResult::RejectedUnchanged);
        observations.mutate = true;
        QCOMPARE(check.apply(ControlMode::Global), ReadbackResult::Unconfirmed);
        observations.response = WriteResponse::Unknown;
        QCOMPARE(check.apply(ControlMode::Global), ReadbackResult::Unconfirmed);
        observations.state.globalBound = false;
        QCOMPARE(check.apply(ControlMember::Pass), ReadbackResult::Unconfirmed);
        QCOMPARE(observations.writes, 4);
    }

    void controllerPermitHasOneGenerationAndOneRecipient() {
        struct Source final : SystemProxyLease {
            LeaseFacts facts{EndpointReference::Absent, true, true, true};
            mutable unsigned reads{};
            unsigned failAt{};
            LeaseFacts inspectLease() const noexcept override {
                if (++reads == failAt)
                    return {};
                return facts;
            }
        } lease;
        struct Service final : CoreInspectionPort, ControlServicePort {
            int launches{}, stops{}, checks{};
            ControlResult answer = ControlResult::Ready;
            bool noData = true, replayed{};
            std::optional<ControlIdentity> identity;
            CoreInspectionPort& preflight() noexcept override { return *this; }
            InspectionResult inspect(InspectionPurpose) override {
                ++checks;
                return InspectionResult::Passed;
            }
            std::optional<InspectionIdentity> active() const noexcept override { return {}; }
            bool noListeners(InspectionIdentity) const noexcept override { return false; }
            bool stop(InspectionStopPermit) noexcept override { return false; }
            ControlResult launch(std::uint64_t generation) override {
                ++launches;
                identity = ControlIdentity{generation, 5000};
                return answer;
            }
            std::optional<ControlIdentity> activeService() const noexcept override {
                return identity;
            }
            bool online = true;
            bool ownsController(ControlIdentity target) const noexcept override {
                return identity == target && online && noData;
            }
            bool listenersAccountedFor(ControlIdentity target) const noexcept override {
                return noData && target == identity;
            }
            bool stopService(ControlStopPermit permit) noexcept override {
                ++stops;
                auto target = *identity;
                if (stops == 1)
                    ++target.generation;
                if (stops == 2)
                    ++target.controlPort;
                const bool accepted = permit.consume(target);
                replayed |= permit.consume(*identity);
                if (accepted)
                    identity.reset();
                return accepted;
            }
        } service;
        ControlSession first(service, lease);
        QCOMPARE(first.start(), ControlResult::Ready);
        QCOMPARE(first.start(), ControlResult::Ready);
        QCOMPARE(service.launches, 1);
        QCOMPARE(service.checks, 2);
        lease.facts.neverApplied = false;
        QVERIFY(!first.release());
        lease.facts.neverApplied = true;
        lease.facts.endpointReference = EndpointReference::Present;
        QVERIFY(!first.release());
        lease.facts.endpointReference = EndpointReference::Absent;
        lease.failAt = lease.reads + 2;
        QVERIFY(!first.release());
        service.noData = false;
        QVERIFY(!first.release());
        service.noData = true;
        QCOMPARE(service.stops, 0);
        QVERIFY(!first.release() && !first.release());
        QVERIFY(first.release() && first.release());
        QCOMPARE(service.stops, 3);
        QVERIFY(!service.replayed);
        QCOMPARE(first.start(), ControlResult::Finished);
        ControlSession second(service, lease);
        QCOMPARE(second.start(), ControlResult::Ready);
        QVERIFY(first.generation() != second.generation());
        QVERIFY(!first.release());
        QCOMPARE(service.stops, 3);
        service.online = false;
        QCOMPARE(second.start(), ControlResult::RecoveryRequired);
        QVERIFY(second.release());
        service.online = true;
        service.answer = ControlResult::Unverified;
        ControlSession rejected(service, lease);
        QCOMPARE(rejected.start(), ControlResult::Unverified);
        QVERIFY(!service.identity);
        lease.facts.neverApplied = false;
        ControlSession unknown(service, lease);
        QCOMPARE(unknown.start(), ControlResult::RecoveryRequired);
        QCOMPARE(service.launches, 3);
    }

    void shortTaskFailurePreventsEveryLaterStage() {
        struct Stub final : CoreInspectionPort {
            int calls{};
            InspectionResult inspect(InspectionPurpose purpose) override {
                ++calls;
                return purpose == InspectionPurpose::Version ? InspectionResult::Passed
                                                             : InspectionResult::Rejected;
            }
            std::optional<InspectionIdentity> active() const noexcept override { return {}; }
            bool noListeners(InspectionIdentity) const noexcept override { return false; }
            bool stop(InspectionStopPermit) noexcept override { return false; }
        } stub;
        Resources facts;
        facts.lease = {EndpointReference::Absent, true, true};
        CoreInspection operations(stub, facts);
        QCOMPARE(operations.run(), InspectionResult::Rejected);
        QCOMPARE(stub.calls, 2);
    }
    void shortTaskReleaseRechecksLeaseAndBindsThePermitOnce() {
        struct Lease final : SystemProxyLease {
            mutable unsigned reads{};
            unsigned failOn{};
            LeaseFacts inspectLease() const noexcept override {
                if (++reads == failOn)
                    return {};
                return {EndpointReference::Absent, true, true};
            }
        } lease;
        struct Controlled final : CoreInspectionPort {
            mutable std::optional<InspectionIdentity> task;
            mutable unsigned checks{};
            unsigned starts{}, stops{};
            bool blocked{}, replace{}, replay{};
            InspectionResult inspect(InspectionPurpose purpose) override {
                ++starts;
                if (purpose == InspectionPurpose::Version)
                    return InspectionResult::Passed;
                task = InspectionIdentity{7, purpose};
                return InspectionResult::TimedOut;
            }
            std::optional<InspectionIdentity> active() const noexcept override { return task; }
            bool noListeners(InspectionIdentity current) const noexcept override {
                if (++checks == 2 && replace)
                    task = InspectionIdentity{8, current.purpose};
                return !blocked;
            }
            bool stop(InspectionStopPermit permit) noexcept override {
                ++stops;
                auto target = *task;
                if (stops == 1)
                    target.purpose = InspectionPurpose::Version;
                if (stops == 2)
                    ++target.id;
                auto transfer = std::move(permit);
                bool ok = transfer.consume(target);
                replay |= permit.consume(*task) || transfer.consume(*task);
                if (ok)
                    task.reset();
                return ok;
            }
        } port;
        CoreInspection inspection(port, lease);
        lease.failOn = 1;
        QCOMPARE(inspection.run(), InspectionResult::PendingRecovery);
        QCOMPARE(port.starts, 0u);
        port.blocked = true;
        QCOMPARE(inspection.run(), InspectionResult::PendingRecovery);
        QCOMPARE(port.starts, 2u);
        QCOMPARE(inspection.run(), InspectionResult::PendingRecovery);
        QCOMPARE(port.starts, 2u);
        port.blocked = false;
        lease.failOn = lease.reads + 2;
        QVERIFY(!inspection.release());
        port.checks = 0;
        port.replace = true;
        QVERIFY(!inspection.release());
        QCOMPARE(port.stops, 0u);
        QCOMPARE(port.task->id, 8u);
        QVERIFY(!inspection.release());
        QVERIFY(!inspection.release());
        QVERIFY(inspection.release());
        QVERIFY(inspection.release());
        QCOMPARE(port.stops, 3u);
        QVERIFY(!port.replay);
        QCOMPARE(inspection.run(), InspectionResult::TimedOut);
        QCOMPARE(port.starts, 4u);
        QCOMPARE(port.stops, 4u);
        QVERIFY(!port.active());
    }

    void startupRequiresEveryPriorLeaseFact() {
        struct Previous final : SystemProxyLease {
            LeaseFacts current;
            LeaseFacts inspectLease() const noexcept override { return current; }
        } previous;
        for (auto reference :
             {EndpointReference::Unknown, EndpointReference::Present, EndpointReference::Absent}) {
            for (bool settled : {false, true})
                for (bool stopped : {false, true}) {
                    previous.current = {reference, settled, stopped};
                    QCOMPARE(ConnectionSession::canStartDesktop(previous),
                             reference == EndpointReference::Absent && settled && stopped);
                }
        }
    }

    void onlineReloadNeedsEveryEntryMemberSelectorAndFinalRuleFact() {
        struct Broken final : ControlledSessionRuntime {
            int field{};
            bool injected{};
            OnlineReloadFacts inspectReload(std::stop_token stop) override {
                auto facts = ControlledSessionRuntime::inspectReload(stop);
                if (reloadWrites.load() != 1 || std::exchange(injected, true))
                    return facts;
                switch (field) {
                case 0:
                    ++facts.binding.generation;
                    break;
                case 1:
                    ++facts.binding.httpPort;
                    break;
                case 2:
                    ++facts.binding.controlPort;
                    break;
                case 3:
                    ++facts.binding.leaseId;
                    break;
                case 4:
                    ++facts.binding.watchId;
                    break;
                case 5:
                    facts.loopbackOwned = false;
                    break;
                case 6:
                    facts.held = false;
                    break;
                case 7:
                    facts.ruleMode = false;
                    break;
                case 8:
                    facts.memberIds.pop_back();
                    break;
                case 9:
                    std::swap(facts.memberIds.front(), facts.memberIds.back());
                    break;
                case 10:
                    facts.rejectFirst = false;
                    break;
                case 11:
                    facts.globalSelectsGroup = false;
                    break;
                case 12:
                    facts.selectedId = 3;
                    break;
                case 13:
                    facts.activeNodeId = 3;
                    break;
                case 14:
                    facts.finalMatchSelectsGroup = false;
                    break;
                case 15:
                    ++facts.catalogRevision;
                    break;
                case 16:
                    ++facts.runtimeRevision;
                    break;
                case 17:
                    ++facts.builtinRevision;
                    break;
                case 18:
                    facts.requestSucceeded = false;
                    break;
                case 19:
                    facts.activeProfileId = 0;
                    break;
                case 20:
                    facts.routingRules.clear();
                    break;
                case 21:
                    facts.probeRuleLine = 0;
                    break;
                case 22:
                    facts.probeAction.clear();
                    break;
                case 23:
                    facts.routeMode.reset();
                    break;
                case 24:
                    ++facts.probeNodeId;
                    break;
                default:
                    throw std::runtime_error("lost reload response");
                }
                return facts;
            }
        };
        for (int field = 0; field != 26; ++field) {
            Broken runtime;
            runtime.field = field;
            VerifiedSession session(runtime);
            auto store = std::make_unique<MemoryCatalog>();
            auto& saved = *store;
            saved.data = {{2, 2}, {{2, "one.invalid", 80, "A"}}, 2};
            OfflineCatalog catalog(std::move(store), {}, {}, {}, nullptr, &runtime);
            QVERIFY(catalog.canReloadOnline());
            QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 2);
            QVERIFY(session.start({1, 9, 2, 2, 2}));
            const auto token = std::get<HttpPreview>(catalog.preview(
                "two.invalid", 81, "B", {}, {}, {}, {}, LocalPasswordProtocol::Http, {}, true, 9));
            QCOMPARE(std::get<ErrorCode>(catalog.commitOnline(token.token, {2, 2}, 9, {})),
                     ErrorCode::Unavailable);
            QVERIFY(runtime.injected && catalog.settled());
            QCOMPARE(runtime.reloadWrites.load(), 2u);
            QCOMPARE(runtime.loadedMembers.load(), 1u);
            QCOMPARE(runtime.loadedRevision.load(), 2u);
            QCOMPARE(runtime.request(), 2u);
            QCOMPARE(saved.writes, 0);
            QVERIFY(session.stop() && runtime.idle());
        }
    }

    void singleSubscriptionRefreshHandlesFiveHundredRetainedIdentities() {
        auto store = std::make_unique<SubscriptionStore>();
        auto& saved = *store;
        saved.data = {{2, 2}, {}, 501, {}, {{2, "Existing", 123, {7}}}};
        std::string body = "proxies:\n";
        for (int i = 0; i < 500; ++i) {
            auto& node = saved.data.nodes.emplace_back(LocalNode{
                static_cast<std::uint64_t>(2 + i), "fixture.invalid", 1000 + i, "Old", i % 2 == 1});
            node.subscriptionId = 2;
            body += "- {name: New" + std::to_string(499 - i) +
                    ", type: http, server: fixture.invalid, port: " + std::to_string(1499 - i) +
                    "}\n";
        }
        auto reader = std::make_shared<RemoteProfileReader>();
        reader->result = std::move(body);
        OfflineCatalog catalog(std::move(store), {}, {}, reader);
        QVERIFY(catalog.canRefreshSubscriptions());
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 501);
        const auto start = std::chrono::steady_clock::now();
        const auto result = catalog.refreshSubscription(2, {2, 2}, 0, {}, {});
        const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start);
        qInfo() << "refresh members" << saved.data.nodes.size() << "elapsed-us" << elapsed.count();
        const auto& next = std::get<OfflineSnapshot>(result);
        QVERIFY(next.nodes.size() == 500 && next.selected == 501 && next.catalogRevision == 3 &&
                next.runtimeRevision == 2 && next.subscriptions.front().updatedAtUtc > 123);
        for (std::size_t i = 0; i < next.nodes.size(); ++i)
            QVERIFY(next.nodes[i].id == i + 2 && next.nodes[i].name == "New" + std::to_string(i) &&
                    next.nodes[i].favorite == (i % 2 == 1));
        QVERIFY(saved.writes == 1 && saved.opened == 1 && reader->calls == 1);
        // 只保留最后一项。删除 499 个前置成员不改变它的 ID 与既有引用。
        reader->result = std::string{
            "proxies:\n- {name: Last, type: http, server: fixture.invalid, port: 1499}\n"};
        const auto shortened =
            std::get<OfflineSnapshot>(catalog.refreshSubscription(2, {3, 2}, 0, {}, {}));
        QVERIFY(shortened.nodes.size() == 1 && shortened.nodes.front().id == 501 &&
                shortened.nodes.front().favorite && shortened.selected == 501);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()) == shortened);
    }

    void replacementOnlyPersistsAfterVerifiedReloadAndNeverRedownloads() {
        struct ReplacementStore final : MemoryCatalog {
            bool withSubscriptionSource(const LocalSubscription& group,
                                        const SubscriptionSourceReceiver& receive) override {
                if (group.id != 2 || group.protectedSource != ProtectedAuthentication{7})
                    return false;
                receive("https://fixture.invalid/old", "agent", "", 500);
                return true;
            }
            std::optional<ProtectedAuthentication>
            protectSubscriptionSource(std::uint64_t id, std::string_view url,
                                      std::string_view agent, std::string_view filter,
                                      std::uint32_t limit) override {
                if (id != 2 || url != "https://fixture.invalid/new" || agent != "agent" ||
                    !filter.empty() || limit != 500)
                    return {};
                return ProtectedAuthentication{8};
            }
        };
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        auto store = std::make_unique<ReplacementStore>();
        auto& saved = *store;
        saved.data = {{2, 2}, {{2, "one.invalid", 80, "A", true}}, 2, {}, {{2, "Work", 123, {7}}}};
        saved.data.nodes.front().subscriptionId = 2;
        const auto original = saved.data;
        auto reader = std::make_shared<RemoteProfileReader>();
        reader->result =
            std::string{"proxies:\n- {name: A2, type: http, server: one.invalid, port: 80}\n"};
        OfflineCatalog catalog(std::move(store), {}, {}, reader, &runtime, &runtime);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 2);
        QVERIFY(session.start({1, 9, 2, 2, 2}));
        const auto old = runtime.openRequest();
        const auto preview = [&] {
            return std::get<HttpPreview>(
                catalog.previewReplacement(2, "https://fixture.invalid/new", {2, 2}, {}, 9));
        };
        const auto replace = [&](std::uint64_t value) {
            return catalog.replaceSubscription(2, value, {2, 2}, 9, {}, {});
        };
        const auto first = preview();
        QVERIFY(first.name == "Work" && first.nodeCount == 1 && (first.token >> 61) == 7);
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscription(first.token, {2, 2})),
                 ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscriptionOnline(first.token, {2, 2}, 9, {})),
                 ErrorCode::InvalidInput);
        std::stop_source cancel;
        cancel.request_stop();
        QCOMPARE(std::get<ErrorCode>(catalog.replaceSubscription(2, first.token, {2, 2}, 9, {},
                                                                 cancel.get_token())),
                 ErrorCode::Cancelled);
        QCOMPARE(std::get<ErrorCode>(replace(first.token)), ErrorCode::StaleCatalog);
        QCOMPARE(
            std::get<ErrorCode>(catalog.replaceSubscription(2, preview().token, {2, 2}, 0, {}, {})),
            ErrorCode::StaleRuntime);
        QVERIFY(!runtime.reloadPreflights.load() && !saved.writes);
        runtime.reloadTimeout = true;
        const auto timedOut = preview().token;
        QCOMPARE(std::get<ErrorCode>(replace(timedOut)), ErrorCode::Unavailable);
        QCOMPARE(std::get<ErrorCode>(replace(timedOut)), ErrorCode::StaleCatalog);
        QVERIFY(saved.data == original && !runtime.reloadWrites.load());
        runtime.reloadTimeout = false;
        saved.fail = true;
        QCOMPARE(std::get<ErrorCode>(replace(preview().token)), ErrorCode::Unavailable);
        QVERIFY(saved.data == original && saved.writes == 1 && runtime.reloadWrites.load() == 2 &&
                runtime.loadedRevision.load() == 2 && runtime.request() == 2);
        saved.fail = false;
        const auto retry = preview().token;
        const auto reads = reader->calls;
        reader->result = RemoteReadFailure::Unavailable;
        const auto confirmed = std::get<OfflineSnapshot>(replace(retry));
        QVERIFY(reader->calls == reads && saved.writes == 2 && confirmed.catalogRevision == 3 &&
                confirmed.runtimeRevision == 2 && confirmed.selected == 2 &&
                confirmed.nodes.front().favorite && confirmed.nodes.front().name == "A2" &&
                confirmed.subscriptions.front().id == 2 &&
                confirmed.subscriptions.front().name == "Work" &&
                confirmed.subscriptions.front().updatedAtUtc > 123 &&
                saved.data.subscriptions.front().protectedSource == ProtectedAuthentication{8});
        QVERIFY(runtime.reloadWrites.load() == 3 && runtime.loadedRevision.load() == 3 &&
                old.request() == 2 && runtime.request() == 2);
        QVERIFY(session.stop() && runtime.idle());
    }

    void refreshFailureCancellationAndRetryKeepThePreviousService() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        auto store = std::make_unique<SubscriptionStore>();
        auto& saved = *store;
        saved.data = {
            {2, 2}, {{2, "one.invalid", 80, "A", true}}, 2, {}, {{2, "Existing", 123, {7}}}};
        saved.data.nodes.front().subscriptionId = 2;
        const auto original = saved.data;
        auto reader = std::make_shared<RemoteProfileReader>();
        OfflineCatalog catalog(std::move(store), {}, {}, reader, &runtime, &runtime);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 2);
        QVERIFY(session.start({1, 9, 2, 2, 2}));
        const auto refresh = [&] { return catalog.refreshSubscription(2, {2, 2}, 9, {}, {}); };
        QCOMPARE(std::get<ErrorCode>(catalog.refreshSubscription(1, {2, 2}, 9, {}, {})),
                 ErrorCode::InvalidInput);
        QCOMPARE(std::get<ErrorCode>(catalog.refreshSubscription(2, {2, 1}, 9, {}, {})),
                 ErrorCode::StaleRuntime);
        QVERIFY(!reader->calls && !saved.opened);
        reader->result = std::string{"proxies:\n"};
        QCOMPARE(std::get<ErrorCode>(refresh()), ErrorCode::InvalidInput);
        reader->result =
            std::string{"proxies:\n- {name: B, type: http, server: two.invalid, port: 81}\n"};
        QCOMPARE(std::get<ErrorCode>(refresh()), ErrorCode::Conflict);
        const std::string member = "- {name: A2, type: http, server: one.invalid, port: 80}\n";
        reader->result = "proxies:\n" + member + member;
        QCOMPARE(std::get<ErrorCode>(refresh()), ErrorCode::Conflict);
        reader->result = "proxies:\n" + member;
        std::stop_source cancel;
        reader->duringRead = [&] { cancel.request_stop(); };
        QCOMPARE(
            std::get<ErrorCode>(catalog.refreshSubscription(2, {2, 2}, 9, {}, cancel.get_token())),
            ErrorCode::Cancelled);
        reader->duringRead = {};
        QVERIFY(!runtime.reloadPreflights.load());
        runtime.reloadTimeout = true;
        QCOMPARE(std::get<ErrorCode>(refresh()), ErrorCode::Unavailable);
        runtime.reloadTimeout = false;
        runtime.failReloadReadback = true;
        QCOMPARE(std::get<ErrorCode>(refresh()), ErrorCode::Unavailable);
        QVERIFY(!saved.writes && saved.data == original && runtime.loadedRevision.load() == 2 &&
                runtime.reloadWrites.load() == 2 && runtime.request() == 2);
        const auto updated = std::get<OfflineSnapshot>(refresh());
        QVERIFY(updated.nodes.front().favorite && updated.nodes.front().name == "A2" &&
                updated.subscriptions.front().updatedAtUtc > 123 && saved.writes == 1 &&
                runtime.loadedRevision.load() == 3 && runtime.request() == 2);
        QVERIFY(session.stop() && runtime.idle());
    }

    void onlineSubscriptionRequiresVerifiedReloadBeforeSavingTheWholeNewGroup() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        auto store = std::make_unique<SubscriptionStore>();
        auto& saved = *store;
        saved.data = {{2, 2}, {{2, "one.invalid", 80, "A"}}, 2};
        saved.data.nodes.front().subscriptionId = 2;
        saved.data.subscriptions = {{2, "Existing", 123, {7}}};
        const auto original = saved.data;
        auto reader = std::make_shared<RemoteProfileReader>();
        reader->result =
            std::string{"proxies:\n- {name: B, type: http, server: two.invalid, port: 81}\n"
                        "- {name: C, type: socks5, server: three.invalid, port: 82}\n"};
        OfflineCatalog catalog(std::move(store), {}, {}, reader, &runtime, &runtime);
        QVERIFY(catalog.canSubscribeOnline());
        const auto initial = std::get<OfflineSnapshot>(catalog.load());
        QVERIFY(session.start({1, 9, 2, 2, 2}));
        const auto old = runtime.openRequest();
        const auto preview = [&] {
            return std::get<HttpPreview>(catalog.previewSubscription(
                "Next", {"https://fixture.invalid/list?key=private", "agent"}, "", 500, {}, 9));
        };
        const auto append = [&] {
            return catalog.commitSubscriptionOnline(preview().token, {2, 2}, 9, {});
        };
        std::stop_source cancel;
        cancel.request_stop();
        const auto token = preview().token;
        QCOMPARE(std::get<ErrorCode>(
                     catalog.commitSubscriptionOnline(token, {2, 2}, 9, {}, cancel.get_token())),
                 ErrorCode::Cancelled);
        QCOMPARE(std::get<ErrorCode>(catalog.commitSubscriptionOnline(token, {2, 2}, 9, {})),
                 ErrorCode::StaleCatalog);
        QVERIFY(!saved.seals && !runtime.reloadPreflights.load());
        runtime.reloadTimeout = true;
        QCOMPARE(std::get<ErrorCode>(append()), ErrorCode::Unavailable);
        QCOMPARE(runtime.reloadWrites.load(), 0u);
        runtime.reloadTimeout = false;
        runtime.failReloadReadback = true;
        QCOMPARE(std::get<ErrorCode>(append()), ErrorCode::Unavailable);
        QVERIFY(saved.data == original && !saved.writes && runtime.reloadWrites.load() == 2 &&
                runtime.loadedMembers.load() == 1 && runtime.loadedRevision.load() == 2);
        QCOMPARE(runtime.request(), 2u);
        const auto confirmed = std::get<OfflineSnapshot>(append());
        QVERIFY(confirmed.selected == 2 && confirmed.catalogRevision == 3 &&
                confirmed.runtimeRevision == 2 && confirmed.nodes.size() == 3 &&
                confirmed.subscriptions.size() == 2 &&
                confirmed.nodes.front() == initial.nodes.front() &&
                confirmed.subscriptions.front() == initial.subscriptions.front());
        const auto& group = confirmed.subscriptions.back();
        QVERIFY(group.id == 3 && group.name == "Next" && group.updatedAtUtc &&
                group.updatedAtUtc == saved.data.subscriptions.back().updatedAtUtc &&
                confirmed.nodes[1].subscriptionId == 3 && confirmed.nodes[2].subscriptionId == 3 &&
                confirmed.nodes[2].passwordProtocol == LocalPasswordProtocol::Socks5);
        QVERIFY(saved.writes == 1 && saved.seals == 3 && reader->calls == 4 &&
                saved.data.subscriptions.front() == original.subscriptions.front());
        QCOMPARE(runtime.loadedMembers.load(), 3u);
        QCOMPARE(runtime.reloadWrites.load(), 3u);
        QCOMPARE(runtime.generation.load(), 9u);
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QCOMPARE(old.request(), 2u);
        QCOMPARE(runtime.request(), 2u);
        QVERIFY(session.stop() && runtime.idle());
    }

    void onlineReloadTimeoutAndStoreRefusalLeaveTheOriginalServiceIntact() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{2, 2}, {{2, "one.invalid", 80, "A"}}, 2};
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 2);
        QVERIFY(session.start({1, 9, 2, 2, 2}));
        const auto old = runtime.openRequest();
        const auto append = [&] {
            const auto input = catalog.preview("two.invalid", 81, "B", {}, {}, {}, {},
                                               LocalPasswordProtocol::Http, {}, false, 9);
            return catalog.commitOnline(std::get<HttpPreview>(input).token, {2, 2}, 9, {});
        };
        runtime.reloadTimeout = true;
        QCOMPARE(std::get<ErrorCode>(append()), ErrorCode::Unavailable);
        QCOMPARE(runtime.reloadWrites.load(), 0u);
        QCOMPARE(saved.writes, 0);
        runtime.reloadTimeout = false;
        saved.fail = true;
        QCOMPARE(std::get<ErrorCode>(append()), ErrorCode::Unavailable);
        QCOMPARE(runtime.reloadWrites.load(), 2u);
        QCOMPARE(runtime.loadedMembers.load(), 1u);
        QCOMPARE(saved.writes, 1);
        saved.fail = false;
        const auto confirmed = std::get<OfflineSnapshot>(append());
        QVERIFY(confirmed.selected == 2 && confirmed.nodes.size() == 2 &&
                confirmed.catalogRevision == 3 && confirmed.runtimeRevision == 2);
        QCOMPARE(runtime.loadedMembers.load(), 2u);
        QCOMPARE(runtime.generation.load(), 9u);
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QCOMPARE(old.request(), 2u);
        QCOMPARE(runtime.request(), 2u);
        QCOMPARE(saved.writes, 2);
        QVERIFY(session.stop() && runtime.idle());
    }

    void preflightOutlivesCatalogAndOnlyAnExactPlanSkipsRepeatedPreparation() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        QVERIFY(session.start({1, 9, 2, 12, 7}));
        std::function<bool(OnlineSelection, std::stop_token)> prepare;
        {
            OfflineCatalog missing(nullptr);
            QVERIFY(!missing.selectionPreflight());
            OfflineCatalog source(nullptr, {}, {}, {}, &runtime);
            prepare = source.selectionPreflight();
        }
        const OnlineSelection plan{9, 12, 7, 2, 3};
        std::stop_source cancelled;
        cancelled.request_stop();
        QVERIFY(!prepare(plan, cancelled.get_token()) && !prepare({}, {}));
        QCOMPARE(runtime.preflights.load(), 0u);
        QVERIFY(prepare(plan, {}));
        QCOMPARE(runtime.preflights.load(), 1u);
        QCOMPARE(runtime.selectionReads.load(), 0u);
        QCOMPARE(runtime.selectionWrites.load(), 0u);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{12, 7}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 80, "B"}}, 2};
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 2);
        for (auto field : {&OnlineSelection::generation, &OnlineSelection::catalogRevision,
                           &OnlineSelection::runtimeRevision, &OnlineSelection::fromNodeId,
                           &OnlineSelection::toNodeId}) {
            auto stale = plan;
            ++(stale.*field);
            QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {12, 7}, 9, {}, stale)),
                     ErrorCode::StaleRuntime);
        }
        QCOMPARE(runtime.selectionWrites.load(), 0u);
        QCOMPARE(saved.writes, 0);
        runtime.activeNode = 3;
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {12, 7}, 9, {}, plan)),
                 ErrorCode::StaleRuntime);
        runtime.activeNode = 2;
        const auto applied = catalog.selectOnline(3, {12, 7}, 9, {}, plan);
        QVERIFY(std::get<OfflineSnapshot>(applied).selected == 3);
        QCOMPARE(runtime.preflights.load(), 1u);
        QCOMPARE(runtime.selectionWrites.load(), 1u);
        QCOMPARE(saved.writes, 1);
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {12, 7}, 9, {}, plan)),
                 ErrorCode::StaleRuntime);
        QCOMPARE(runtime.selectionWrites.load(), 1u);
        QVERIFY(session.stop() && runtime.idle());
    }

    void onlineSelectionVerifiesTargetBeforePersistingAndRevertsRejectedChanges() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.data = {{12, 7}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 80, "B"}}, 2};
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime);
        QVERIFY(catalog.canSelectOnline());
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 2);
        QVERIFY(session.start({1, 9, 2, 12, 7}));
        const auto old = runtime.openRequest();
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {11, 7}, 9, {})),
                 ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {12, 6}, 9, {})),
                 ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {12, 7}, 8, {})),
                 ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(4, {12, 7}, 9, {})),
                 ErrorCode::InvalidInput);
        QCOMPARE(runtime.preflights.load(), 0u);
        runtime.timeoutNode = 3;
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {12, 7}, 9, {})),
                 ErrorCode::Unavailable);
        QCOMPARE(runtime.selectionWrites.load(), 0u);
        runtime.timeoutNode = 0;
        runtime.rejectedNode = 3;
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {12, 7}, 9, {})),
                 ErrorCode::Unavailable);
        QCOMPARE(saved.writes, 0);
        QCOMPARE(runtime.selectionWrites.load(), 2u);
        QCOMPARE(runtime.request(), 2u);
        runtime.rejectedNode = 0;
        saved.fail = true;
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {12, 7}, 9, {})),
                 ErrorCode::Unavailable);
        QCOMPARE(saved.writes, 1);
        QCOMPARE(runtime.selectionWrites.load(), 4u);
        QCOMPARE(runtime.request(), 2u);
        QVERIFY(saved.data.selected == 2 && catalog.settled());
        saved.fail = false;
        const auto selected = std::get<OfflineSnapshot>(catalog.selectOnline(3, {12, 7}, 9, {}));
        QVERIFY(selected.selected == 3 && selected.catalogRevision == 12 &&
                selected.runtimeRevision == 8);
        QCOMPARE(runtime.request(), 3u);
        QCOMPARE(old.request(), 2u);
        QVERIFY(session.stop());
        QCOMPARE(old.request(), 0u);
    }

    void unknownOnlineCommitRequiresEvidenceBeforeRestoringOnlyTheOriginalService() {
        struct Ambiguous final : MemoryCatalog {
            bool committed{};
            mutable int inspections{};
            std::optional<CatalogWrite> change;
            CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& next) override {
                ++writes;
                change = write;
                if (committed)
                    data = next;
                return CommitState::Unknown;
            }
            std::optional<CommitReceipt> inspectCommit(std::string_view id) const override {
                if (!change || change->changeId != id || ++inspections < 3)
                    return {};
                return CommitReceipt{*change, committed ? CommitState::Committed
                                                        : CommitState::NotCommitted};
            }
        };
        for (const bool committed : {false, true}) {
            for (const bool stopped : {false, true}) {
                ControlledSessionRuntime runtime;
                VerifiedSession session(runtime);
                auto store = std::make_unique<Ambiguous>();
                auto& saved = *store;
                saved.committed = committed;
                saved.data = {
                    {12, 7}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 80, "B"}}, 2};
                OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime);
                QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 2);
                QVERIFY(session.start({1, 9, 2, 12, 7}));
                std::stop_source interruption;
                const auto change = catalog.selectOnline(3, {12, 7}, 9, interruption.get_token());
                QCOMPARE(std::get<ErrorCode>(change), ErrorCode::Unconfirmed);
                QVERIFY(!catalog.settled());
                QCOMPARE(std::get<ErrorCode>(catalog.select(2, {12, 7})), ErrorCode::Unconfirmed);
                QCOMPARE(std::get<ErrorCode>(catalog.reconcile()), ErrorCode::Unconfirmed);
                QCOMPARE(runtime.request(), 3u);
                QCOMPARE(runtime.selectionWrites.load(), 1u);
                if (stopped) {
                    interruption.request_stop();
                    QVERIFY(session.stop());
                }
                const auto final = std::get<OfflineSnapshot>(catalog.reconcile());
                QVERIFY(catalog.settled() && final.selected == (committed ? 3u : 2u));
                QVERIFY(final.verifiedCommit ==
                        (committed ? CommitState::Committed : CommitState::NotCommitted));
                QCOMPARE(runtime.selectionWrites.load(), committed || stopped ? 1u : 2u);
                QCOMPARE(runtime.request(), stopped ? 0u : (committed ? 3u : 2u));
                QCOMPARE(saved.writes, 1);
                QCOMPARE(saved.inspections, 3);
                QVERIFY(session.stop() && runtime.idle());
            }
        }
    }

    void unconfirmedCompensationCannotAdmitAnotherChangeOrRewriteTheCatalog() {
        struct Delayed final : ControlledSessionRuntime {
            bool rejectRestore{true};
            bool writeSelection(const OnlineSelection& change, std::stop_token stop) override {
                if (rejectRestore && change.toNodeId == 2)
                    return false;
                return ControlledSessionRuntime::writeSelection(change, stop);
            }
        } runtime;
        VerifiedSession session(runtime);
        auto store = std::make_unique<MemoryCatalog>();
        auto& saved = *store;
        saved.fail = true;
        saved.data = {{12, 7}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 80, "B"}}, 2};
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 2);
        QVERIFY(session.start({1, 9, 2, 12, 7}));
        QCOMPARE(std::get<ErrorCode>(catalog.selectOnline(3, {12, 7}, 9, {})),
                 ErrorCode::Unconfirmed);
        QCOMPARE(std::get<ErrorCode>(catalog.favorite(3, true, {12, 7})), ErrorCode::Unconfirmed);
        QCOMPARE(std::get<ErrorCode>(catalog.reconcile()), ErrorCode::Unconfirmed);
        QCOMPARE(runtime.request(), 3u);
        runtime.rejectRestore = false;
        const auto restored = std::get<OfflineSnapshot>(catalog.reconcile());
        QVERIFY(restored.selected == 2 && restored.verifiedCommit == CommitState::NotCommitted);
        QCOMPARE(saved.writes, 1);
        QCOMPARE(runtime.request(), 2u);
        QVERIFY(session.stop() && runtime.idle());
    }

    void returnReferenceInvalidatesUndeliveredPermitAndGuardRetryDoesNotStopTwice() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        QVERIFY(session.stop() && runtime.idle());
        QCOMPARE(runtime.restores.load(), 0u);
        QVERIFY(session.start({1, 2, 3, 4, 5}));
        runtime.reappearAtInspection = true;
        runtime.guardAlive = true;
        QVERIFY(!session.stop());
        QVERIFY(runtime.endpointReferenced.load() && !runtime.held.load());
        QCOMPARE(runtime.writes.load(), 2u);
        QCOMPARE(runtime.returnChecks.load(), 1u);
        QCOMPARE(runtime.permitDeliveries.load(), 0u);
        QCOMPARE(runtime.liveServices.load(), 1u);
        QCOMPARE(runtime.liveGuards.load(), 1u);
        QVERIFY(!session.stop());
        QCOMPARE(runtime.restores.load(), 2u);
        QCOMPARE(runtime.returnChecks.load(), 1u);
        QCOMPARE(runtime.permitDeliveries.load(), 0u);

        runtime.endpointReferenced = false;
        QVERIFY(!session.stop());
        QCOMPARE(runtime.restores.load(), 3u);
        QCOMPARE(runtime.returnChecks.load(), 2u);
        QCOMPARE(runtime.permitDeliveries.load(), 1u);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.liveServices.load(), 0u);
        QCOMPARE(runtime.liveGuards.load(), 1u);
        QVERIFY(!runtime.idle() && !session.stop());
        runtime.guardAlive = false;
        QVERIFY(session.stop() && session.stop() && runtime.idle());
        QCOMPARE(runtime.guardChecks.load(), 3u);
        QCOMPARE(runtime.restores.load(), 3u);
        QCOMPARE(runtime.writes.load(), 2u);
        QCOMPARE(runtime.permitDeliveries.load(), 1u);
        QCOMPARE(runtime.stops.load(), 1u);
    }

    void cancellationBeforeDispatchOrAfterFirstInspectionCannotAcquire() {
        struct Interrupt final : ControlledSessionRuntime {
            std::stop_source cancellation;
            SessionRouteFacts inspectRoute(const SessionStartRequest& request,
                                           LeaseBinding binding) override {
                auto facts = ControlledSessionRuntime::inspectRoute(request, binding);
                cancellation.request_stop();
                return facts;
            }
        } runtime;
        VerifiedSession session(runtime);
        SessionAdmission admission([&](const auto& request) { return session.start(request); });
        std::stop_source earlier;
        earlier.request_stop();
        const auto skipped = admission.start({1, 2, 3, 4, 5, earlier.get_token()});
        QCOMPARE(std::get<ErrorCode>(skipped), ErrorCode::Cancelled);
        QCOMPARE(runtime.plans.load(), 0u);
        const auto interrupted = admission.start({2, 3, 3, 4, 5, runtime.cancellation.get_token()});
        QCOMPARE(std::get<ErrorCode>(interrupted), ErrorCode::Cancelled);
        QCOMPARE(runtime.requests.load(), 1u);
        QCOMPARE(runtime.acquisitions.load(), 0u);
        QCOMPARE(runtime.writes.load(), 0u);
        QCOMPARE(runtime.guardChecks.load(), 1u);
        QVERIFY(session.stop());
        QCOMPARE(runtime.stops.load(), 1u);
    }

    void cancelledWriteWithoutReturnEvidenceRetainsTheOriginalLease() {
        struct Interrupt final : ControlledSessionRuntime {
            std::stop_source cancellation;
            bool tokenMatches{};
            Acquisition acquire(LeaseBinding binding, std::stop_token stop) override {
                tokenMatches = stop == cancellation.get_token();
                const auto result = ControlledSessionRuntime::acquire(binding, stop);
                uncertainReturn = true;
                cancellation.request_stop();
                return result;
            }
        } runtime;
        VerifiedSession session(runtime);
        SessionAdmission admission([&](const auto& request) { return session.start(request); });
        const auto result = admission.start({1, 2, 3, 4, 5, runtime.cancellation.get_token()});
        QCOMPARE(std::get<ErrorCode>(result), ErrorCode::Unconfirmed);
        QVERIFY(runtime.tokenMatches && runtime.held.load());
        QCOMPARE(runtime.requests.load(), 1u);
        QCOMPARE(runtime.stops.load(), 0u);
        QVERIFY(!session.stop());
        runtime.uncertainReturn = false;
        QVERIFY(session.stop());
        QCOMPARE(runtime.writes.load(), 2u);
        QCOMPARE(runtime.stops.load(), 1u);
    }

    void malformedInputAndConflictingEndpointsCannotStartAService() {
        struct Invalid final : ControlledSessionRuntime {
            std::uint16_t port{};
            LeaseBinding plan(const SessionStartRequest& request) const noexcept override {
                auto result = ControlledSessionRuntime::plan(request);
                result.httpPort = port;
                return result;
            }
        } runtime;
        VerifiedSession session(runtime);
        QVERIFY(!session.start({1, 2, 0, 4, 5}));
        QVERIFY(!session.start({1, 2, 3, 0, 5}));
        QVERIFY(!session.start({1, 2, 3, 4, 0}));
        QCOMPARE(runtime.plans.load(), 0u);
        for (const auto port : {0, 1023, 43001}) {
            runtime.port = static_cast<std::uint16_t>(port);
            QVERIFY(!session.start({1, 2, 3, 4, 5}));
        }
        QCOMPARE(runtime.plans.load(), 3u);
        QCOMPARE(runtime.requests.load(), 0u);
        QCOMPARE(runtime.acquisitions.load(), 0u);
        QCOMPARE(runtime.restores.load(), 0u);
    }

    void duplicateOrOlderServiceReceiptNeverPublishesANewGeneration() {
        SessionAdmission admission([](const SessionStartRequest& request) {
            return SessionStartReceipt::verified(request.requestId);
        });
        QCOMPARE(std::get<std::uint64_t>(admission.start({8, 1, 3, 4, 5})), 8u);
        QCOMPARE(std::get<ErrorCode>(admission.start({8, 2, 3, 4, 5})), ErrorCode::Unconfirmed);
        QCOMPARE(std::get<ErrorCode>(admission.start({7, 3, 3, 4, 5})), ErrorCode::Unconfirmed);
        QVERIFY(!SessionStartReceipt::verified(0));
    }

    void failedAuthenticationDoesNotAcquireAndSelectedBServesOnlyWhileHeld() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        SessionAdmission admission([&](const auto& request) { return session.start(request); });
        runtime.rejectedNode = 2;
        QCOMPARE(std::get<ErrorCode>(admission.start({1, 4, 2, 2, 2})), ErrorCode::Unavailable);
        QCOMPARE(runtime.requests.load(), 1u);
        QCOMPARE(runtime.acquisitions.load(), 0u);
        QCOMPARE(runtime.writes.load(), 0u);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.request(), 0u);
        const auto result = admission.start({2, 7, 3, 3, 3});
        QCOMPARE(std::get<std::uint64_t>(result), runtime.generation.load());
        QCOMPARE(runtime.requests.load(), 3u);
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QCOMPARE(runtime.request(), 3u);
        QVERIFY(session.stop() && session.stop());
        QCOMPARE(runtime.writes.load(), 2u);
        QCOMPARE(runtime.stops.load(), 2u);
        QCOMPARE(runtime.request(), 0u);
        // 同一代次不可再次取得服务，即便使用不同的请求号。
        QCOMPARE(std::get<ErrorCode>(admission.start({3, 7, 3, 3, 3})), ErrorCode::Unavailable);
        QCOMPARE(runtime.acquisitions.load(), 1u);
    }

    void bothInspectionsRequireMatchingRouteVersionsOwnershipAndHeldState() {
        struct Fault final : ControlledSessionRuntime {
            bool after{};
            int field{};
            SessionRouteFacts inspectRoute(const SessionStartRequest& start,
                                           LeaseBinding binding) override {
                auto facts = ControlledSessionRuntime::inspectRoute(start, binding);
                if (after != facts.held)
                    return facts;
                switch (field) {
                case 0:
                    ++facts.nodeId;
                    break;
                case 1:
                    ++facts.activeNodeId;
                    break;
                case 2:
                    ++facts.catalogRevision;
                    break;
                case 3:
                    ++facts.runtimeRevision;
                    break;
                case 4:
                    ++facts.binding.generation;
                    break;
                case 5:
                    ++facts.binding.httpPort;
                    break;
                case 6:
                    facts.loopbackOwned = false;
                    break;
                case 7:
                    facts.requestSucceeded = false;
                    break;
                case 8:
                    facts.held = !facts.held;
                    break;
                default:
                    throw std::runtime_error("no receipt");
                }
                return facts;
            }
        };
        for (const bool after : {false, true}) {
            for (int field = 0; field != 10; ++field) {
                Fault runtime;
                runtime.after = after;
                runtime.field = field;
                VerifiedSession session(runtime);
                QVERIFY(!session.start({1, 2, 3, 4, 5}));
                QCOMPARE(runtime.acquisitions.load(), after ? 1u : 0u);
                QCOMPARE(runtime.writes.load(), after ? 2u : 0u);
                QCOMPARE(runtime.stops.load(), 1u);
                QVERIFY(!runtime.held.load());
            }
        }
    }

    void existingAndLaterExternalSettingsArePreserved() {
        ControlledSessionRuntime runtime;
        VerifiedSession session(runtime);
        runtime.externalSetting = true;
        QVERIFY(!session.start({1, 2, 3, 4, 5}));
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QCOMPARE(runtime.writes.load(), 0u);
        QVERIFY(runtime.externalSetting.load());
        runtime.externalSetting = false;
        QVERIFY(session.start({2, 3, 3, 4, 5}));
        runtime.externalSetting = true;
        QCOMPARE(runtime.request(), 0u);
        QVERIFY(session.stop());
        QVERIFY(runtime.externalSetting.load());
        QCOMPARE(runtime.writes.load(), 1u);
        QCOMPARE(runtime.stops.load(), 2u);
    }

    void missingTakeoverReceiptRequiresReturnAndGuardExitBeforeAnotherStart() {
        struct LostReceipt final : ControlledSessionRuntime {
            Acquisition acquire(LeaseBinding binding, std::stop_token stop) override {
                const auto result = ControlledSessionRuntime::acquire(binding, stop);
                if (acquisitions.load() == 1) {
                    uncertainReturn = true;
                    throw std::runtime_error("no receipt");
                }
                return result;
            }
        } runtime;
        VerifiedSession session(runtime);
        SessionAdmission admission([&](const auto& request) { return session.start(request); });
        QCOMPARE(std::get<ErrorCode>(admission.start({1, 2, 3, 4, 5})), ErrorCode::Unconfirmed);
        QVERIFY(runtime.held.load());
        QVERIFY(!session.stop());
        QCOMPARE(runtime.stops.load(), 0u);
        QCOMPARE(std::get<ErrorCode>(admission.start({2, 3, 3, 4, 5})), ErrorCode::Unconfirmed);
        QCOMPARE(runtime.plans.load(), 1u);
        runtime.uncertainReturn = false;
        runtime.guardAlive = true;
        QVERIFY(!session.stop());
        QCOMPARE(runtime.stops.load(), 1u);
        const auto restores = runtime.restores.load();
        runtime.guardAlive = false;
        QVERIFY(session.stop());
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.restores.load(), restores);
        QCOMPARE(runtime.guardChecks.load(), 2u);
        const auto retry = admission.start({3, 4, 3, 4, 5});
        QCOMPARE(std::get<std::uint64_t>(retry), runtime.generation.load());
        QVERIFY(session.stop());
    }

    void subscriptionDeletionReloadsOnlyUnrelatedMembersAndRollsBackRefusedWrites() {
        ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3, 4};
        VerifiedSession session(runtime);
        auto store = std::make_unique<SubscriptionStore>();
        auto& saved = *store;
        saved.data = {{3, 2},
                      {{2, "one.invalid", 80, "A"},
                       {3, "two.invalid", 81, "B"},
                       {4, "three.invalid", 82, "C"}},
                      2,
                      {},
                      {{2, "Selected", 123, {7}}, {3, "Other", 124, {7}}}};
        saved.data.nodes[0].subscriptionId = 2;
        saved.data.nodes[1].subscriptionId = saved.data.nodes[2].subscriptionId = 3;
        const auto original = saved.data;
        OfflineCatalog catalog(std::move(store), {}, {}, {}, &runtime, &runtime);
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).selected == 2);
        QVERIFY(session.start({1, 9, 2, 3, 2}));
        const auto old = runtime.openRequest();
        std::stop_source cancel;
        cancel.request_stop();
        QCOMPARE(
            std::get<ErrorCode>(catalog.deleteSubscription(3, {3, 2}, 9, {}, cancel.get_token())),
            ErrorCode::Cancelled);
        QCOMPARE(std::get<ErrorCode>(catalog.deleteSubscription(2, {3, 2}, 9, {}, {})),
                 ErrorCode::Conflict);
        QVERIFY(!saved.writes && !runtime.reloadPreflights.load());
        saved.fail = true;
        QCOMPARE(std::get<ErrorCode>(catalog.deleteSubscription(3, {3, 2}, 9, {}, {})),
                 ErrorCode::Unavailable);
        QVERIFY(saved.data == original && saved.writes == 1 && runtime.reloadWrites.load() == 2 &&
                runtime.loadedMembers.load() == 3 && runtime.loadedRevision.load() == 3);
        saved.fail = false;
        const auto retained =
            std::get<OfflineSnapshot>(catalog.deleteSubscription(3, {3, 2}, 9, {}, {}));
        QVERIFY(retained.selected == 2 && retained.nodes.size() == 1 &&
                retained.subscriptions.size() == 1 && retained.subscriptions.front().id == 2 &&
                retained.catalogRevision == 4 && retained.runtimeRevision == 2);
        QVERIFY(runtime.loadedMembers.load() == 1 && runtime.loadedRevision.load() == 4 &&
                runtime.generation.load() == 9 && runtime.acquisitions.load() == 1 &&
                !runtime.stops.load() && old.request() == 2 && runtime.request() == 2);
        QVERIFY(session.stop() && runtime.idle());
        const auto empty =
            std::get<OfflineSnapshot>(catalog.deleteSubscription(2, {4, 2}, 0, {}, {}));
        QVERIFY(!empty.selected && empty.nodes.empty() && empty.subscriptions.empty() &&
                empty.catalogRevision == 5 && empty.runtimeRevision == 3);
        QVERIFY(runtime.idle() && !saved.opened && !saved.seals && saved.writes == 3);
    }

    void confirmedRemovalRequiresReturnForEitherReferenceOrAnyOnlineClear() {
        const std::vector<std::uint64_t> group{17, 33};
        // 回退可能将所选与出口分开，直连仍有选择和租约。
        QVERIFY(removalRequiresStop(8, group, 17, 40, true) == true);
        QVERIFY(removalRequiresStop(8, group, 40, 33, true) == true);
        QVERIFY(removalRequiresStop(8, group, 33, {}, true) == true);
        QVERIFY(removalRequiresStop(8, group, 40, 41, true) == false);
        QVERIFY(removalRequiresStop(8, group, 40, {}, true) == false);
        QVERIFY(removalRequiresStop(8, group, 17, {}, false) == false);
        QVERIFY(removalRequiresStop({}, group, 17, 33, true) == true);
        QVERIFY(removalRequiresStop({}, group, 17, {}, true) == true);
        QVERIFY(removalRequiresStop({}, group, 40, {}, true) == true);
        QVERIFY(removalRequiresStop({}, group, 17, {}, false) == false);
    }

    void invalidRemovalCannotBeMistakenForPermissionToSkipReturn() {
        const std::vector<std::uint64_t> group{17, 33}, duplicate{17, 17}, zero{17, 0};
        QVERIFY(!removalRequiresStop(0, group, 17, {}, true));
        QVERIFY(!removalRequiresStop(1, group, 17, {}, true));
        QVERIFY(!removalRequiresStop(8, {}, 17, {}, true));
        QVERIFY(!removalRequiresStop(8, duplicate, 17, {}, true));
        QVERIFY(!removalRequiresStop({}, zero, 17, {}, true));
        QVERIFY(!removalRequiresStop(8, group, 0, {}, false));
        QVERIFY(!removalRequiresStop(8, group, 17, 0, true));
        QVERIFY(!removalRequiresStop(8, group, {}, 17, true));
        QVERIFY(!removalRequiresStop({}, group, 17, 33, false));
    }

    void cutoffNeverMovesBackAndOnlyConfirmedStartsAdvanceGeneration() {
        int calls = 0;
        SessionAdmission admission([&](const SessionStartRequest& request) {
            ++calls;
            if (request.requestId == 3)
                throw std::runtime_error("unconfirmed");
            return request.requestId != 2;
        });
        admission.recordStop(10);
        admission.recordStop(6);
        QVERIFY(admission.superseded(10));
        QVERIFY(std::get<ErrorCode>(admission.start({1, 9, 2, 2, 2})) == ErrorCode::Cancelled);
        QCOMPARE(calls, 0);
        QVERIFY(std::get<ErrorCode>(admission.start({2, 11, 2, 2, 2})) == ErrorCode::Unavailable);
        QVERIFY(std::get<ErrorCode>(admission.start({3, 12, 2, 2, 2})) == ErrorCode::Unconfirmed);
        admission.recordStop(13);
        QCOMPARE(std::get<std::uint64_t>(admission.start({4, 14, 2, 2, 2})), 1u);
        admission.recordStop(15);
        QCOMPARE(std::get<std::uint64_t>(admission.start({5, 16, 2, 2, 2})), 2u);
        QCOMPARE(calls, 4);
    }

    void missingStoreNeverPublishesEmptySuccessOrGrantsWriteAccess() {
        OfflineCatalog catalog(nullptr);
        QCOMPARE(std::get<ErrorCode>(catalog.reconcile()), ErrorCode::Unavailable);
        QCOMPARE(std::get<ErrorCode>(catalog.load()), ErrorCode::Unavailable);
        QCOMPARE(std::get<ErrorCode>(catalog.preview("example.test", 80, "A")),
                 ErrorCode::Unavailable);
        QCOMPARE(std::get<ErrorCode>(catalog.clear({1, 1})), ErrorCode::Unavailable);
    }

    void firstImportSelectsAndLaterImportKeepsOriginalSelection() {
        auto storage = std::make_unique<MemoryCatalog>();
        auto* observed = storage.get();
        OfflineCatalog catalog(std::move(storage));
        QVERIFY(std::get<OfflineSnapshot>(catalog.load()).nodes.empty());
        const auto first = std::get<HttpPreview>(catalog.preview("a.example", 8080, "同名"));
        auto result = std::get<OfflineSnapshot>(catalog.commit(first.token, {1, 1}));
        QCOMPARE(result.nodes.size(), 1U);
        const auto a = result.nodes.front().id;
        QVERIFY(result.selected == a);
        QCOMPARE(result.catalogRevision, 2U);
        QCOMPARE(result.runtimeRevision, 2U);
        QCOMPARE(std::get<ErrorCode>(catalog.commit(first.token, {2, 2})), ErrorCode::StaleCatalog);
        const auto second = std::get<HttpPreview>(catalog.preview("b.example", 80, "同名"));
        result = std::get<OfflineSnapshot>(catalog.commit(second.token, {2, 2}));
        QVERIFY(result.selected == a);
        QCOMPARE(result.runtimeRevision, 2U);
        const auto b = result.nodes.back().id;
        QVERIFY(a != b);
        QCOMPARE(std::get<ErrorCode>(catalog.select(b, {2, 2})), ErrorCode::StaleCatalog);
        QCOMPARE(std::get<ErrorCode>(catalog.select(b, {3, 1})), ErrorCode::StaleRuntime);
        QCOMPARE(std::get<ErrorCode>(catalog.favorite(999, true, {3, 2})), ErrorCode::InvalidInput);
        QCOMPARE(observed->writes, 2);
        result = std::get<OfflineSnapshot>(catalog.select(b, {3, 2}));
        QVERIFY(result.selected == b);
        QCOMPARE(result.catalogRevision, 3U);
        QCOMPARE(result.runtimeRevision, 3U);
        result = std::get<OfflineSnapshot>(catalog.favorite(a, true, {3, 3}));
        QVERIFY(result.nodes.front().favorite && !result.nodes.back().favorite);
        QVERIFY(result.selected == b);
        QVERIFY(std::get<OfflineSnapshot>(catalog.favorite(a, true, {4, 3})) == result);
        QCOMPARE(observed->writes, 4);
        observed->fail = true;
        QCOMPARE(std::get<ErrorCode>(catalog.clear({4, 3})), ErrorCode::Unavailable);
        QVERIFY(std::get<OfflineSnapshot>(catalog.reconcile()) == result);
        observed->fail = false;
        result = std::get<OfflineSnapshot>(catalog.clear({4, 3}));
        QVERIFY(result.nodes.empty() && !result.selected);
        QCOMPARE(result.catalogRevision, 5U);
        QCOMPARE(result.runtimeRevision, 4U);
    }

    void emptySessionStopsIdempotently() {
        ConnectionSession session;
        QVERIFY(session.stopSession());
        QVERIFY(session.stopSession());
    }

    void unresolvedReferencesOrLiveGuardBlockClosure() {
        Resources resources;
        ConnectionSession session(resources, resources);
        QVERIFY(!session.stopSession());
        resources.core = CoreState::Idle;
        resources.lease = {EndpointReference::Present, true, true};
        QVERIFY(!session.stopSession());
        resources.lease = {EndpointReference::Absent, true, false};
        QVERIFY(!session.stopSession());
        resources.lease.guardStopped = true;
        QVERIFY(session.stopSession());
        resources.lease.endpointReference = EndpointReference::Unknown;
        QVERIFY(!session.stopSession());
    }
};

QTEST_APPLESS_MAIN(ConnectionSessionTests)
#include "connection-session.unit-tests.moc"
