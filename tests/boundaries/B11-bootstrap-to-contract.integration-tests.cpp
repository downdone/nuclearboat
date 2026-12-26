// B11 · 绑定前过滤不兼容主版本，释放订阅不触发写入。
// 验证　CTest · B11-bootstrap-to-contract.integration-tests
#include "../support/desktop-protocol-double.hpp"
#include "desktop-ports.hpp"

#include <QtTest/QTest>

#include <cstdlib>
#include <memory>
#include <optional>
#include <type_traits>
#include <variant>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;

class PortBindingTests final : public QObject {
    Q_OBJECT

private slots:
    void releasesOnlyTheRequestedHandleEvenAfterMove() {
        using namespace contract;
        tests::DesktopProtocolDouble server;
        server.delayResult = true;
        auto ports = DesktopPorts::bind({}, server, server, server);
        QVERIFY(ports);
        const auto instance = server.snapshot.sdkInstanceId;
        {
            auto a = ports->events.subscribeToDesktopEvents({instance, 39}, [](DesktopEvent) {});
            auto b = ports->events.subscribeToDesktopEvents({instance, 39}, [](DesktopEvent) {});
            auto query = ports->queries.runQuery(
                GetRequestResult{QueryId{71}, instance, RequestId{8}}, [](RequestResultReply) {});
            auto transferred = std::move(a);
            a.release();
            QCOMPARE(server.released, 0);
            transferred.release();
            transferred.release();
            QCOMPARE(server.released, 1);
            QCOMPARE(server.activeResultQueries, 1);
            query.cancel();
            query.cancel();
            QCOMPARE(server.activeResultQueries, 0);
        }
        QCOMPARE(server.released, 2);
        QCOMPARE(server.writes, 0);
    }

    void incompatibleVersion_releasesTemporaryRegistrationWithoutOpeningAWindow() {
        foundation::DiagnosticBuffer log(1);
        DesktopInitialization startup(log);
        int revoked = 0;
        struct Window {
            void show() { QFAIL("unexpected window"); }
        };
        bool bound = false;
        const auto result = runDesktopHost(
            startup, {2, 0},
            [&] {
                tests::DesktopProtocolDouble control;
                control.useFirstLaunchSnapshot();
                auto registration = std::make_shared<contract::Subscription>([&] { ++revoked; });
                control.beginDesktopShutdown = [registration](auto) {
                    QFAIL("unexpected shutdown");
                };
                return control;
            },
            [&](DesktopPorts, DesktopLifecycle::Dispatch) {
                bound = true;
                return Window{};
            },
            [] { return EXIT_SUCCESS; });
        QCOMPARE(result, EXIT_FAILURE);
        QVERIFY(!bound);
        QCOMPARE(revoked, 1);
        const auto error = log.take();
        QVERIFY(error && error->failure.code == foundation::ErrorCode::Unsupported);
    }

    void compatibleMinorVersion_onlyBindsThreeTypedReadOnlyFixturePorts() {
        tests::DesktopProtocolDouble server;
        server.useFirstLaunchSnapshot();
        auto bound = DesktopPorts::bind({1, 9}, server, server, server);
        QVERIFY(bound);
        // 解构数量和静态类型同时约束装配面，新增能力须单独审查。
        auto& [commands, queries, events] = *bound;
        static_assert(std::is_same_v<decltype(commands), contract::DesktopCommands&>);
        static_assert(std::is_same_v<decltype(queries), contract::DesktopQueries&>);
        static_assert(std::is_same_v<decltype(events), contract::DesktopEvents&>);
        const auto instance = server.snapshot.sdkInstanceId;
        const auto queryId = contract::QueryId{9};
        const auto requestId = contract::RequestId{3};
        std::optional<contract::SnapshotReply> reply;
        std::optional<contract::CommandReceipt> receipt;
        auto query = queries.runQuery(contract::GetDesktopSnapshot{queryId},
                                      [&](auto value) { reply = std::move(value); });
        commands.submitCommand({instance, requestId, contract::SetConnectionEnabled{false}},
                               [&](auto value) { receipt = std::move(value); });
        QVERIFY(!reply && !receipt);
        server.drain();
        QVERIFY(reply && reply->sdkInstanceId == instance && reply->queryId == queryId);
        auto* snapshot = std::get_if<contract::DesktopSnapshot>(&reply->result);
        QVERIFY(snapshot && snapshot->catalogAvailable && snapshot->nodeGroups.empty());
        QVERIFY(receipt && receipt->validEnvelope() && !receipt->accepted());
        QVERIFY(receipt->sdkInstanceId == instance && receipt->requestId == requestId);
        QCOMPARE(receipt->error->code, "FEATURE.UNSUPPORTED");
        QCOMPARE(server.subscriptions, 0);
        auto subscription = events.subscribeToDesktopEvents(
            {instance, snapshot->eventSequence},
            [](contract::DesktopEvent) { QFAIL("unexpected event"); });
        QCOMPARE(server.subscriptions, 1);
        subscription.release();
        QCOMPARE(server.released, 1);
        QVERIFY(!server.publish);
        QCOMPARE(server.writes, 1);
        QVERIFY(server.snapshot.recentRequestResults.empty());
    }

    void checksVersionBeforeBinding() {
        tests::DesktopProtocolDouble server;
        QVERIFY(!DesktopPorts::bind({2, 0}, server, server, server));
        auto bound = DesktopPorts::bind({1, 3}, server, server, server);
        QVERIFY(bound);
        auto stream =
            bound->events.subscribeToDesktopEvents({server.snapshot.sdkInstanceId, 0}, [](auto) {});
        stream.release();
        stream.release();
        QCOMPARE(server.released, 1);
        QCOMPARE(server.writes, 0);
    }
};

QTEST_APPLESS_MAIN(PortBindingTests)
#include "B11-bootstrap-to-contract.integration-tests.moc"
