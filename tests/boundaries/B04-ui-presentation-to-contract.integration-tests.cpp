// B04 · 终态可先于受理，补查原标识不重发。
// 验证　CTest · B04-ui-presentation-to-contract.integration-tests
#include "../support/desktop-protocol-double.hpp"
#include "sdk-client.hpp"

#include <QtTest/QTest>

using namespace nuclearboat;
using namespace nuclearboat::ui::presentation;

class ContractClientTests final : public QObject {
    Q_OBJECT

private slots:
    void subscriptionRemovalBindsTheSourceInsteadOfTheGroupOrAllNodes() {
        using namespace contract;
        tests::DesktopProtocolDouble server;
        auto& state = server.snapshot;
        state.catalogAvailable = true;
        state.catalogRevision = CatalogRevision{12};
        state.runtimeRevision = RuntimeRevision{8};
        state.nodeGroups = {
            {GroupId{1}, "Local", {{NodeId{3}, "A", "HTTP"}}},
            {GroupId{8}, "Pacific", {{NodeId{4}, "B", "HTTP"}}, SubscriptionId{71}}};
        state.selectedNodeId = NodeId{3};
        state.activeNodeId = NodeId{4};
        state.connectionEnabled = state.connectionAvailable = true;
        state.connectionState = ConnectionState::on;
        state.proxyLeaseState = ProxyLeaseState::held;
        state.runtimeGeneration = RuntimeGeneration{7};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        QVERIFY(view.groups.size() == 2 && !view.subscriptionRemovals.contains(1) &&
                view.subscriptionRemovals.contains(8));
        const auto scope = view.subscriptionRemovals.at(8);
        QVERIFY(scope.disconnectFirst && !scope.clearsSelection);
        const auto actions = client.catalogActions();
        actions.deleteSubscription(scope);
        actions.deleteSubscription(scope);
        QCOMPARE(server.writes, 1);
        QVERIFY(std::holds_alternative<DeleteNodeSubscription>(server.payload));
        const auto payload = std::get<DeleteNodeSubscription>(server.payload);
        const NodeRemovalConfirmation expected{SubscriptionId{71},    state.catalogRevision,
                                               state.runtimeRevision, state.runtimeGeneration,
                                               state.selectedNodeId,  state.activeNodeId};
        QVERIFY(payload.subscriptionId == SubscriptionId{71} && payload.confirmation == expected);
        QVERIFY(payload.catalogRevision == state.catalogRevision &&
                payload.runtimeRevision == state.runtimeRevision);
        QVERIFY(!payload.confirmation.matches({}, state.catalogRevision, state.runtimeRevision));
        QVERIFY(!payload.confirmation.matches(SubscriptionId{8}, state.catalogRevision,
                                              state.runtimeRevision));
        QVERIFY(view.busy && view.connection && view.nodes.size() == 2 && !view.clearingNodes);
    }

    void clearUsesOnlyTheOriginalFullScopeAndNeverSubmitsASeparateStop() {
        using namespace contract;
        for (const auto mode : {RouteMode::profile, RouteMode::direct}) {
            tests::DesktopProtocolDouble server;
            auto& state = server.snapshot;
            state.catalogAvailable = true;
            state.catalogRevision = CatalogRevision{12};
            state.runtimeRevision = RuntimeRevision{8};
            state.nodeGroups = {
                {GroupId{1}, "Local", {{NodeId{3}, "A", "HTTP"}, {NodeId{4}, "B", "HTTP"}}}};
            state.selectedNodeId = NodeId{3};
            state.connectionEnabled = state.connectionAvailable = true;
            state.connectionState = ConnectionState::on;
            state.proxyLeaseState = ProxyLeaseState::held;
            state.runtimeGeneration = RuntimeGeneration{7};
            state.routeMode = mode;
            if (mode != RouteMode::direct)
                state.activeNodeId = NodeId{4};
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(task); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            QVERIFY(view.clearScope);
            auto scope = *view.clearScope;
            const auto commands = client.catalogActions();
            commands.clear(scope);
            commands.clear(scope);
            QCOMPARE(server.writes, 1);
            QVERIFY(std::holds_alternative<ClearAllNodes>(server.payload));
            const auto payload = std::get<ClearAllNodes>(server.payload);
            const NodeRemovalConfirmation expected{{},
                                                   state.catalogRevision,
                                                   state.runtimeRevision,
                                                   state.runtimeGeneration,
                                                   state.selectedNodeId,
                                                   state.activeNodeId};
            QVERIFY(payload.confirmation == expected);
            QVERIFY(payload.catalogRevision == state.catalogRevision &&
                    payload.runtimeRevision == state.runtimeRevision);
            QVERIFY(payload.confirmation.matches({}, state.catalogRevision, state.runtimeRevision));
            QVERIFY(!payload.confirmation.matches(SubscriptionId{2}, state.catalogRevision,
                                                  state.runtimeRevision));
            QVERIFY(view.nodes.size() == 2 && view.busy && view.connection && !view.clearScope);
        }
    }

    void droppingRateSamplesDoesNotLoseTheReliableStopResult() {
        using namespace contract;
        tests::DesktopProtocolDouble server;
        auto& state = server.snapshot;
        state.catalogAvailable = true;
        state.catalogRevision = CatalogRevision{1};
        state.runtimeRevision = RuntimeRevision{1};
        state.nodeGroups = {{GroupId{1}, "Local", {{NodeId{3}, "Node", "HTTP"}}}};
        state.selectedNodeId = state.activeNodeId = NodeId{3};
        state.connectionEnabled = state.connectionAvailable = true;
        state.connectionState = ConnectionState::on;
        state.proxyLeaseState = ProxyLeaseState::held;
        state.runtimeGeneration = RuntimeGeneration{2};
        SdkClient client(server, server, server, [&](auto t) { server.queue.push_back(t); });
        ConnectionView view;
        client.start([&](ConnectionView next) { view = next; });
        server.drain();
        int updates = 0;
        const auto observe = client.catalogActions().observeRates;
        auto release = observe([&](auto) { ++updates; });
        QVERIFY(release);
        const auto id = state.sdkInstanceId;
        const auto old = server.publishRate;
        old({id, *state.runtimeGeneration, 1, TrafficRates{1, 2}});
        old({id, *state.runtimeGeneration, 900, TrafficRates{3, 4}});
        server.drain();
        QCOMPARE(updates, 2);
        QCOMPARE(view.sequence, 39u);
        old({id, *state.runtimeGeneration, 901, {}});
        release();
        QVERIFY(client.requestDisconnect());
        const auto generation = *state.runtimeGeneration;
        state.eventSequence = 40;
        state.runtimeRevision = RuntimeRevision{2};
        state.connectionEnabled = false;
        state.connectionState = ConnectionState::off;
        state.proxyLeaseState = ProxyLeaseState::none;
        state.activeNodeId.reset();
        state.runtimeGeneration.reset();
        DesktopEvent stop{id, 40,
                          RequestResult{server.submitted, RequestStatus::succeeded,
                                        OperationKind::setConnectionEnabled}};
        stop.catalogRevision = state.catalogRevision;
        stop.runtimeRevision = state.runtimeRevision;
        stop.connectionState = state.connectionState;
        stop.proxyLeaseState = state.proxyLeaseState;
        stop.catalogSnapshot = std::make_shared<const DesktopSnapshot>(state);
        server.publish(stop);
        old({id, generation, 902, TrafficRates{}});
        server.drain();
        QCOMPARE(updates, 2);
        QCOMPARE(view.sequence, 40u);
        QVERIFY(view.stop == StopState::Succeeded);
        QCOMPARE(server.snapshots, 1);
        QCOMPARE(server.subscriptions, 1);
        QCOMPARE(server.rateReleases, 1);
        QCOMPARE(server.released, 0);
        QCOMPARE(server.writes, 1);
    }

    void inheritedCommitTracksVerificationEvenWhenTheFailureArrivesFirst() {
        using namespace contract;
        for (const bool gap : {false, true}) {
            tests::DesktopProtocolDouble server;
            server.delayResult = true;
            auto& snapshot = server.snapshot;
            snapshot.catalogRevision = CatalogRevision{2};
            snapshot.runtimeRevision = RuntimeRevision{2};
            snapshot.catalogAvailable = true;
            snapshot.pendingRequestIds = {RequestId{10}};
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(task); });
            CatalogView state;
            client.observeCatalog([&](CatalogView value) { state = std::move(value); });
            client.start([](ConnectionView) {});
            server.drain();
            QVERIFY(state.busy);
            RequestResult failure{RequestId{10},
                                  RequestStatus::failed,
                                  OperationKind::commitImport,
                                  false,
                                  PublicError{"RUNTIME.UNCONFIRMED", "catalog", false, "reload",
                                              OperationId{17}, RequestId{10}},
                                  40,
                                  OperationId{17}};
            snapshot.pendingRequestIds.clear();
            snapshot.recentRequestResults = {failure};
            snapshot.catalogVerification =
                CatalogVerification{RequestId{10}, CatalogCommitStatus::checking};
            snapshot.catalogAvailable = false;
            snapshot.eventSequence = 40;
            if (!gap) {
                DesktopEvent event{snapshot.sdkInstanceId, 40, failure};
                event.catalogRevision = snapshot.catalogRevision;
                event.runtimeRevision = snapshot.runtimeRevision;
                event.catalogSnapshot = std::make_shared<const DesktopSnapshot>(snapshot);
                server.publish(event);
                server.drain();
                QVERIFY(state.busy && !state.available);
            }
            snapshot.eventSequence = 41;
            snapshot.catalogVerification->status = CatalogCommitStatus::committed;
            snapshot.catalogAvailable = true;
            snapshot.catalogRevision = CatalogRevision{3};
            snapshot.runtimeRevision = RuntimeRevision{3};
            snapshot.selectedNodeId = NodeId{3};
            snapshot.nodeGroups = {{GroupId{1}, "本地", {{NodeId{3}, "大阪", "HTTP"}}}};
            DesktopEvent verified{snapshot.sdkInstanceId, 41,
                                  RuntimeStateReconciled{OperationId{18}}};
            verified.catalogRevision = snapshot.catalogRevision;
            verified.runtimeRevision = snapshot.runtimeRevision;
            verified.catalogSnapshot = std::make_shared<const DesktopSnapshot>(snapshot);
            server.publish(verified);
            server.drain();
            QVERIFY(!state.busy && state.available && state.selected == 3 && state.error.empty());
            QCOMPARE(server.writes, 0);
            QCOMPARE(server.activeResultQueries, 0);
        }
    }

    void repeatGapsAndOutOfOrderLookupsStayWithinReadBudget() {
        using namespace contract;
        tests::DesktopProtocolDouble server;
        server.delayResult = true;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{2};
        snapshot.runtimeRevision = RuntimeRevision{2};
        for (std::uint64_t id = 100; id <= 105; ++id)
            snapshot.pendingRequestIds.push_back(RequestId{id});
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView state;
        client.observeCatalog([&](CatalogView value) { state = std::move(value); });
        client.start([](ConnectionView) {});
        server.drain();
        QCOMPARE(server.activeResultQueries, 4);
        const auto late = server.pendingReplies.at(101);
        const auto old = server.publish;
        snapshot.eventSequence = 42;
        old({snapshot.sdkInstanceId, 41, RuntimeStateReconciled{OperationId{1}}});
        old({snapshot.sdkInstanceId, 42, RuntimeStateReconciled{OperationId{2}}});
        server.drain();
        QCOMPARE(server.snapshots, 2);
        late({RequestId{101}, RequestStatus::expired});
        server.drain();
        QVERIFY(state.error.empty() && state.busy);
        for (std::uint64_t id : {103, 101, 105, 104, 100, 102}) {
            QVERIFY(server.pendingReplies.contains(id));
            server.pendingReplies.at(id)({RequestId{id}, RequestStatus::expired});
            server.drain();
            QVERIFY(server.activeResultQueries <= 4);
        }
        QCOMPARE(server.activeResultQueries, 0);
        QCOMPARE(server.writes, 0);
        QVERIFY(!state.busy && !state.error.empty());
    }

    void checkingAndQueryReplyInEitherOrderKeepTheSamePendingWrite() {
        using namespace contract;
        for (const bool queryFirst : {true, false}) {
            tests::DesktopProtocolDouble server;
            server.delayResult = true;
            auto& snapshot = server.snapshot;
            snapshot.catalogAvailable = true;
            snapshot.catalogRevision = CatalogRevision{1};
            snapshot.runtimeRevision = RuntimeRevision{1};
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(task); });
            CatalogView state;
            client.observeCatalog([&](CatalogView view) { state = std::move(view); });
            client.start([](ConnectionView) {});
            server.drain();
            auto actions = client.catalogActions();
            actions.preview({"draft.example", 8000, "A"});
            server.preview({server.input.queryId, snapshot.sdkInstanceId,
                            ImportPreview{PreviewToken{11}, "A"}});
            server.drain();
            actions.confirm();
            server.publish({snapshot.sdkInstanceId, 0, ResyncRequired{}});
            server.drain();
            QVERIFY(server.deliverResult && state.busy);
            const RequestResult failed{
                server.submitted,
                RequestStatus::failed,
                OperationKind::commitImport,
                false,
                PublicError{"RUNTIME.UNCONFIRMED", "catalog", false, "reload", OperationId{1}},
                40};
            snapshot.eventSequence = 40;
            snapshot.recentRequestResults = {failed};
            snapshot.catalogAvailable = false;
            snapshot.catalogVerification =
                CatalogVerification{server.submitted, CatalogCommitStatus::checking};
            DesktopEvent checking{snapshot.sdkInstanceId, 40, failed};
            checking.catalogRevision = snapshot.catalogRevision;
            checking.runtimeRevision = snapshot.runtimeRevision;
            checking.catalogSnapshot = std::make_shared<const DesktopSnapshot>(snapshot);
            if (queryFirst)
                server.deliverResult(failed);
            server.publish(checking);
            if (!queryFirst)
                server.deliverResult(failed);
            server.drain();
            QVERIFY(state.busy && !state.available && !state.error.empty());
            snapshot.eventSequence = 41;
            snapshot.catalogAvailable = true;
            snapshot.catalogVerification->status = CatalogCommitStatus::committed;
            snapshot.catalogRevision = CatalogRevision{2};
            snapshot.runtimeRevision = RuntimeRevision{2};
            snapshot.nodeGroups = {{GroupId{1}, "本地", {{NodeId{2}, "A", "HTTP", false}}}};
            snapshot.selectedNodeId = NodeId{2};
            DesktopEvent verified{snapshot.sdkInstanceId, 41,
                                  RuntimeStateReconciled{OperationId{4}}};
            verified.catalogRevision = snapshot.catalogRevision;
            verified.runtimeRevision = snapshot.runtimeRevision;
            verified.catalogSnapshot = std::make_shared<const DesktopSnapshot>(snapshot);
            server.publish(verified);
            server.drain();
            QVERIFY(!state.busy && state.available && state.error.empty() && state.selected == 2);
            QCOMPARE(server.writes, 1);
            QCOMPARE(server.resultQueries, 1);
        }
    }

    void stopFailureDoesNotCancelDeadlineForLostCatalogResult() {
        using namespace contract;
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{1};
        snapshot.runtimeRevision = RuntimeRevision{1};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView state;
        client.observeCatalog([&](CatalogView view) { state = std::move(view); });
        client.start([](ConnectionView) {});
        server.drain();
        client.catalogActions().favorite(12, true);
        DesktopEvent stop{snapshot.sdkInstanceId, 40, RuntimeStateReconciled{OperationId{12}}};
        snapshot.connectionState = stop.connectionState = ConnectionState::fault;
        snapshot.proxyLeaseState = stop.proxyLeaseState = ProxyLeaseState::unknown;
        snapshot.eventSequence = 41;
        server.publish(stop);
        server.drain();
        QVERIFY(state.busy);
        QTRY_COMPARE_WITH_TIMEOUT(server.snapshots, 2, 5000);
        server.drain();
        QCOMPARE(server.resultQueries, 1);
        QCOMPARE(server.writes, 1);
        QVERIFY(!state.busy && !state.error.empty());
    }

    void recoveryFactOverridesOriginalFailedResultOnResync() {
        using namespace contract;
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{1};
        snapshot.runtimeRevision = RuntimeRevision{1};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView state;
        client.observeCatalog([&](CatalogView view) { state = std::move(view); });
        client.start([](ConnectionView) {});
        server.drain();
        client.catalogActions().favorite(12, true);
        snapshot.recentRequestResults = {{server.submitted, RequestStatus::failed}};
        snapshot.catalogVerification =
            CatalogVerification{server.submitted, CatalogCommitStatus::committed};
        snapshot.eventSequence = 42;
        snapshot.catalogRevision = CatalogRevision{2};
        server.publish({snapshot.sdkInstanceId, 42, ResyncRequired{}});
        server.drain();
        QCOMPARE(server.writes, 1);
        QCOMPARE(server.snapshots, 2);
        QVERIFY(!state.busy && state.error.empty() && state.catalogRevision == 2);
    }

    void confirmedCatalogRequiresMatchingProjectionAndNeverRepeatsWrite() {
        using namespace contract;
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{9};
        snapshot.runtimeRevision = RuntimeRevision{4};
        SdkClient client(server, server, server, [&](auto t) { server.queue.push_back(t); });
        CatalogView state;
        client.observeCatalog([&](CatalogView view) { state = std::move(view); });
        client.start([](ConnectionView) {});
        auto actions = client.catalogActions();
        server.drain();
        actions.preview({"server.example", 80, "new", "demo", "example"});
        QVERIFY(server.input.source && server.input.host.empty() && server.input.port == 0);
        const auto* auth = std::get_if<AuthenticatedHttp>(&*server.input.source);
        QVERIFY(auth && auth->host == "server.example" && auth->port == 80 &&
                auth->remark == "new" && auth->username == "demo" && auth->password == "example");
        server.preview(
            {server.input.queryId, snapshot.sdkInstanceId, ImportPreview{PreviewToken{7}, "new"}});
        server.drain();
        actions.confirm();
        actions.confirm();
        auto write = std::get<CommitImport>(server.payload);
        QCOMPARE(write.catalogRevision.value, 9u);
        QCOMPARE(write.runtimeRevision.value, 4u);
        QCOMPARE(write.token.value, 7u);
        server.receipt({snapshot.sdkInstanceId, server.submitted});
        server.drain();
        QVERIFY(state.busy && state.nodes.empty());
        const RequestResult terminal{server.submitted, RequestStatus::succeeded,
                                     OperationKind::commitImport};
        // 冻结的投影与本次发布水位不一致。恢复依赖 SDK 完整快照，不能直接采纳终态。
        DesktopEvent event{snapshot.sdkInstanceId, 40, terminal};
        event.catalogSnapshot = std::make_shared<const DesktopSnapshot>(snapshot);
        snapshot.eventSequence = 40;
        snapshot.catalogRevision = CatalogRevision{10};
        snapshot.runtimeRevision = RuntimeRevision{5};
        snapshot.recentRequestResults.push_back(terminal);
        snapshot.nodeGroups = {{GroupId{1}, "本地节点", {{NodeId{19}, "new", "HTTP", false}}}};
        snapshot.selectedNodeId = NodeId{19};
        server.publish(event);
        server.drain();
        QCOMPARE(server.snapshots, 2);
        QCOMPARE(server.writes, 1);
        QVERIFY(!state.busy && state.error.empty() && state.selected == 19);
        QCOMPARE(state.nodes.size(), 1u);
        QCOMPARE(state.nodes.front().protocol, "HTTP");
        actions.favorite(19, true);
        server.receipt({snapshot.sdkInstanceId, server.submitted,
                        PublicError{"REQUEST.BUSY", "catalog", true, "retry", OperationId{8}}});
        server.drain();
        QVERIFY(!state.busy && !state.error.empty() && !state.nodes.front().favorite);
        QCOMPARE(server.writes, 2);
    }

    void lateRejectionDoesNotCancelSnapshotDeadline() {
        tests::DesktopProtocolDouble server;
        SdkClient client(server, server, server, [&](auto t) { server.queue.push_back(t); });
        ConnectionView observed;
        client.start([&](auto view) { observed = view; });
        server.drain();
        QVERIFY(client.requestDisconnect());
        const auto id = server.snapshot.sdkInstanceId;
        server.publish({id, 41, contract::ResyncRequired{}});
        server.receipt({id, server.submitted, contract::PublicError{}});
        // 顺序交付缺口和拒绝，丢弃由缺口触发的第二份快照。
        for (int i = 0; i < 2; ++i) {
            QVERIFY(!server.queue.empty());
            auto delivery = std::move(server.queue.front());
            server.queue.pop_front();
            delivery();
        }
        QCOMPARE(server.snapshots, 2);
        QVERIFY(observed.sync == SyncState::Loading && observed.stop == StopState::Rejected);
        QTRY_VERIFY_WITH_TIMEOUT(observed.sync == SyncState::Unavailable, 5000);
        server.drain();
        QVERIFY(observed.sync == SyncState::Unavailable);
        QCOMPARE(server.writes, 1);
    }

    void pendingQueryKeepsOriginalRequest() {
        tests::DesktopProtocolDouble server;
        server.resultStatus = contract::RequestStatus::pending;
        SdkClient client(server, server, server, [&](auto t) { server.queue.push_back(t); });
        ConnectionView observed;
        client.start([&](auto view) { observed = view; });
        server.drain();
        QVERIFY(client.requestDisconnect());
        const auto id = server.snapshot.sdkInstanceId;
        server.snapshot.eventSequence = 41;
        server.publish({id, 41, contract::ResyncRequired{}});
        server.drain();
        QCOMPARE(server.resultQueries, 1);
        QVERIFY(observed.stop == StopState::Waiting);
        QVERIFY(!client.requestDisconnect());
        server.publish(
            {id, 42,
             contract::RequestResult{server.submitted, contract::RequestStatus::succeeded}});
        server.drain();
        QVERIFY(observed.stop == StopState::Succeeded);
        QCOMPARE(server.writes, 1);
    }

    void terminalBeforeReceipt() {
        tests::DesktopProtocolDouble server;
        SdkClient client(server, server, server, [&](auto t) { server.queue.push_back(t); });
        ConnectionView observed;
        client.start([&](auto view) { observed = view; });
        server.drain();
        QVERIFY(client.requestDisconnect());
        QVERIFY(!client.requestDisconnect());
        const auto id = server.snapshot.sdkInstanceId;
        server.publish(
            {id, 40,
             contract::RequestResult{server.submitted, contract::RequestStatus::succeeded}});
        server.receipt({id, server.submitted});
        server.drain();
        QVERIFY(observed.stop == StopState::Succeeded);
        QCOMPARE(server.writes, 1);
    }

    void missingResultBecomesUnknown() {
        tests::DesktopProtocolDouble server;
        SdkClient client(server, server, server, [&](auto t) { server.queue.push_back(t); });
        ConnectionView observed;
        client.start([&](auto view) { observed = view; });
        server.drain();
        QVERIFY(client.requestDisconnect());
        server.publish({server.snapshot.sdkInstanceId, 41, contract::ResyncRequired{}});
        server.drain();
        QVERIFY(observed.stop == StopState::Unknown);
        QCOMPARE(server.writes, 1);
        QCOMPARE(server.snapshots, 2);
    }
};

QTEST_GUILESS_MAIN(ContractClientTests)
#include "B04-ui-presentation-to-contract.integration-tests.moc"
