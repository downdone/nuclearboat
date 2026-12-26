// I8-2、I8-3 · 内核归属和提交结果未明时，独立恢复判定仍可用。
// CTest 使用受控观察值，不启动外部进程或访问系统设置。
#include "../../support/lease-environment.hpp"
#include "controller-channel.hpp"
#include "endpoint-probe.hpp"
#include "import-source-reader.hpp"
#include "local-storage.hpp"
#include "managed-control.hpp"
#include "network-observation.hpp"
#include "node-authentication.hpp"
#include "proxy-core.hpp"
#include "sqlite-activity-store.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-preference-store.hpp"
#include "sqlite-traffic-store.hpp"
#include "system-proxy-lease.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <barrier>
#include <future>
#include <vector>

#include <QtTest/QTest>

using namespace nuclearboat::sdk::adapters;
using namespace nuclearboat::sdk::application;

class AdapterTests : public QObject {
    Q_OBJECT
private slots:
    void storedXudpRequiresExplicitCorrectionBeforePlanCompilation() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto file = std::filesystem::path(dir.path().toStdWString()) / L"vless.sqlite";
        SqliteCatalogStore storage(file);
        QVERIFY(storage.readCatalog());
        // 模拟旧版本已经持久化的值。这里只验证 M22 与 M20，不经过 M16 的新输入校验。
        LocalNode node{2, "127.0.0.1", 443, "old", false, {}, LocalVlessOptions{}};
        node.vless->xudp = true;
        auto value =
            storage.protectAuthentication(node, {}, "e3ad4f94-d093-4f09-a89f-4a6ac2526ede");
        QVERIFY(value);
        node.authentication = *value;
        const LocalCatalog legacy{{2, 2}, {node}, 2};
        QCOMPARE(storage.saveCatalog({"legacy", {1, 1}, {2, 2}}, legacy), CommitState::Committed);
        unsigned reads = 0;
        auto compile = [&](const LocalCatalog& catalog) {
            const auto& n = catalog.nodes.front();
            const auto& options = *n.vless;
            const ManagedVlessOptions vless{options.tls, options.vision, options.multiplex,
                                            options.tcpFastOpen, options.xudp};
            ManagedRoutePlan plan{catalog.versions.catalogRevision,
                                  catalog.versions.runtimeRevision,
                                  1,
                                  *catalog.selected,
                                  {{n.id, n.host, n.port, n.authentication, vless}}};
            return control::compilePlan(QByteArray(64, 'a'), plan,
                                        [&](const auto&, const auto& sink) {
                                            ++reads;
                                            return readNodeAuthentication(n, sink);
                                        });
        };
        const auto before = SqliteCatalogStore(file).readCatalog();
        QVERIFY(before && *before == legacy);
        QVERIFY(compile(*before).isEmpty());
        QCOMPARE(reads, 0u);
        QVERIFY(storage.readCatalog() == legacy);
        auto corrected = legacy;
        corrected.nodes.front().vless->xudp = false;
        ++corrected.versions.catalogRevision;
        QCOMPARE(storage.saveCatalog({"confirmed", legacy.versions, corrected.versions}, corrected),
                 CommitState::Committed);
        const auto after = SqliteCatalogStore(file).readCatalog();
        QVERIFY(after && *after == corrected);
        const auto candidate = QJsonDocument::fromJson(compile(*after)).object();
        QCOMPARE(reads, 1u);
        const auto members = candidate.value("proxies").toArray();
        QCOMPARE(members.size(), 1);
        const auto vless = members.at(0).toObject();
        QVERIFY(vless.value("type") == "vless" && !vless.value("udp").toBool(true));
        QVERIFY(!vless.contains("xudp") && !vless.contains("packet-encoding"));
        QVERIFY(storage.readCatalog() == corrected);
    }

    void offlineHttpDoesNotStartAServiceOrConsumeAnEndpointResult() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto http = ProbeIdentity{"2", 2, 3, 4, ProbeMethod::Http};
        ProbeTask task{http, {2}, std::chrono::steady_clock::now() + std::chrono::seconds(1)};
        ProbeService::Executor detached;
        auto tcp = http;
        tcp.method = ProbeMethod::Tcp;
        EndpointProbe endpoint(tcp, true);
        {
            ManagedControl unstarted(std::filesystem::path(root.path().toStdWString()));
            detached = unstarted.httpProbe(51235);
            const auto unavailable = detached(task, {});
            QVERIFY(!unavailable.latencyMs && unavailable.identity == http &&
                    unavailable.latencyStatus == LatencyStatus::Unavailable);
            QVERIFY(!unstarted.activeService());
            std::stop_source stop;
            stop.request_stop();
            const auto cancelled = detached(task, stop.get_token());
            QVERIFY(!cancelled.latencyMs && cancelled.latencyStatus != LatencyStatus::Success);
        }
        QCOMPARE(detached(task, {}).latencyStatus, LatencyStatus::Unavailable);
        endpoint.finish(tcp, LatencyStatus::Success, 13);
        const auto result = endpoint.takeResult();
        QVERIFY(result && result->identity == tcp && result->latencyMs == 13);
        QVERIFY(std::filesystem::is_empty(std::filesystem::path(root.path().toStdWString())));
    }

    void endpointExecutorsRefuseEachOthersTasksAndDoNotShareCancellation() {
        const ProbeService tcp{ProbeMethod::Tcp, measureTcpEndpoint};
        const ProbeService icmp{ProbeMethod::Icmp, measureIcmpEndpoint};
        ProbeTask task{{"2", 3, 4, 5, ProbeMethod::Icmp},
                       {2, "127.0.0.1", 8080},
                       std::chrono::steady_clock::now() + std::chrono::seconds(1)};
        QCOMPARE(tcp.execute(task, {}).latencyStatus, LatencyStatus::Unavailable);
        task.identity.method = ProbeMethod::Tcp;
        QCOMPARE(icmp.execute(task, {}).latencyStatus, LatencyStatus::Unavailable);
        task.identity.method = ProbeMethod::Http;
        QCOMPARE(icmp.execute(task, {}).latencyStatus, LatencyStatus::Unavailable);
        task.identity.method = ProbeMethod::Icmp;
        task.identity.generation = 2;
        task.identity.purpose = ProbePurpose::ActiveExit;
        QCOMPARE(icmp.execute(task, {}).latencyStatus, LatencyStatus::Unavailable);
        task.identity.generation = 0;
        task.identity.purpose = ProbePurpose::Manual;
        EndpointProbe one(task.identity, true);
        auto other = task.identity;
        other.method = ProbeMethod::Tcp;
        EndpointProbe two(other, true);
        one.finish(task.identity, LatencyStatus::Cancelled);
        one.finish(task.identity, LatencyStatus::Success, 3);
        two.finish(other, LatencyStatus::Success, 9);
        const auto cancelled = one.takeResult();
        const auto completed = two.takeResult();
        QVERIFY(cancelled && cancelled->latencyStatus == LatencyStatus::Cancelled &&
                !cancelled->latencyMs);
        QVERIFY(completed && completed->latencyMs == 9);
        QVERIFY(!one.takeResult());
    }

    void retentionDoesNotDisturbCommitInspectionOrLeaseOwnership() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::filesystem::path trafficPath = dir.filePath("traffic.sqlite").toStdWString();
        SqliteTrafficStore traffic(trafficPath);
        const auto stream = traffic.beginStream();
        QVERIFY(stream && traffic.accumulate({*stream, 5, 1, {93, 50, 80, false, true}}));
        const auto path = std::filesystem::path(dir.filePath("catalog.sqlite").toStdWString());
        const auto activityPath =
            std::filesystem::path(dir.filePath("activity.sqlite").toStdWString());
        SqliteActivityStore activity(activityPath);
        const ActivityEntry proxy{1700000000000, ActivityOutcome::Direct, 4};
        const ActivityEntry dns{1700000000000, ActivityOutcome::Resolved, 0};
        QVERIFY(activity.append(ActivityCategory::Dns, dns));
        QVERIFY(activity.append(ActivityCategory::Proxy, proxy));
        const auto page = activity.read(ActivityCategory::Proxy, 0, 10);
        QVERIFY(page && page->size() == 1);
        QVERIFY(activity.append(ActivityCategory::Proxy, proxy));
        SqliteCatalogStore catalog(path);
        QVERIFY(catalog.readCatalog());
        QCOMPARE(catalog.saveCatalog({"saved", {1, 1}, {2, 2}},
                                     {{2, 2}, {{2, "127.0.0.1", 8989, "label"}}, 2}),
                 CommitState::Committed);
        SqlitePreferenceStore preferences(path);
        auto candidate = preferences.readPreferences();
        QVERIFY(candidate);
        const auto prior = candidate->preferenceRevision++;
        candidate->values.logRetention = LogRetention::Days30;
        nuclearboat::tests::LeaseEnvironment env;
        LeaseTransaction current(env, env, &env);
        QCOMPARE(current.acquire(env.binding), Acquisition::Held);
        const auto held = env.current;
        const auto writes = env.writes;
        auto stale = env.binding;
        --stale.leaseId;
        std::barrier ready(2);
        auto guard = std::async(std::launch::async, [&] {
            LeaseTransaction old(env, env, nullptr);
            ready.arrive_and_wait();
            return old.restore(stale);
        });
        ready.arrive_and_wait();
        QVERIFY(preferences.savePreferences(prior, *candidate) == candidate);
        QVERIFY(!SqliteActivityStore(path).eraseThrough(ActivityCategory::Proxy, page->front().id));
        QVERIFY(activity.eraseThrough(ActivityCategory::Proxy, page->front().id) == 1);
        QVERIFY(traffic.accumulate({*stream, 5, 2, {93, 0, 0, true, false}}));
        QCOMPARE(guard.get().state, ReturnState::Unknown);
        QVERIFY(env.current == held && env.writes == writes);
        auto receipt = catalog.inspectCommit("saved");
        QVERIFY(receipt && receipt->state == CommitState::Committed);
        QCOMPARE(current.restore(env.binding).state, ReturnState::Restored);
        QVERIFY(preferences.readPreferences() == candidate);
        SqliteActivityStore reopened(activityPath);
        const auto retained = reopened.read(ActivityCategory::Proxy, 0, 10);
        const auto lookups = reopened.read(ActivityCategory::Dns, 0, 10);
        QVERIFY(retained && retained->size() == 1 && retained->front().id > page->front().id);
        QVERIFY(lookups && lookups->size() == 1 && lookups->front().entry == dns);
        const std::vector<TrafficHour> expected{{93, 50, 80, true, true}};
        QVERIFY(SqliteTrafficStore(trafficPath).readHours(93, 94) == expected);
    }

    void aTcpTaskCannotBeUsedForHttpOrActiveExitChecks() {
        ProbeTask task{{"9", 7, 5, 1, ProbeMethod::Http},
                       {9, "127.0.0.1", 12001},
                       std::chrono::steady_clock::now()};
        const ProbeService adapter{ProbeMethod::Tcp, measureTcpEndpoint};
        QCOMPARE(adapter.execute(task, {}).latencyStatus, LatencyStatus::Unavailable);
        task.identity.method = ProbeMethod::Tcp;
        task.identity.purpose = ProbePurpose::ActiveExit;
        task.identity.generation = 7;
        QCOMPARE(adapter.execute(task, {}).latencyStatus, LatencyStatus::Unavailable);
    }

    void planInputSurvivesReopenWithoutController() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto file = std::filesystem::path(dir.path().toStdWString()) / L"temp.sqlite";
        {
            SqliteCatalogStore storage(file);
            QVERIFY(storage.readCatalog());
            QCOMPARE(storage.saveCatalog({"id", {1, 1}, {2, 2}},
                                         {{2, 2}, {{2, "127.0.0.1", 8989, "label"}}, 2}),
                     CommitState::Committed);
        }
        const auto current = SqliteCatalogStore(file).readCatalog();
        QVERIFY(current && current->selected && current->nodes.size() == 1);
        const auto& member = current->nodes.front();
        ManagedRoutePlan input{current->versions.catalogRevision,
                               current->versions.runtimeRevision,
                               1,
                               *current->selected,
                               {{member.id, member.host, member.port}}};
        const auto content = control::compilePlan(QByteArray(64, 'a'), input, {});
        const auto object = QJsonDocument::fromJson(content).object();
        QCOMPARE(object.value("mode").toString(), "rule");
        QVERIFY(!content.contains("label"));
        QCOMPARE(object.value("proxy-groups")
                     .toArray()
                     .first()
                     .toObject()
                     .value("default-selected")
                     .toString(),
                 "nb-2");
        QCOMPARE(SqliteCatalogStore(file).readCatalog(), current);
    }

    void networkObservationDoesNotOwnTheLeaseSourceOrProbe() {
        NetworkObservation::Receive report;
        NetworkObservation network([&](auto receive) {
            report = receive;
            receive({NetworkState::Online, 1});
            return [] {};
        });
        RecoveryEvidence lease{LeasePhase::Held, SettingsMatch::Planned, EndpointReference::Present,
                               true, false};
        SystemProxyInspection inspection(lease);
        NodeListSource import({7}, 20, "[]");
        const ProbeIdentity id{"node", 1, 2, 3, ProbeMethod::Tcp};
        EndpointProbe probe(id, true);
        report({NetworkState::Offline, 2});
        QVERIFY(network.latest()->state == NetworkState::Offline);
        QVERIFY(std::get<ReadFailure>(import.readNodeList({7}, 10, true)) ==
                ReadFailure::Cancelled);
        probe.finish(id, LatencyStatus::Timeout);
        network.cancel();
        report({NetworkState::Online, 3});
        probe.finish(id, LatencyStatus::Success, 1);
        const auto result = probe.takeResult();
        QVERIFY(result && result->latencyStatus == LatencyStatus::Timeout && !probe.takeResult());
        QVERIFY(!network.latest());
        QVERIFY(!inspection.inspectLease().settled &&
                inspectRecovery(lease) == RecoveryDecision::StillOwned);
    }

    void recoveryNeedsNeitherControlEndpointNorStorage() {
        const ControlEndpoint endpoint{"127.0.0.1", 4321, 1, 2, true};
        const LocalCommitInspection store({"c", {1, 1}, {2, 1}, std::nullopt});
        const RecoveryEvidence lease{LeasePhase::Settled, SettingsMatch::Original,
                                     EndpointReference::Absent, true, true};
        QVERIFY(validateControlEndpoint(endpoint));
        const auto receipt = store.inspectCommit("c");
        QVERIFY(receipt);
        QCOMPARE(receipt->state, CommitState::Unknown);
        QCOMPARE(inspectRecovery(lease), RecoveryDecision::AlreadyRestored);
    }
};

QTEST_APPLESS_MAIN(AdapterTests)
#include "adapters.integration-tests.moc"
