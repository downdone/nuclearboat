// B07-7 · TCP 使用本机临时端口，ICMP 只回显 127.0.0.1 和 ::1。真实测量须在允许回环的环境独立复核。
// 验证　ctest -L native-endpoint。没有代理、真实用户目录或外部服务。
#include "../support/session-commands.hpp"
#include "endpoint-probe.hpp"
#include <QCoreApplication>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest/QTest>
#include <array>
#include <future>
#include <stop_token>
using namespace nuclearboat::sdk::adapters;
using namespace nuclearboat::sdk::application;
namespace session = nuclearboat::tests::session;

namespace {
struct LoopbackCatalog final : LocalCatalogStore {
    explicit LoopbackCatalog(int port) : port_(port) {}
    std::optional<LocalCatalog> readCatalog() override {
        return LocalCatalog{
            {3, 2}, {{2, "127.0.0.1", port_, "A"}, {3, "127.0.0.1", port_, "B"}}, 2};
    }
    CommitState saveCatalog(const CatalogWrite&, const LocalCatalog&) override {
        return CommitState::NotCommitted;
    }
    std::optional<CommitReceipt> inspectCommit(std::string_view) const override { return {}; }

private:
    int port_;
};
} // namespace

class EndpointMeasurementTests : public QObject {
    Q_OBJECT
private slots:
    void confirmedPreferenceSelectsOnlyOneTransportPerBatch() {
        using namespace nuclearboat::contract;
        struct Memory final : PreferenceStore {
            PreferenceSnapshot current{1, {}};
            std::optional<PreferenceSnapshot> readPreferences() override { return current; }
            std::optional<PreferenceSnapshot>
            savePreferences(std::uint64_t previous, const PreferenceSnapshot& next) override {
                if (previous != current.preferenceRevision)
                    return {};
                return current = next;
            }
        };
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        auto store = std::make_unique<LoopbackCatalog>(server.serverPort());
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(std::move(store)),
                            {}, {},
                            {ProbeMethod::Tcp, ProbeExecutors{.tcp = measureTcpEndpoint,
                                                              .icmp = measureIcmpEndpoint}},
                            std::make_unique<Memory>());
        const auto before = session::snapshot(sdk);
        QVERIFY(before.preferences && before.preferences->probeMethod == DesktopProbeMethod::Tcp);
        const auto instance = before.sdkInstanceId;
        std::uint64_t revision = before.preferences->preferenceRevision;
        std::uint64_t request = 0;
        for (auto method :
             {DesktopProbeMethod::Icmp, DesktopProbeMethod::Http, DesktopProbeMethod::Tcp}) {
            QVERIFY(session::submit(sdk, {instance, RequestId{++request},
                                          UpdateDesktopPreferences{revision, method}})
                        .accepted());
            QTRY_VERIFY(session::result(sdk, instance, request).status == RequestStatus::succeeded);
            ++revision;
            const auto settings = session::snapshot(sdk).preferences;
            QVERIFY(settings && settings->probeMethod == method &&
                    settings->preferenceRevision == revision);
            TestNodeLatency plan{{NodeId{3}}, BatchId{revision}, before.catalogRevision};
            QVERIFY(session::submit(sdk, {instance, RequestId{++request}, plan}).accepted());
            QTRY_VERIFY_WITH_TIMEOUT(
                session::result(sdk, instance, request).status == RequestStatus::succeeded, 6000);
            const auto snapshot = session::snapshot(sdk);
            QVERIFY(snapshot.selectedNodeId == before.selectedNodeId &&
                    snapshot.runtimeRevision == before.runtimeRevision && !snapshot.activeNodeId);
            const auto& node = snapshot.nodeGroups.at(0).nodes.at(1);
            if (method == DesktopProbeMethod::Http) {
                QVERIFY(node.measurementFailure == MeasurementFailure::unavailable &&
                        !node.latencyMilliseconds);
            } else {
                QVERIFY(node.latencyMilliseconds.value_or(0) > 0 && !node.measurementFailure);
            }
            QCoreApplication::processEvents();
            if (method == DesktopProbeMethod::Tcp) {
                QTRY_VERIFY(server.hasPendingConnections());
                auto* peer = server.nextPendingConnection();
                QTRY_VERIFY(peer->state() == QTcpSocket::UnconnectedState);
                QCOMPARE(peer->bytesAvailable(), 0);
            }
            QVERIFY(!server.hasPendingConnections());
        }
    }

    void authorizedTcpConnectsOnceAndReleasesWithoutWriting() {
        using namespace std::chrono_literals;
        using Clock = std::chrono::steady_clock;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        ProbeTask task{{"27", 8, 9, 10, ProbeMethod::Tcp},
                       {27, "127.0.0.1", server.serverPort()},
                       Clock::now() + 3s};
        auto reply =
            std::async(std::launch::async, [&] { return measureTcpEndpoint(task, {}); }).get();
        QVERIFY(reply.identity == task.identity && reply.latencyMs.value_or(0) > 0);
        QCOMPARE(reply.latencyStatus, LatencyStatus::Success);
        QTRY_VERIFY(server.hasPendingConnections());
        auto* peer = server.nextPendingConnection();
        QVERIFY(peer);
        QTRY_VERIFY(peer->state() == QTcpSocket::UnconnectedState);
        QCOMPARE(peer->bytesAvailable(), 0);
        QVERIFY(!server.hasPendingConnections());
        server.close();
        task.deadline = Clock::now() + 5s;
        reply = measureTcpEndpoint(task, {});
        QCOMPARE(reply.latencyStatus, LatencyStatus::Failed);
        QVERIFY(!reply.latencyMs);
    }

    void sdkMeasuresOnlyTheRequestedPortWithoutChangingRoute() {
        using namespace nuclearboat::contract;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        auto store = std::make_unique<LoopbackCatalog>(server.serverPort());
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(std::move(store)),
                            {}, {}, {ProbeMethod::Tcp, measureTcpEndpoint});
        const auto before = session::snapshot(sdk);
        QVERIFY(before.measurementAvailable && before.catalogAvailable);
        const auto instance = before.sdkInstanceId;
        QVERIFY(session::submit(sdk, {instance, RequestId{1},
                                      TestNodeLatency{{NodeId{3}}, BatchId{5}, CatalogRevision{3}}})
                    .accepted());
        QTRY_VERIFY_WITH_TIMEOUT(
            session::result(sdk, instance, 1).status == RequestStatus::succeeded, 6000);
        QTRY_VERIFY(server.hasPendingConnections());
        auto* peer = server.nextPendingConnection();
        QTRY_VERIFY(peer->state() == QTcpSocket::UnconnectedState);
        QVERIFY(!server.hasPendingConnections());
        const auto final = session::snapshot(sdk);
        QVERIFY(final.selectedNodeId == before.selectedNodeId && !final.connectionEnabled &&
                !final.activeNodeId);
        QVERIFY(final.runtimeRevision == before.runtimeRevision &&
                final.catalogRevision == before.catalogRevision);
        const auto& nodes = final.nodeGroups.front().nodes;
        QVERIFY(!nodes[0].latencyMilliseconds && nodes[1].latencyMilliseconds.value_or(0) > 0);
    }

#ifdef Q_OS_WIN
    void authorizedIcmpEchoReturnsOnlyConfirmedMilliseconds_data() {
        // 两个原生 API 的回包布局不同，必须分别核对真实回复地址。
        QTest::addColumn<QString>("loopback");
        QTest::newRow("IPv4-loopback") << QStringLiteral("127.0.0.1");
        QTest::newRow("IPv6-loopback") << QStringLiteral("::1");
    }

    void authorizedIcmpEchoReturnsOnlyConfirmedMilliseconds() {
        using namespace std::chrono_literals;
        using Clock = std::chrono::steady_clock;
        QFETCH(QString, loopback);
        ProbeTask task{{"27", 8, 9, 10, ProbeMethod::Icmp},
                       {27, loopback.toStdString(), 443},
                       Clock::now() + 3s};
        const auto reply =
            std::async(std::launch::async, [&] { return measureIcmpEndpoint(task, {}); }).get();
        QVERIFY(reply.identity == task.identity);
        QCOMPARE(reply.latencyStatus, LatencyStatus::Success);
        QVERIFY(reply.latencyMs.value_or(0) > 0);
    }

    void cancelledOrExpiredIcmpDoesNotReportMilliseconds() {
        using namespace std::chrono_literals;
        using Clock = std::chrono::steady_clock;
        ProbeTask task{
            {"27", 8, 9, 11, ProbeMethod::Icmp}, {27, "127.0.0.1", 443}, Clock::now() + 3s};
        std::stop_source cancelled;
        cancelled.request_stop();
        auto reply = measureIcmpEndpoint(task, cancelled.get_token());
        QVERIFY(reply.identity == task.identity);
        QCOMPARE(reply.latencyStatus, LatencyStatus::Cancelled);
        QVERIFY(!reply.latencyMs);
        ++task.identity.sampleId;
        task.deadline = Clock::now() - 1ms;
        reply = measureIcmpEndpoint(task, {});
        QVERIFY(reply.identity == task.identity);
        QCOMPARE(reply.latencyStatus, LatencyStatus::Timeout);
        QVERIFY(!reply.latencyMs);
    }

    void sdkPublishesIcmpForFrozenSingleAndBatchTargets() {
        using namespace nuclearboat::contract;
        // 目录中的端口只作哨兵。ICMP 即使成功也不应与该端口建立 TCP 连接。
        QTcpServer sentinel;
        QVERIFY(sentinel.listen(QHostAddress::LocalHost, 0));
        auto store = std::make_unique<LoopbackCatalog>(sentinel.serverPort());
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(std::move(store)),
                            {}, {}, ProbeService{ProbeMethod::Icmp, measureIcmpEndpoint});
        const auto before = session::snapshot(sdk);
        QVERIFY(before.measurementAvailable && before.catalogAvailable);
        QVERIFY(before.selectedNodeId == NodeId{2});
        const auto instance = before.sdkInstanceId;
        const std::array plans{
            TestNodeLatency{{NodeId{3}}, BatchId{5}, before.catalogRevision},
            TestNodeLatency{{NodeId{3}, NodeId{2}}, BatchId{6}, before.catalogRevision}};
        for (std::size_t i = 0; i < plans.size(); ++i) {
            const auto& plan = plans[i];
            const RequestId request{i + 1};
            QVERIFY(session::submit(sdk, {instance, request, plan}).accepted());
            QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, instance, request.value).status ==
                                         RequestStatus::succeeded,
                                     6000);
            const auto result = session::result(sdk, instance, request.value);
            const auto after = session::snapshot(sdk);
            QVERIFY(result.validTerminal() && result.eventSequence == after.eventSequence);
            QVERIFY(result.batchId == plan.batchId && result.targetNodeIds == plan.nodeIds);
            QVERIFY(after.pendingRequestIds.empty());
            QVERIFY(after.selectedNodeId == before.selectedNodeId && !after.connectionEnabled &&
                    !after.activeNodeId && after.proxyLeaseState == before.proxyLeaseState);
            QVERIFY(after.runtimeRevision == before.runtimeRevision &&
                    after.catalogRevision == before.catalogRevision);
            QCOMPARE(after.nodeGroups.size(), 1u);
            const auto& nodes = after.nodeGroups.front().nodes;
            QCOMPARE(nodes.size(), 2u);
            QVERIFY(nodes[0].nodeId == NodeId{2} && nodes[1].nodeId == NodeId{3});
            QVERIFY(!nodes[0].measurementFailure && !nodes[1].measurementFailure);
            QVERIFY(nodes[1].latencyMilliseconds.value_or(0) > 0);
            if (i == 0)
                QVERIFY(!nodes[0].latencyMilliseconds);
            else
                QVERIFY(nodes[0].latencyMilliseconds.value_or(0) > 0);
        }
        const auto first = session::result(sdk, instance, 1);
        QVERIFY(first.batchId == plans[0].batchId && first.targetNodeIds == plans[0].nodeIds);
        QCoreApplication::processEvents();
        QVERIFY(!sentinel.hasPendingConnections());
    }
#endif
};
QTEST_GUILESS_MAIN(EndpointMeasurementTests)
#include "B07-endpoint-measurement.integration-tests.moc"
