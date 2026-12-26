// U12 · 旧窗口与版本不兼容时禁止提交，序号缺口按代次合并。
// 验证　CTest · sdk-client.unit-tests
#include "sdk-client.hpp"
#include "../../../support/desktop-protocol-double.hpp"
#include "desktop-text.hpp"
#include "export-file-selection.hpp"
#include "import-file-selection.hpp"

#include <QDateTime>
#include <QScopeGuard>
#include <QtTest/QTest>
#include <algorithm>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::ui::presentation;
using namespace nuclearboat::contract;

namespace {
class TrafficQueries final : public DesktopQueries {
public:
    explicit TrafficQueries(tests::DesktopProtocolDouble& server) : server_(server) {}
    GetTrafficStats input{};
    std::function<void(TrafficStatsReply)> reply;
    int released{};
    QueryHandle runQuery(GetTrafficStats request,
                         std::function<void(TrafficStatsReply)> show) override {
        input = request;
        reply = std::move(show);
        return {input.queryId, [this] { ++released; }};
    }
    QueryHandle runQuery(ListProxyLogs query, std::function<void(ActivityLogReply)> show) override {
        return server_.runQuery(query, std::move(show));
    }
    QueryHandle runQuery(ListDnsLogs query, std::function<void(ActivityLogReply)> show) override {
        return server_.runQuery(query, std::move(show));
    }
    QueryHandle runQuery(GetDesktopSnapshot query,
                         std::function<void(SnapshotReply)> show) override {
        return server_.runQuery(query, std::move(show));
    }
    QueryHandle runQuery(GetRequestResult query,
                         std::function<void(RequestResultReply)> show) override {
        return server_.runQuery(query, std::move(show));
    }
    QueryHandle runQuery(GetNodeDetails query,
                         std::function<void(NodeDetailsReply)> show) override {
        return server_.runQuery(query, std::move(show));
    }
    QueryHandle runQuery(PreviewImport query, std::function<void(PreviewReply)> show) override {
        return server_.runQuery(query, std::move(show));
    }

private:
    tests::DesktopProtocolDouble& server_;
};
} // namespace

class ClientSyncTests final : public QObject {
    Q_OBJECT

    static void prepareConnection(tests::DesktopProtocolDouble& server) {
        auto& state = server.snapshot;
        state.catalogAvailable = true;
        state.catalogRevision = CatalogRevision{5};
        state.runtimeRevision = RuntimeRevision{4};
        state.nodeGroups.push_back(
            {GroupId{1}, "Local", {{NodeId{7}, "First", "HTTP"}, {NodeId{9}, "Exit", "HTTP"}}});
        state.selectedNodeId = NodeId{7};
    }

    static void prepareOnlineSelection(tests::DesktopProtocolDouble& server) {
        prepareConnection(server);
        auto& state = server.snapshot;
        state.connectionAvailable = state.connectionEnabled = state.onlineSelectionAvailable = true;
        state.connectionState = ConnectionState::on;
        state.proxyLeaseState = ProxyLeaseState::held;
        state.runtimeGeneration = RuntimeGeneration{6};
        state.activeNodeId = NodeId{7};
        state.nodeGroups.front().nodes.push_back({NodeId{11}, "Third", "HTTP"});
    }

    static void prepareOnlineRefresh(tests::DesktopProtocolDouble& server) {
        prepareOnlineSelection(server);
        auto& state = server.snapshot;
        state.onlineSubscriptionAvailable = state.subscriptionRefreshAvailable = true;
        state.nodeGroups.push_back({GroupId{8},
                                    "Pacific",
                                    {{NodeId{21}, "Old", "HTTP", true}},
                                    SubscriptionId{71},
                                    {},
                                    1700000000});
    }

    static void confirmStop(DesktopSnapshot& state) {
        state.connectionEnabled = false;
        state.connectionState = ConnectionState::off;
        state.proxyLeaseState = ProxyLeaseState::none;
        state.runtimeGeneration.reset();
        state.activeNodeId.reset();
    }

    static void publishConnection(tests::DesktopProtocolDouble& server,
                                  std::optional<RequestResult> result = {},
                                  std::optional<PublicError> exit = {},
                                  std::optional<SubscriptionRefreshFact> source = {}) {
        auto& state = server.snapshot;
        DesktopEvent event{state.sdkInstanceId, ++state.eventSequence, RuntimeStateReconciled{}};
        if (exit)
            event.payload = RuntimeStateReconciled{exit->operationId, exit};
        if (source)
            event.payload = *source;
        if (result) {
            result->eventSequence = state.eventSequence;
            event.payload = *result;
        }
        event.catalogRevision = state.catalogRevision;
        event.runtimeRevision = state.runtimeRevision;
        event.runtimeGeneration = state.runtimeGeneration;
        event.connectionState = state.connectionState;
        event.proxyLeaseState = state.proxyLeaseState;
        event.catalogSnapshot = std::make_shared<const DesktopSnapshot>(state);
        server.publish(std::move(event));
        server.drain();
    }

private slots:
    void trafficStatisticsFollowTheLatestRangeInstanceAndReportedOffset() {
        tests::DesktopProtocolDouble server;
        prepareConnection(server);
        TrafficQueries queries(server);
        SdkClient client(server, queries, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        const auto instance = server.snapshot.sdkInstanceId;
        int delivered{};
        std::optional<TrafficStatsView> page;
        const auto show = [&](auto result) {
            ++delivered;
            page = std::move(result);
        };
        actions.requestStatistics(TrafficPeriod::Today, show);
        const auto old = queries.input;
        const auto late = queries.reply;
        QVERIFY(old.validEnvelope() && old.range == TrafficRange::today &&
                old.sdkInstanceId == instance);
        actions.requestStatistics(TrafficPeriod::Week, show);
        const auto query = queries.input;
        QVERIFY(query.validEnvelope() && query.range == TrafficRange::lastSevenDays &&
                query.queryId != old.queryId && queries.released == 1);
        late({old.queryId, instance, TrafficStats{old.range}});
        TrafficStats stats{query.range, true, 16, 8, 90, 35};
        stats.buckets.resize(7);
        stats.buckets[3] = {0, 0, true};
        stats.buckets[4] = {90, 35, true, true};
        QVERIFY(stats.valid());
        queries.reply({old.queryId, instance, stats});
        queries.reply({query.queryId, SdkInstanceId{99}, stats});
        server.drain();
        QCOMPARE(delivered, 0);
        queries.reply({query.queryId, instance, stats});
        queries.reply({query.queryId, instance, stats});
        server.drain();
        QVERIFY(delivered == 1 && page && page->available && page->period == TrafficPeriod::Week);
        QVERIFY(page->firstDate == "1970-01-02" && page->utcOffsetHours == 8 &&
                page->uploadBytes == 90 && page->downloadBytes == 35 && page->buckets.size() == 7);
        QVERIFY(!page->buckets.front().measured && page->buckets[3].measured &&
                !page->buckets[3].gap && page->buckets[4].gap && page->buckets[4].measured);
        for (int fault = 0; fault < 3; ++fault) {
            actions.requestStatistics(TrafficPeriod::Week, show);
            auto bad = stats;
            if (fault == 0)
                bad = TrafficStats{TrafficRange::today};
            if (fault == 1)
                ++bad.downloadBytes;
            if (fault == 2)
                bad.buckets.pop_back();
            queries.reply({queries.input.queryId, instance, bad});
            server.drain();
            QVERIFY(!page && delivered == fault + 2);
        }
        actions.requestStatistics(TrafficPeriod::Today, show);
        TrafficStats day{TrafficRange::today, true, 5, -5};
        day.buckets.resize(24);
        queries.reply({queries.input.queryId, instance, day});
        server.drain();
        QVERIFY(page && page->firstDate == "1970-01-01" && page->utcOffsetHours == -5);
        actions.requestStatistics(TrafficPeriod::Today, show);
        queries.reply({queries.input.queryId, instance, TrafficStats{}});
        server.drain();
        QVERIFY(page && !page->available && page->buckets.empty());
        actions.requestStatistics(TrafficPeriod::Today, show);
        actions.cancelActivity();
        queries.reply({queries.input.queryId, instance, day});
        server.drain();
        QVERIFY(delivered == 6 && queries.released == 8 && !server.writes &&
                !server.rateSubscriptions);
    }

    void clearingLogsNeverCancelsALaterStatisticsOrDnsQuery() {
        for (int destination = 0; destination < 3; ++destination) {
            tests::DesktopProtocolDouble server;
            prepareConnection(server);
            TrafficQueries queries(server);
            SdkClient client(server, queries, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView state;
            bool lostInstance = false;
            client.observeCatalog([&](auto next) {
                if (state.activityInstance && !next.activityInstance)
                    lostInstance = true;
                state = std::move(next);
            });
            client.start([](ConnectionView) {});
            server.drain();
            const auto instance = server.snapshot.sdkInstanceId;
            const auto actions = client.catalogActions();
            std::optional<ActivityPageView> page;
            actions.requestActivity(ActivityCategory::Proxy, ActivityNavigation::First,
                                    [&](auto result) { page = std::move(result); });
            server.replyActivity({server.proxyLogInput.queryId, instance,
                                  ActivityLogPage{LogCategory::proxy,
                                                  true,
                                                  {{1700000000000, ActivityResult::proxied, 42}},
                                                  0,
                                                  ClearToken{81}}});
            server.drain();
            QVERIFY(page && page->clearScope);
            bool cleared = false, delivered = false;
            actions.clearActivity(ActivityCategory::Proxy, page->clearScope,
                                  [&](bool ok) { cleared = ok; });
            actions.cancelActivity();
            if (destination == 1)
                actions.requestActivity(ActivityCategory::Dns, ActivityNavigation::First,
                                        [&](auto result) { delivered = bool(result); });
            else
                actions.requestStatistics(TrafficPeriod::Today,
                                          [&](auto result) { delivered = bool(result); });
            RequestResult result{server.submitted, RequestStatus::succeeded,
                                 OperationKind::clearActivityLogs};
            result.clearedLogCount = 1;
            if (destination == 2) {
                result.eventSequence = ++server.snapshot.eventSequence;
                server.snapshot.recentRequestResults.push_back(result);
                server.publish({instance, server.snapshot.eventSequence, ResyncRequired{}});
                server.drain();
                QVERIFY(lostInstance && queries.released == 1);
            } else
                publishConnection(server, result);
            QVERIFY(cleared && !delivered && !state.busy && server.writes == 1);
            if (destination == 1)
                server.replyActivity({server.dnsLogInput.queryId, instance,
                                      ActivityLogPage{LogCategory::dns, true}});
            else
                queries.reply({queries.input.queryId, instance, TrafficStats{}});
            server.drain();
            QCOMPARE(delivered, destination != 2);
        }
    }

    void clearActivityConsumesOnlyTheCurrentPageGrantAndVerifiesTheOriginalRequest() {
        for (bool dns : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineSelection(server);
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](auto next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            const auto instance = server.snapshot.sdkInstanceId;
            const auto category = dns ? ActivityCategory::Dns : ActivityCategory::Proxy;
            const auto other = dns ? ActivityCategory::Proxy : ActivityCategory::Dns;
            const auto kind = dns ? LogCategory::dns : LogCategory::proxy;
            std::optional<ActivityPageView> page;
            const auto read = [&](std::optional<ClearToken> grant) {
                actions.requestActivity(category, ActivityNavigation::First,
                                        [&](auto result) { page = std::move(result); });
                ActivityLogPage logs{
                    kind, true, {{1700000000000, ActivityResult::failed, 42}}, 0, grant};
                QVERIFY(logs.valid());
                server.replyActivity(
                    {dns ? server.dnsLogInput.queryId : server.proxyLogInput.queryId, instance,
                     logs});
                server.drain();
                QVERIFY(page && page->available && bool(page->clearScope) == grant.has_value());
            };
            int rejected = 0;
            const auto reject = [&](bool ok) {
                QVERIFY(!ok);
                ++rejected;
            };
            read({});
            actions.clearActivity(category, 0, reject);
            read(ClearToken{81});
            const auto stale = page->clearScope;
            actions.cancelActivity();
            actions.clearActivity(category, stale, reject);
            read(ClearToken{82});
            const auto current = page->clearScope;
            QVERIFY(stale != current);
            actions.clearActivity(other, current, reject);
            actions.clearActivity(category, stale, reject);
            QCOMPARE(server.writes, 0);
            QCOMPARE(rejected, 4);
            std::optional<bool> cleared;
            actions.clearActivity(category, current, [&](bool ok) { cleared = ok; });
            const ClearActivityLogs expected{kind, ClearToken{82}};
            QCOMPARE(std::get<ClearActivityLogs>(server.payload), expected);
            actions.clearActivity(category, current, reject);
            QCOMPARE(server.writes, 1);
            QVERIFY(view.busy && !cleared);
            server.receipt({instance, server.submitted,
                            PublicError{"REQUEST.BUSY", "clearActivity", true, "retry",
                                        OperationId{3}, server.submitted}});
            server.drain();
            QVERIFY(cleared == false && !view.busy && view.error.empty());
            actions.clearActivity(category, current, reject);
            QCOMPARE(rejected, 6);
            QCOMPARE(server.writes, 1);
            read(ClearToken{83});
            cleared.reset();
            actions.clearActivity(category, page->clearScope, [&](bool ok) { cleared = ok; });
            server.receipt({instance, server.submitted});
            server.drain();
            QVERIFY(!cleared && view.busy);
            RequestResult success{server.submitted, RequestStatus::succeeded,
                                  OperationKind::clearActivityLogs};
            success.clearedLogCount = 0;
            QVERIFY(success.validTerminal());
            if (dns) {
                success.eventSequence = ++server.snapshot.eventSequence;
                server.delayResult = true;
                server.publish({instance, server.snapshot.eventSequence, ResyncRequired{}});
                server.drain();
                QVERIFY(view.busy && !cleared && view.activityInstance == instance.value &&
                        server.pendingReplies.contains(success.requestId.value));
                server.deliverResult(success);
                server.drain();
            } else {
                publishConnection(server, success);
            }
            QVERIFY(cleared == true && view.connection && !view.busy && view.error.empty());
            actions.clearActivity(category, page->clearScope, reject);
            QCOMPARE(rejected, 7);
            QCOMPARE(server.writes, 2);
        }
    }

    void activityPagesRemainReadOnlyAndBoundToTheirSource() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            prepareConnection(server);
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](auto next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            const auto instance = server.snapshot.sdkInstanceId;
            QCOMPARE(view.activityInstance, instance.value);
            QCOMPARE(server.activityQueries, 0);
            std::optional<ActivityPageView> page;
            int delivered = 0;
            auto show = [&](auto result) {
                ++delivered;
                page = std::move(result);
            };
            actions.requestActivity(ActivityCategory::Proxy, ActivityNavigation::First, show);
            const auto proxy = server.proxyLogInput;
            QVERIFY(proxy.queryId.valid() && proxy.sdkInstanceId == instance && !proxy.cursor &&
                    proxy.pageSize == 20 && !view.busy && server.replyActivity);
            const auto first = server.replyActivity;
            ActivityLogPage logs{LogCategory::proxy,
                                 true,
                                 {{1700000000000, ActivityResult::proxied, 42}},
                                 37,
                                 ClearToken{81}};
            QVERIFY(logs.valid());
            first({QueryId{proxy.queryId.value + 1}, instance, logs});
            first({proxy.queryId, SdkInstanceId{90}, logs});
            server.drain();
            QCOMPARE(delivered, 0);
            first({proxy.queryId, instance, logs});
            first({proxy.queryId, instance, logs});
            server.drain();
            QCOMPARE(delivered, 1);
            QVERIFY(page && page->available && page->rows.size() == 1 && page->hasNext &&
                    !page->hasPrevious);
            const auto originalScope = page->clearScope;
            QVERIFY(originalScope);
            const auto& row = page->rows.front();
            QCOMPARE(row.localTime, QDateTime::fromMSecsSinceEpoch(1700000000000)
                                        .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
                                        .toStdString());
            QCOMPARE(row.result, english ? "Proxied" : "代理");
            QCOMPARE(row.durationMs, 42u);
            actions.requestActivity(ActivityCategory::Dns, ActivityNavigation::Next, show);
            QVERIFY(!page && server.activityQueries == 1);
            actions.requestActivity(ActivityCategory::Proxy, ActivityNavigation::Next, show);
            QCOMPARE(server.proxyLogInput.cursor, 37u);
            auto second = logs;
            second.rows.front().result = ActivityResult::direct;
            second.nextCursor = 44;
            server.replyActivity({server.proxyLogInput.queryId, instance, second});
            server.drain();
            QVERIFY(page && page->hasNext && page->hasPrevious);
            actions.requestActivity(ActivityCategory::Proxy, ActivityNavigation::Next, show);
            QCOMPARE(server.proxyLogInput.cursor, 44u);
            auto third = logs;
            third.rows.front().result = ActivityResult::rejected;
            third.nextCursor = 0;
            server.replyActivity({server.proxyLogInput.queryId, instance, third});
            server.drain();
            QVERIFY(page && !page->hasNext && page->hasPrevious);
            actions.requestActivity(ActivityCategory::Proxy, ActivityNavigation::Previous, show);
            QCOMPARE(server.proxyLogInput.cursor, 37u);
            server.replyActivity({server.proxyLogInput.queryId, instance, second});
            server.drain();
            QVERIFY(page && page->hasNext && page->hasPrevious);
            QCOMPARE(page->rows.front().result, english ? "Direct" : "直连");
            actions.requestActivity(ActivityCategory::Proxy, ActivityNavigation::Previous, show);
            QVERIFY(page && page->hasNext && !page->hasPrevious);
            QVERIFY(page->clearScope && page->clearScope != originalScope);
            QCOMPARE(page->rows.front().result, english ? "Proxied" : "代理");
            QCOMPARE(server.activityQueries, 4);
            actions.requestActivity(ActivityCategory::Proxy, ActivityNavigation::Next, show);
            QCOMPARE(server.proxyLogInput.cursor, 37u);
            const auto older = server.replyActivity;
            auto old = server.proxyLogInput.queryId;
            actions.cancelActivity();
            actions.requestActivity(ActivityCategory::Dns, ActivityNavigation::First, show);
            const auto dns = server.dnsLogInput;
            QVERIFY(dns.sdkInstanceId == instance && !dns.cursor && dns.pageSize == 20);
            older({old, instance, logs});
            server.replyActivity(
                {dns.queryId, instance, ActivityLogPage{LogCategory::dns, false, {}}});
            server.drain();
            QVERIFY(page && !page->available && page->rows.empty() && !page->hasNext);
            QCOMPARE(delivered, 7);
            actions.requestActivity(ActivityCategory::Dns, ActivityNavigation::First, show);
            server.replyActivity({server.dnsLogInput.queryId, instance,
                                  ActivityLogPage{LogCategory::dns, true, {}}});
            server.drain();
            QVERIFY(page && page->available && page->rows.empty());
            actions.requestActivity(ActivityCategory::Dns, ActivityNavigation::First, show);
            server.replyActivity({server.dnsLogInput.queryId, instance, logs});
            server.drain();
            QVERIFY(!page && delivered == 9);
            actions.requestActivity(ActivityCategory::Proxy, ActivityNavigation::First, show);
            old = server.proxyLogInput.queryId;
            server.snapshot.sdkInstanceId = SdkInstanceId{91};
            server.publish({instance, server.snapshot.eventSequence + 1, ResyncRequired{}});
            server.drain();
            server.replyActivity({old, instance, logs});
            server.drain();
            QCOMPARE(view.activityInstance, 91u);
            QCOMPARE(delivered, 9);
            QVERIFY(!view.busy && view.error.empty());
            QCOMPARE(server.writes, 0);
        }
    }

    void waitingNetworkNeedsAnIntactSelectionAndCanOnlyBeCancelled() {
        tests::DesktopProtocolDouble server;
        prepareConnection(server);
        auto& state = server.snapshot;
        state.connectionAvailable = state.connectionEnabled = true;
        state.connectionState = ConnectionState::waitingNetwork;
        state.networkStatus = NetworkAvailability::offline;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](auto next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        auto actions = client.catalogActions();
        QVERIFY(view.waitingNetwork && view.canToggleConnection && !view.connection &&
                !view.connectionGeneration && !view.available && !view.pause && !view.interruption);
        const auto valid = state;
        const auto reject = [&](auto corrupt) {
            const auto sequence = state.eventSequence;
            state = valid;
            state.eventSequence = sequence;
            corrupt(state);
            publishConnection(server);
            QVERIFY(!view.waitingNetwork && !view.canToggleConnection && !view.connection);
            actions.toggleConnection();
            QCOMPARE(server.writes, 0);
        };
        reject([](auto& next) { next.connectionEnabled = false; });
        reject([](auto& next) { next.proxyLeaseState = ProxyLeaseState::unknown; });
        reject([](auto& next) { next.runtimeGeneration = RuntimeGeneration{4}; });
        reject([](auto& next) { next.activeNodeId = NodeId{7}; });
        reject([](auto& next) { next.connectedAtUnixMs = 500; });
        reject([](auto& next) { next.interruptedNodeId = NodeId{7}; });
        reject([](auto& next) { next.pauseId = 10; });
        reject([](auto& next) { next.selectedNodeId.reset(); });
        reject([](auto& next) { next.selectedNodeId = NodeId{17}; });
        state.selectedNodeId = NodeId{7};
        state.networkStatus = NetworkAvailability::unknown;
        publishConnection(server);
        QVERIFY(view.waitingNetwork && view.canToggleConnection && !view.canPauseConnection);
        actions.select(9);
        actions.pauseConnection(4);
        QCOMPARE(server.writes, 0);
        actions.toggleConnection();
        actions.toggleConnection();
        QCOMPARE(server.writes, 1);
        QCOMPARE(std::get<SetConnectionEnabled>(server.payload), SetConnectionEnabled{false});
        QVERIFY(view.busy && view.waitingNetwork && !view.canToggleConnection);
        confirmStop(state);
        state.networkStatus = NetworkAvailability::offline;
        publishConnection(server, RequestResult{server.submitted, RequestStatus::succeeded,
                                                OperationKind::setConnectionEnabled});
        QVERIFY(!view.busy && !view.waitingNetwork && !view.canToggleConnection && view.available &&
                view.error.empty());
        state.networkStatus = NetworkAvailability::online;
        publishConnection(server);
        publishConnection(server);
        QVERIFY(view.canToggleConnection && !view.connection && !view.waitingNetwork);
        QCOMPARE(server.writes, 1);
    }

    void onlyNewRuntimeFactsCanEndNetworkWaitAndFailureUsesTheInterruptionRow() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            prepareOnlineSelection(server);
            auto& state = server.snapshot;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](auto next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            auto release = [&] {
                state.networkStatus = NetworkAvailability::offline;
                publishConnection(server);
                QVERIFY(!view.waitingNetwork && view.connection);
                state.connectionState = ConnectionState::waitingNetwork;
                state.proxyLeaseState = ProxyLeaseState::none;
                state.runtimeGeneration.reset();
                state.activeNodeId.reset();
                publishConnection(server);
                QVERIFY(view.waitingNetwork && !view.connection && !view.canSelectOnline);
                state.networkStatus = NetworkAvailability::online;
                publishConnection(server);
                publishConnection(server);
                QVERIFY(view.waitingNetwork && !view.connection && !view.connectionGeneration);
                QCOMPARE(server.writes, 0);
            };
            release();
            state.connectionState = ConnectionState::on;
            state.proxyLeaseState = ProxyLeaseState::held;
            state.runtimeGeneration = RuntimeGeneration{8};
            state.activeNodeId = state.selectedNodeId;
            publishConnection(server);
            QVERIFY(!view.waitingNetwork && view.connection && view.connectionGeneration == 8 &&
                    view.canSelectOnline);
            release();
            confirmStop(state);
            state.interruptedNodeId = state.selectedNodeId;
            const PublicError failure{"RUNTIME.UNAVAILABLE", "resume", true, "retry",
                                      OperationId{18}};
            publishConnection(server, {}, failure);
            QVERIFY(!view.waitingNetwork && view.interruption && !view.connection &&
                    view.canToggleConnection && view.available && view.error.empty());
            state.interruptedNodeId.reset();
            state.routeMode = RouteMode::direct;
            publishConnection(server, {}, failure);
            QVERIFY(!view.interruption && !view.waitingNetwork);
            QCOMPARE(view.error, english ? "Could not resume. Try again." : "恢复连接失败，请重试");
            state.connectionState = ConnectionState::fault;
            state.proxyLeaseState = ProxyLeaseState::unknown;
            publishConnection(
                server, {},
                PublicError{"RUNTIME.UNCONFIRMED", "resume", true, "verify", OperationId{19}});
            QVERIFY(!view.interruption && !view.waitingNetwork && !view.canToggleConnection);
            QCOMPARE(view.error,
                     english ? "System proxy restoration unconfirmed." : "系统代理恢复未确认");
            QCOMPARE(server.writes, 0);
        }
    }

    void offlineRevokesRemoteWorkButKeepsLocalSelectionAndConfirmedStop() {
        for (bool connected : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineRefresh(server);
            auto& state = server.snapshot;
            if (!connected)
                confirmStop(state);
            state.measurementAvailable = state.onlineAppendAvailable = true;
            state.onlineProfileActivationAvailable = true;
            state.nodeGroups.front().nodes.front().latencyMilliseconds = 42;
            state.routingProfiles = {{1, "default.conf", 0, 12}};
            state.defaultRoutingProfileId = state.activeRoutingProfileId = 1;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](auto next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(!view.networkStatus && view.canToggleConnection && view.canRefreshSubscription);
            state.networkStatus = NetworkAvailability::offline;
            publishConnection(server);
            QVERIFY(view.offline() && !view.canTestAll && !view.canTestSingle);
            QVERIFY(!view.canSelectOnline && !view.canAppendHttpOnline &&
                    !view.canAppendSubscriptionOnline && !view.canRefreshSubscription);
            QCOMPARE(view.canActivateProfile, !connected);
            QCOMPARE(view.canToggleConnection, connected);
            QCOMPARE(view.available, !connected);
            QCOMPARE(view.nodes.front().latency, "42 ms");
            QVERIFY(view.nodes.front().latencyMs == 42 && view.selected == 7);
            actions.testLatency(7);
            actions.testAll();
            actions.refreshSubscription(71);
            actions.refreshAll();
            if (connected)
                actions.select(9);
            else
                actions.toggleConnection();
            int refused = 0;
            auto denied = [&](auto preview) {
                QVERIFY(!preview);
                ++refused;
            };
            actions.prepareProfileUrl("work", "https://source.invalid/rules", denied);
            actions.prepareSubscription({"Study", "https://source.invalid/list", "", "", 1},
                                        denied);
            QCOMPARE(refused, 2);
            QVERIFY(!server.preview && !view.busy);
            state.networkStatus = NetworkAvailability::unknown;
            publishConnection(server);
            QVERIFY(view.networkStatus == NetworkViewStatus::Unknown && view.canToggleConnection &&
                    view.canRefreshSubscription && view.canTestAll && view.canTestSingle);
            QCOMPARE(view.canSelectOnline, connected);
            QCOMPARE(view.canAppendHttpOnline, connected);
            QCOMPARE(view.canAppendSubscriptionOnline, connected);
            state.networkStatus = NetworkAvailability::online;
            publishConnection(server);
            QVERIFY(view.networkStatus == NetworkViewStatus::Online && view.canActivateProfile);
            state.networkStatus.reset();
            publishConnection(server);
            QVERIFY(!view.networkStatus);
            state.networkStatus = NetworkAvailability::offline;
            publishConnection(server);
            QCOMPARE(server.writes, 0);
            if (connected) {
                actions.toggleConnection();
                QVERIFY(!std::get<SetConnectionEnabled>(server.payload).enabled);
            } else {
                actions.select(9);
                QCOMPARE(std::get<SelectNode>(server.payload).nodeId, NodeId{9});
            }
            QCOMPARE(server.writes, 1);
        }
    }

    void networkLossRevokesRemoteReadsAndTokensButNotLocalProfileWork() {
        tests::DesktopProtocolDouble server;
        prepareConnection(server);
        auto& state = server.snapshot;
        state.routingProfiles = {{1, "default.conf", 0, 12}};
        state.defaultRoutingProfileId = state.activeRoutingProfileId = 1;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](auto next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        auto actions = client.catalogActions();
        actions.prepareProfileUrl("work", "https://source.invalid/rules",
                                  [](auto) { QFAIL("Late URL read"); });
        QVERIFY(view.busy && server.preview);
        auto delayed = server.preview;
        auto query = server.input.queryId;
        state.networkStatus = NetworkAvailability::offline;
        publishConnection(server);
        QVERIFY(!view.busy && view.error.empty());
        ImportPreview profile{};
        profile.routingProfile =
            RoutingProfilePreview{PreviewToken{(1ull << 62) | 3}, "work.conf", 1, 12};
        delayed({query, state.sdkInstanceId, profile});
        server.drain();
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token,
                 profile.routingProfile->token);
        state.networkStatus = NetworkAvailability::unknown;
        publishConnection(server);
        bool ready = false;
        actions.prepareSubscription({"Study", "https://source.invalid/list", "", "", 1},
                                    [&](auto value) { ready = value.has_value(); });
        ImportPreview subscription{};
        subscription.subscription = SubscriptionPreview{PreviewToken{(3ull << 62) | 5}, "Study", 1};
        server.preview({server.input.queryId, state.sdkInstanceId, subscription});
        server.drain();
        QVERIFY(ready);
        state.networkStatus = NetworkAvailability::offline;
        publishConnection(server);
        actions.resolveSubscription(true);
        QCOMPARE(server.writes, 2);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token,
                 subscription.subscription->token);
        ready = false;
        actions.prepareProfile("work", "MATCH,PROXY\n",
                               [&](auto value) { ready = value.has_value(); });
        publishConnection(server);
        QVERIFY(view.busy);
        profile.routingProfile->token = PreviewToken{(1ull << 62) | 7};
        server.preview({server.input.queryId, state.sdkInstanceId, profile});
        server.drain();
        QVERIFY(ready);
        actions.resolveProfile(true);
        QCOMPARE(std::get<CommitImport>(server.payload).token, profile.routingProfile->token);
    }

    void offlinePausedConnectionCanOnlyCancelItsSchedule() {
        tests::DesktopProtocolDouble server;
        prepareConnection(server);
        auto& state = server.snapshot;
        state.connectionAvailable = state.connectionEnabled = true;
        state.connectionState = ConnectionState::paused;
        state.pauseId = 13;
        state.resumeAtUtc = 1700000300000;
        state.networkStatus = NetworkAvailability::offline;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](auto next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        QVERIFY(view.pause && view.canToggleConnection);
        actions.resolvePause(*view.pause, PauseAction::Resume);
        QCOMPARE(server.writes, 0);
        actions.resolvePause(*view.pause, PauseAction::Cancel);
        QCOMPARE(server.writes, 1);
        QVERIFY(!std::get<SetConnectionEnabled>(server.payload).enabled);
    }

    void restoredPauseOnlyAcceptsTheCurrentInstanceAndPlan() {
        for (auto action : {PauseAction::Resume, PauseAction::Cancel}) {
            tests::DesktopProtocolDouble server;
            prepareConnection(server);
            auto& state = server.snapshot;
            state.connectionAvailable = state.connectionEnabled = true;
            state.connectionState = ConnectionState::paused;
            state.proxyLeaseState = ProxyLeaseState::none;
            state.pauseId = 13;
            state.resumeAtUtc = 1700000300000;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(view.pause && view.canToggleConnection && !view.available && !view.connection);
            const auto prior = *view.pause;
            ++state.pauseId;
            publishConnection(server);
            actions.resolvePause(prior, action);
            const auto oldInstance = state.sdkInstanceId;
            const auto old = *view.pause;
            state.sdkInstanceId = SdkInstanceId{92};
            server.publish({oldInstance, state.eventSequence + 1, ResyncRequired{}});
            server.drain();
            QVERIFY(view.pause && view.pause->instance == 92 && view.pause->pauseId == old.pauseId);
            actions.resolvePause(old, action);
            const auto current = *view.pause;
            actions.resolvePause(current, PauseAction::Idle);
            QCOMPARE(server.writes, 0);
            actions.resolvePause(current, action);
            actions.resolvePause(current, PauseAction::Resume);
            actions.resolvePause(current, PauseAction::Cancel);
            QCOMPARE(server.writes, 1);
            QVERIFY(view.busy && !view.canToggleConnection && view.pause == current &&
                    view.pauseAction == action);
            const bool resume = action == PauseAction::Resume;
            if (resume)
                QCOMPARE(std::get<ResumeConnection>(server.payload), ResumeConnection{14});
            else
                QCOMPARE(std::get<SetConnectionEnabled>(server.payload),
                         SetConnectionEnabled{false});
            RequestResult result{server.submitted, RequestStatus::succeeded,
                                 resume ? OperationKind::resumeConnection
                                        : OperationKind::setConnectionEnabled};
            state.pauseId = state.resumeAtUtc = 0;
            if (resume) {
                state.connectionState = ConnectionState::on;
                state.proxyLeaseState = ProxyLeaseState::held;
                state.runtimeGeneration = RuntimeGeneration{8};
                state.activeNodeId = NodeId{7};
            } else {
                confirmStop(state);
            }
            result.eventSequence = ++state.eventSequence;
            server.delayResult = true;
            server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
            server.drain();
            QVERIFY(view.busy && server.pendingReplies.contains(result.requestId.value));
            server.deliverResult(result);
            server.drain();
            QVERIFY(!view.busy && view.pauseAction == PauseAction::Idle && !view.pause &&
                    view.selected == 7 && view.error.empty() && view.canToggleConnection &&
                    view.connection.has_value() == resume && view.available != resume);
            actions.resolvePause(current, action);
            QCOMPARE(server.writes, 1);
        }
    }

    void manualResumeNeedsBothTheCorrectTerminalAndTheConfirmedExit() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            prepareConnection(server);
            auto& state = server.snapshot;
            state.connectionAvailable = state.connectionEnabled = true;
            state.connectionState = ConnectionState::paused;
            state.proxyLeaseState = ProxyLeaseState::none;
            state.pauseId = 13;
            state.resumeAtUtc = 1700000300000;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(view.pause);
            const auto current = *view.pause;
            for (const auto kind :
                 {OperationKind::setConnectionEnabled, OperationKind::resumeConnection}) {
                actions.resolvePause(current, PauseAction::Resume);
                publishConnection(server,
                                  RequestResult{server.submitted, RequestStatus::succeeded, kind});
                QVERIFY(!view.error.empty() && view.pause == current && !view.connection &&
                        !view.busy);
            }
            actions.resolvePause(current, PauseAction::Cancel);
            server.receipt({state.sdkInstanceId, server.submitted,
                            PublicError{"REQUEST.BUSY", "stop", true, "retry", OperationId{1},
                                        server.submitted}});
            server.drain();
            QCOMPARE(view.error,
                     english ? "Could not cancel pause. Try again." : "取消暂停失败，请重试");
            QVERIFY(view.canToggleConnection && view.pause == current);
            actions.resolvePause(current, PauseAction::Resume);
            RequestResult failure{server.submitted, RequestStatus::failed,
                                  OperationKind::resumeConnection};
            failure.error = PublicError{"RUNTIME.UNAVAILABLE", "resume",        true, "retry",
                                        OperationId{2},        server.submitted};
            confirmStop(state);
            state.pauseId = state.resumeAtUtc = 0;
            publishConnection(server, failure);
            QCOMPARE(view.error, english ? "Could not resume. Try again." : "恢复连接失败，请重试");
            QVERIFY(!view.pause && !view.busy && view.available && !view.connection);
            QCOMPARE(server.writes, 4);
        }
    }

    void pauseUsesOneGenerationAndRestoresOnlyFromVerifiedRuntimeFacts() {
        tests::DesktopProtocolDouble server;
        prepareOnlineSelection(server);
        auto& state = server.snapshot;
        state.activeNodeId = NodeId{9};
        state.measurementAvailable = true;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        QVERIFY(view.canPauseConnection && !view.pause && !view.pausing);
        actions.pauseConnection(5);
        actions.pauseConnection(0);
        QCOMPARE(server.writes, 0);
        actions.pauseConnection(6);
        actions.pauseConnection(6);
        actions.toggleConnection();
        const PauseConnection expected{RuntimeGeneration{6}, 300};
        QCOMPARE(std::get<PauseConnection>(server.payload), expected);
        QCOMPARE(server.writes, 1);
        server.receipt({state.sdkInstanceId, server.submitted});
        server.drain();
        QVERIFY(view.busy && view.pausing && !view.pause && !view.canPauseConnection &&
                view.connection && view.connection->activeNodeId == 9 && view.selected == 7);
        state.connectionState = ConnectionState::paused;
        state.runtimeGeneration.reset();
        state.activeNodeId.reset();
        state.proxyLeaseState = ProxyLeaseState::none;
        state.pauseId = 13;
        state.resumeAtUtc = 1700000300000;
        RequestResult result{server.submitted, RequestStatus::succeeded,
                             OperationKind::pauseConnection};
        result.eventSequence = ++state.eventSequence;
        server.delayResult = true;
        server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
        server.drain();
        QVERIFY(view.busy && server.pendingReplies.contains(result.requestId.value));
        server.deliverResult(result);
        server.drain();
        QVERIFY(!view.busy && !view.pausing && view.pause && view.pause->pauseId == 13 &&
                view.error.empty() && !view.connection && !view.connectionGeneration &&
                view.selected == 7 && !view.available && view.canToggleConnection &&
                !view.canPauseConnection && !view.canSelectOnline && !view.clearScope);
        QCOMPARE(view.pause->resumeTime,
                 QDateTime::fromMSecsSinceEpoch(1700000300000).toString("HH:mm").toStdString());
        actions.pauseConnection(6);
        actions.select(9);
        actions.toggleConnection();
        actions.testAll();
        QCOMPARE(server.writes, 1);
        state.connectionState = ConnectionState::on;
        state.proxyLeaseState = ProxyLeaseState::held;
        state.pauseId = state.resumeAtUtc = 0;
        state.runtimeGeneration = RuntimeGeneration{7};
        state.activeNodeId = state.selectedNodeId;
        publishConnection(server);
        QVERIFY(view.connection && view.connection->activeNodeId == 7 && view.selected == 7 &&
                view.connectionGeneration == 7 && view.canPauseConnection && !view.pause);
        actions.pauseConnection(6);
        QCOMPARE(server.writes, 1);
    }

    void malformedOrFailedPauseNeverGrantsReconnectOrStartsATimer() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            prepareOnlineSelection(server);
            auto& state = server.snapshot;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            actions.pauseConnection(6);
            RequestResult failure{server.submitted, RequestStatus::failed,
                                  OperationKind::pauseConnection};
            failure.error = PublicError{"RUNTIME.UNCONFIRMED", "pause",         false, "verify",
                                        OperationId{3},        server.submitted};
            state.connectionState = ConnectionState::fault;
            state.proxyLeaseState = ProxyLeaseState::unknown;
            publishConnection(server, failure);
            QVERIFY(!view.busy && !view.pausing && !view.pause && !view.connection &&
                    !view.canToggleConnection);
            QCOMPARE(view.error,
                     english ? "System proxy restoration unconfirmed." : "系统代理恢复未确认");
            state.connectionState = ConnectionState::paused;
            state.runtimeGeneration.reset();
            state.resumeAtUtc = 1700000300000;
            state.pauseId = 14;
            publishConnection(server);
            QVERIFY(!view.pause);
            state.proxyLeaseState = ProxyLeaseState::none;
            publishConnection(server);
            QVERIFY(!view.pause);
            state.activeNodeId.reset();
            state.pauseId = 0;
            publishConnection(server);
            QVERIFY(!view.pause);
            state.pauseId = 14;
            publishConnection(server);
            QVERIFY(view.pause && view.canToggleConnection && !view.canSelectOnline);
            confirmStop(state);
            state.pauseId = state.resumeAtUtc = 0;
            publishConnection(
                server, {},
                PublicError{"RUNTIME.UNAVAILABLE", "resume", true, "retry", OperationId{4}});
            QCOMPARE(view.error, english ? "Could not resume. Try again." : "恢复连接失败，请重试");
            QVERIFY(!view.pause && view.available && view.canToggleConnection &&
                    view.selected == 7);
            QCOMPARE(server.writes, 1);
        }
    }

    void fallbackKeepsTheSelectedIdAndAllowsAnExplicitReturnOnlyWhileDifferent() {
        tests::DesktopProtocolDouble server;
        prepareOnlineRefresh(server);
        auto& state = server.snapshot;
        state.measurementAvailable = true;
        state.fallbackEnabled = true;
        state.fallbackGroupId = GroupId{8};
        state.nodeGroups[1].nodes[0].displayName = "First";
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        actions.select(7);
        actions.testLatency(7);
        actions.testAll();
        QCOMPARE(server.writes, 0);
        int shown = 0;
        actions.requestConnectionDetails([&](auto) { ++shown; });
        const auto old = server.connectionDetailsInput;
        auto late = server.replyConnectionDetails;
        state.activeNodeId = NodeId{21};
        ++state.runtimeRevision.value;
        publishConnection(server);
        late({old.queryId, old.sdkInstanceId,
              ConnectionDetails{NodeId{7}, NodeId{7}, old.runtimeGeneration, RouteMode::profile,
                                6}});
        server.drain();
        QCOMPARE(shown, 0);
        QVERIFY(view.selected == 7 && view.connection && view.connection->active == "First" &&
                view.connection->activeNodeId == 21 && view.canSelectOnline);
        QVERIFY(view.subscriptionRemovals.contains(8));
        const auto scope = view.subscriptionRemovals.at(8);
        QVERIFY(scope.disconnectFirst && !scope.clearsSelection && scope.catalog.active == 21 &&
                scope.catalog.selected == 7);
        actions.requestConnectionDetails([&](ActiveConnectionDetailsView reply) {
            ++shown;
            QVERIFY(reply.activeNodeId == 21 && !reply.previousNodeId);
        });
        server.replyConnectionDetails(
            {server.connectionDetailsInput.queryId, state.sdkInstanceId,
             ConnectionDetails{NodeId{7}, NodeId{21}, RuntimeGeneration{6}, RouteMode::profile, 9,
                               NodeId{9}}});
        server.drain();
        QCOMPARE(shown, 1);
        actions.testAll();
        actions.testLatency(21);
        QCOMPARE(server.writes, 0);
        actions.select(7);
        actions.select(7);
        QCOMPARE(server.writes, 1);
        const SelectNode expected{NodeId{7}, CatalogRevision{5}, RuntimeRevision{5}};
        QCOMPARE(std::get<SelectNode>(server.payload), expected);
        QVERIFY(view.busy && view.selected == 7 && view.connection->activeNodeId == 21);
        RequestResult failed{server.submitted, RequestStatus::failed, OperationKind::selectNode};
        failed.targetNodeId = NodeId{7};
        failed.error = PublicError{"RUNTIME.UNAVAILABLE", "switch",        true, "retry",
                                   OperationId{3},        server.submitted};
        publishConnection(server, failed);
        QVERIFY(!view.error.empty() && view.canSelectOnline && view.selected == 7 &&
                view.connection->activeNodeId == 21);
        actions.select(7);
        state.activeNodeId = NodeId{7};
        ++state.runtimeRevision.value;
        RequestResult restored{server.submitted, RequestStatus::succeeded,
                               OperationKind::selectNode};
        restored.targetNodeId = NodeId{7};
        publishConnection(server, restored);
        QVERIFY(view.error.empty() && view.canSelectOnline && view.selected == 7 &&
                view.connection->activeNodeId == 7);
        actions.select(7);
        actions.deleteSubscription(scope);
        QCOMPARE(server.writes, 2);
    }

    void fallbackPolicyNeedsASelectedNodeAndAConfirmedGroupWithinTheSameRevision() {
        for (bool online : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineRefresh(server);
            auto& state = server.snapshot;
            state.routingProfiles = {{1, "default.conf", 0, 11}};
            state.defaultRoutingProfileId = state.activeRoutingProfileId = 1;
            state.selectedScene = SceneId::home;
            if (!online) {
                confirmStop(state);
                state.selectedNodeId.reset();
            }
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(view.routing.fallback == false && !view.routing.canChangeFallback);
            actions.setFallbackPolicy(true, {}, 5, 4);
            if (online)
                state.onlineProfileActivationAvailable = true;
            else
                state.selectedNodeId = NodeId{7};
            publishConnection(server);
            QVERIFY(view.routing.canChangeFallback && !view.routing.groupsAvailable);
            const auto scenes = view.routing.scenes;
            const auto modes = view.routing.choices;
            actions.setFallbackPolicy(true, 71, 5, 4);
            actions.setFallbackPolicy(true, 8, 4, 4);
            actions.setFallbackPolicy(true, 8, 5, 3);
            actions.setFallbackPolicy(false, 8, 5, 4);
            QCOMPARE(server.writes, 0);
            actions.setFallbackPolicy(true, {}, 5, 4);
            actions.setFallbackPolicy(true, 8, 5, 4);
            QCOMPARE(server.writes, 1);
            const auto& initial = std::get<SetFallbackPolicy>(server.payload);
            QVERIFY(initial.fallbackEnabled && !initial.groupId &&
                    initial.catalogRevision == state.catalogRevision &&
                    initial.runtimeRevision == state.runtimeRevision);
            QVERIFY(view.busy && view.routing.changingFallback && !view.routing.canChangeMode &&
                    !view.routing.canChangeFallback && view.routing.fallback == false);
            auto confirm = [&](bool enable, std::optional<GroupId> group) {
                RequestResult result{server.submitted, RequestStatus::succeeded,
                                     OperationKind::setFallbackPolicy};
                result.targetFallbackEnabled = state.fallbackEnabled = enable;
                result.targetFallbackGroupId = state.fallbackGroupId = group;
                ++state.runtimeRevision.value;
                publishConnection(server, result);
                QVERIFY(!view.busy && view.error.empty() && view.routing.fallback == enable &&
                        view.routing.groupsAvailable == enable && view.selected == 7 &&
                        view.routing.scenes == scenes && view.routing.choices == modes &&
                        view.connection.has_value() == online);
            };
            confirm(true, {});
            actions.setFallbackPolicy(true, {}, 5, 5);
            actions.setFallbackPolicy(true, 1, 5, 5);
            QCOMPARE(server.writes, 2);
            confirm(true, GroupId{1});
            QCOMPARE(*view.routing.fallbackGroupId, 1u);
            actions.setFallbackPolicy(true, 8, 5, 6);
            QCOMPARE(*view.routing.fallbackGroupId, 1u);
            confirm(true, GroupId{8});
            QVERIFY(view.routing.fallbackGroupId == 8);
            state.nodeGroups.pop_back();
            ++state.catalogRevision.value;
            publishConnection(server);
            QVERIFY(!view.routing.groupsAvailable && view.routing.fallbackGroupId == 8 &&
                    view.routing.canChangeFallback);
            actions.setFallbackPolicy(true, {}, 6, 7);
            actions.setFallbackPolicy(false, 8, 6, 7);
            QCOMPARE(server.writes, 3);
            actions.setFallbackPolicy(false, {}, 6, 7);
            QCOMPARE(server.writes, 4);
            confirm(false, {});
            QVERIFY(!view.routing.fallbackGroupId);
        }
    }

    void fallbackPolicyRecoversOnlyTheOriginalRequestAndRejectsMismatchedTargets() {
        tests::DesktopProtocolDouble server;
        prepareOnlineRefresh(server);
        auto& state = server.snapshot;
        state.routingProfiles = {{1, "default.conf", 0, 11}};
        state.defaultRoutingProfileId = state.activeRoutingProfileId = 1;
        state.onlineProfileActivationAvailable = true;
        state.fallbackEnabled = true;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        const auto submit = [&] { actions.setFallbackPolicy(true, 8, 5, 4); };
        submit();
        RequestResult failed{server.submitted, RequestStatus::failed,
                             OperationKind::setFallbackPolicy};
        failed.targetFallbackEnabled = true;
        failed.targetFallbackGroupId = GroupId{8};
        failed.error =
            PublicError{"REQUEST.BUSY", "catalog", true, "retry", OperationId{1}, server.submitted};
        publishConnection(server, failed);
        QVERIFY(!view.busy && !view.error.empty() && view.routing.fallback == true &&
                !view.routing.fallbackGroupId);
        submit();
        RequestResult result{server.submitted, RequestStatus::succeeded,
                             OperationKind::setFallbackPolicy};
        result.targetFallbackEnabled = true;
        result.targetFallbackGroupId = GroupId{1};
        publishConnection(server, result);
        QVERIFY(!view.busy && !view.error.empty() && !view.routing.fallbackGroupId);
        submit();
        result.requestId = server.submitted;
        result.targetFallbackGroupId = state.fallbackGroupId = GroupId{8};
        result.eventSequence = ++state.eventSequence;
        ++state.runtimeRevision.value;
        server.delayResult = true;
        server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
        server.drain();
        QVERIFY(view.busy && view.routing.changingFallback && !view.routing.fallbackGroupId &&
                server.pendingReplies.contains(result.requestId.value));
        server.deliverResult(result);
        server.drain();
        QVERIFY(!view.busy && view.error.empty() && view.routing.fallbackGroupId == 8 &&
                view.connection && view.connection->active == "First");
        QCOMPARE(server.writes, 3);
    }

    void interruptedTargetRequiresAnExplicitFactAndConfirmedRelease() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            prepareOnlineSelection(server);
            auto& state = server.snapshot;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            const PublicError upstream{"RUNTIME.UNAVAILABLE", "upstream", true, "retry",
                                       OperationId{8}};
            publishConnection(server, {}, upstream);
            QVERIFY(view.connection && !view.interruption && view.selected == 7);
            confirmStop(state);
            publishConnection(server, {}, upstream);
            QVERIFY(view.available && !view.connection && !view.interruption);
            state.interruptedNodeId = NodeId{9};
            publishConnection(server);
            QVERIFY(!view.interruption);
            state.interruptedNodeId = state.selectedNodeId;
            state.routeMode = RouteMode::direct;
            publishConnection(server);
            QVERIFY(!view.interruption);
            state.routeMode = RouteMode::profile;
            state.runtimeGeneration = RuntimeGeneration{6};
            publishConnection(server);
            QVERIFY(!view.interruption);
            state.runtimeGeneration.reset();
            state.connectionState = ConnectionState::fault;
            state.proxyLeaseState = ProxyLeaseState::unknown;
            publishConnection(
                server, {},
                PublicError{"RUNTIME.UNCONFIRMED", "upstream", true, "verify", OperationId{9}});
            QVERIFY(!view.interruption && !view.available && !view.canToggleConnection);
            QCOMPARE(view.error,
                     english ? "System proxy restoration unconfirmed." : "系统代理恢复未确认");
            actions.toggleConnection();
            actions.select(9);
            QCOMPARE(server.writes, 0);
        }
    }

    void interruptedRetryAndReselectionUseIndependentCommands() {
        for (bool retry : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineSelection(server);
            auto& state = server.snapshot;
            confirmStop(state);
            state.interruptedNodeId = NodeId{7};
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(view.available && view.canToggleConnection && !view.connection &&
                    view.interruption && view.interruption->instance == state.sdkInstanceId.value &&
                    view.interruption->nodeId == 7 && view.selected == 7 && !server.writes);
            if (retry) {
                actions.toggleConnection();
                const SetConnectionEnabled expected{true, NodeId{7}, state.catalogRevision,
                                                    state.runtimeRevision};
                QCOMPARE(std::get<SetConnectionEnabled>(server.payload), expected);
            } else {
                actions.select(9);
                const SelectNode expected{NodeId{9}, state.catalogRevision, state.runtimeRevision};
                QCOMPARE(std::get<SelectNode>(server.payload), expected);
            }
            actions.toggleConnection();
            actions.select(11);
            QCOMPARE(server.writes, 1);
            QVERIFY(view.busy && !view.connection && view.selected == 7);
            RequestResult result{server.submitted, RequestStatus::succeeded,
                                 retry ? OperationKind::setConnectionEnabled
                                       : OperationKind::selectNode};
            if (retry) {
                state.connectionEnabled = true;
                state.connectionState = ConnectionState::on;
                state.proxyLeaseState = ProxyLeaseState::held;
                state.activeNodeId = state.selectedNodeId;
                state.runtimeGeneration = RuntimeGeneration{10};
            } else {
                state.selectedNodeId = NodeId{9};
                ++state.runtimeRevision.value;
            }
            state.interruptedNodeId.reset();
            result.targetNodeId = state.selectedNodeId;
            publishConnection(server, result);
            QVERIFY(!view.interruption && view.error.empty() && !view.busy);
            QCOMPARE(view.connection.has_value(), retry);
            QVERIFY(view.selected == (retry ? 7 : 9));
            QCOMPARE(server.writes, 1);
        }
    }

    void eachSceneCanUseEveryConcretePolicyWithoutChangingTheOtherScenes() {
        const SceneViewId scenes[]{SceneViewId::Home, SceneViewId::Office,
                                   SceneViewId::PublicNetwork};
        const SceneId ids[]{SceneId::home, SceneId::office, SceneId::publicNetwork};
        const RouteViewMode policies[]{RouteViewMode::Profile, RouteViewMode::Proxy,
                                       RouteViewMode::Direct};
        const RouteMode modes[]{RouteMode::profile, RouteMode::proxy, RouteMode::direct};
        for (bool online : {false, true}) {
            tests::DesktopProtocolDouble server;
            if (online)
                prepareOnlineSelection(server);
            else
                prepareConnection(server);
            auto& state = server.snapshot;
            state.routingProfiles = {{1, "default.conf", 0, 11}};
            state.defaultRoutingProfileId = state.activeRoutingProfileId = 1;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(view.routing.scenes.size() == 3 && actions.selectScene && actions.setSceneMode);
            if (online) {
                actions.selectScene(SceneViewId::Home, 5, 4);
                actions.setSceneMode(SceneViewId::Office, RouteViewMode::Proxy, 5, 4);
                state.onlineProfileActivationAvailable = true;
                publishConnection(server);
            }
            actions.selectScene(static_cast<SceneViewId>(9), 5, 4);
            actions.selectScene(SceneViewId::Home, 4, 4);
            actions.setSceneMode(SceneViewId::Home, RouteViewMode::Proxy, 5, 3);
            actions.setSceneMode(SceneViewId::Home, RouteViewMode::Profile, 5, 4);
            actions.setSceneMode(SceneViewId::Home, static_cast<RouteViewMode>(9), 5, 4);
            QCOMPARE(server.writes, 0);
            for (int i = 0; i < 3; ++i) {
                const auto before = view.routing;
                actions.selectScene(scenes[i], 5, state.runtimeRevision.value);
                QVERIFY(view.busy && view.routing.scenes == before.scenes &&
                        view.routing.choices == before.choices);
                const SetRouteMode expected{RouteMode::scene, state.catalogRevision,
                                            state.runtimeRevision, ids[i]};
                QCOMPARE(std::get<SetRouteMode>(server.payload), expected);
                RequestResult result{server.submitted, RequestStatus::succeeded,
                                     OperationKind::setRouteMode};
                result.targetRouteMode = RouteMode::scene;
                result.targetSceneId = state.selectedScene = ids[i];
                ++state.runtimeRevision.value;
                publishConnection(server, result);
                QVERIFY(!view.busy && view.error.empty() && view.routing.scenes[i].selected);
                const auto writes = server.writes;
                actions.selectScene(scenes[i], 5, state.runtimeRevision.value);
                QCOMPARE(server.writes, writes);
                for (const int policy : {1, 2, 0}) {
                    const auto previous = view.routing;
                    actions.setSceneMode(scenes[i], policies[policy], 5,
                                         state.runtimeRevision.value);
                    QVERIFY(view.busy && view.routing.scenes == previous.scenes &&
                            view.routing.choices == previous.choices);
                    const SetSceneRouteMode set{ids[i], modes[policy], state.catalogRevision,
                                                state.runtimeRevision};
                    QCOMPARE(std::get<SetSceneRouteMode>(server.payload), set);
                    result = {server.submitted, RequestStatus::succeeded,
                              OperationKind::setSceneRouteMode};
                    result.targetSceneId = ids[i];
                    result.targetRouteMode = state.sceneModes[i] = state.routeMode = modes[policy];
                    if (online)
                        state.activeNodeId = policy == 2 ? std::nullopt : state.selectedNodeId;
                    ++state.runtimeRevision.value;
                    publishConnection(server, result);
                    QVERIFY(!view.busy && view.error.empty() && view.routing.scenes[i].selected);
                    QCOMPARE(view.routing.scenes[i].mode, policies[policy]);
                    for (int index = 0; index < 3; ++index) {
                        QVERIFY(!view.routing.choices[index].selected);
                        QCOMPARE(view.routing.choices[index].effective, online && index == policy);
                        if (index != i)
                            QCOMPARE(view.routing.scenes[index], previous.scenes[index]);
                    }
                }
            }
            actions.setRouteMode(RouteViewMode::Profile, 5, state.runtimeRevision.value);
            QVERIFY(view.busy && !std::get<SetRouteMode>(server.payload).sceneId);
            state.selectedScene.reset();
            ++state.runtimeRevision.value;
            RequestResult exit{server.submitted, RequestStatus::succeeded,
                               OperationKind::setRouteMode};
            exit.targetRouteMode = RouteMode::profile;
            publishConnection(server, exit);
            QVERIFY(view.error.empty() && view.routing.choices[0].selected &&
                    !view.routing.scenes[2].selected);
            QCOMPARE(server.writes, 13);
        }
    }

    void sceneMappingWaitsForTheMatchingTargetAndReconciledSnapshot() {
        tests::DesktopProtocolDouble server;
        prepareOnlineSelection(server);
        auto& state = server.snapshot;
        state.routingProfiles = {{1, "default.conf", 0, 11}};
        state.defaultRoutingProfileId = state.activeRoutingProfileId = 1;
        state.onlineProfileActivationAvailable = true;
        state.selectedScene = SceneId::office;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        const auto initial = view.routing.scenes;
        actions.setSceneMode(SceneViewId::Office, RouteViewMode::Proxy, 5, 4);
        RequestResult failed{server.submitted, RequestStatus::failed,
                             OperationKind::setSceneRouteMode};
        failed.targetSceneId = SceneId::office;
        failed.targetRouteMode = RouteMode::proxy;
        failed.error =
            PublicError{"REQUEST.BUSY", "catalog", true, "retry", OperationId{1}, server.submitted};
        publishConnection(server, failed);
        QVERIFY(!view.error.empty() && !view.busy && view.routing.scenes == initial);
        actions.setSceneMode(SceneViewId::Home, RouteViewMode::Direct, 5, 4);
        RequestResult result{server.submitted, RequestStatus::succeeded,
                             OperationKind::setSceneRouteMode};
        result.targetSceneId = SceneId::office;
        result.targetRouteMode = RouteMode::direct;
        publishConnection(server, result);
        QVERIFY(!view.error.empty() && !view.busy && view.routing.scenes == initial);
        actions.setSceneMode(SceneViewId::Home, RouteViewMode::Direct, 5, 4);
        result.requestId = server.submitted;
        result.targetSceneId = SceneId::home;
        result.eventSequence = ++state.eventSequence;
        state.sceneModes[0] = RouteMode::direct;
        ++state.runtimeRevision.value;
        server.delayResult = true;
        server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
        server.drain();
        QVERIFY(view.busy && view.routing.scenes == initial &&
                server.pendingReplies.contains(result.requestId.value));
        server.deliverResult(result);
        server.drain();
        QVERIFY(!view.busy && view.error.empty() && view.routing.scenes[1].selected &&
                view.routing.scenes[0].mode == RouteViewMode::Direct &&
                view.routing.choices[0].effective && view.connection &&
                view.connection->active == "First");
        state.sceneModes[1] = RouteMode::direct;
        publishConnection(server);
        QVERIFY(!view.routingAvailable && !view.routing.canChangeMode);
        actions.selectScene(SceneViewId::Home, 5, 5);
        QCOMPARE(server.writes, 3);
    }

    void subscriptionDeletionUsesTheWholeSourceAndOnlyStopsWhenAffected() {
        enum class Case { Selected, Exit, Other, Direct, Offline, NoSelection };
        for (auto scenario : {Case::Selected, Case::Exit, Case::Other, Case::Direct, Case::Offline,
                              Case::NoSelection}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineRefresh(server);
            auto& state = server.snapshot;
            const bool selected =
                scenario == Case::Selected || scenario == Case::Direct || scenario == Case::Offline;
            const bool online = scenario != Case::Offline && scenario != Case::NoSelection;
            const bool stop = online && (selected || scenario == Case::Exit);
            if (!online)
                confirmStop(state);
            if (selected)
                state.selectedNodeId = NodeId{21};
            if (scenario == Case::Exit)
                state.activeNodeId = NodeId{21};
            if (scenario == Case::Direct) {
                state.routeMode = RouteMode::direct;
                state.activeNodeId.reset();
            }
            if (scenario == Case::NoSelection)
                state.selectedNodeId.reset();
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(view.groups.size() == 2 && !view.subscriptionRemovals.contains(1));
            if (scenario == Case::Other) {
                QVERIFY(!view.subscriptionRemovals.contains(8) && view.connection);
                state.onlineProfileActivationAvailable = true;
                publishConnection(server);
            }
            QVERIFY(view.subscriptionRemovals.contains(8) && view.clearScope);
            const auto scope = view.subscriptionRemovals.at(8);
            QVERIFY(scope.catalog == view.clearScope && scope.subscriptionId == 71 &&
                    scope.groupId == 8 && scope.count == 1 && scope.disconnectFirst == stop &&
                    scope.clearsSelection == selected);
            for (int changed = 0; changed < 6; ++changed) {
                auto stale = scope;
                if (changed == 0)
                    ++stale.subscriptionId;
                if (changed == 1)
                    ++stale.groupId;
                if (changed == 2)
                    ++stale.count;
                if (changed == 3)
                    ++stale.catalog.instance;
                if (changed == 4)
                    stale.disconnectFirst = !stop;
                if (changed == 5)
                    stale.clearsSelection = !selected;
                actions.deleteSubscription(stale);
            }
            QCOMPARE(server.writes, 0);
            actions.deleteSubscription(scope);
            actions.deleteSubscription(scope);
            QCOMPARE(server.writes, 1);
            QVERIFY(view.busy && view.deletingSubscription == 71 && !view.clearingNodes &&
                    view.subscriptionRemovals.empty() && view.nodes.size() == 4);
            if (stop) {
                confirmStop(state);
                publishConnection(server);
                QVERIFY(!view.connection && view.busy && view.groups.size() == 2 &&
                        view.selected == scope.catalog.selected);
            }
            if (selected)
                state.selectedNodeId.reset();
            state.nodeGroups.pop_back();
            ++state.catalogRevision.value;
            RequestResult result{server.submitted, RequestStatus::succeeded,
                                 OperationKind::deleteNodeSubscription};
            result.targetSubscriptionId = SubscriptionId{71};
            publishConnection(server, result);
            QVERIFY(!view.busy && !view.deletingSubscription && view.error.empty());
            QVERIFY(view.groups.size() == 1 && view.nodes.size() == 3);
            QCOMPARE(view.connection.has_value(), online && !stop);
            QVERIFY(view.selected == (selected ? std::nullopt : scope.catalog.selected));
            actions.deleteSubscription(scope);
            QCOMPARE(server.writes, 1);
        }
    }

    void deletingOneSourceDoesNotAcceptAnotherReceiptOrReplayAnUncertainWrite() {
        tests::DesktopProtocolDouble server;
        prepareOnlineRefresh(server);
        auto& state = server.snapshot;
        confirmStop(state);
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        QVERIFY(view.subscriptionRemovals.contains(8));
        actions.deleteSubscription(view.subscriptionRemovals.at(8));
        RequestResult result{server.submitted, RequestStatus::succeeded,
                             OperationKind::deleteNodeSubscription};
        result.targetSubscriptionId = SubscriptionId{72};
        publishConnection(server, result);
        QVERIFY(!view.error.empty() && !view.busy && view.subscriptionRemovals.contains(8));
        actions.deleteSubscription(view.subscriptionRemovals.at(8));
        result.requestId = server.submitted;
        result.status = RequestStatus::failed;
        result.targetSubscriptionId = SubscriptionId{71};
        result.error = PublicError{"RUNTIME.UNCONFIRMED", "catalog",       true, "retry",
                                   OperationId{4},        server.submitted};
        state.catalogAvailable = false;
        state.catalogVerification =
            CatalogVerification{server.submitted, CatalogCommitStatus::checking};
        publishConnection(server, result);
        QVERIFY(view.busy && view.deletingSubscription == 71 && view.subscriptionRemovals.empty());
        state.catalogAvailable = true;
        state.catalogVerification->status = CatalogCommitStatus::committed;
        state.nodeGroups.pop_back();
        ++state.catalogRevision.value;
        publishConnection(server);
        QVERIFY(!view.busy && !view.deletingSubscription && view.groups.size() == 1 &&
                view.error.empty() && view.selected == 7);
        QCOMPARE(server.writes, 2);
    }

    void clearingAllNodesWaitsForAnEmptyCatalogAndKeepsProfilesAndPreferences() {
        for (bool online : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineRefresh(server);
            auto& state = server.snapshot;
            state.activeNodeId = NodeId{21};
            state.fallbackEnabled = true;
            state.fallbackGroupId = GroupId{8};
            state.preferences = DesktopPreferences{1};
            state.routingProfiles = {{1, "default.conf", 0, 12}, {4, "work.conf", 1700000000, 25}};
            state.defaultRoutingProfileId = 4;
            state.activeRoutingProfileId = 1;
            if (!online)
                confirmStop(state);
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](auto next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(view.clearScope && view.nodes.size() == 4 && view.groups.size() == 2);
            QVERIFY(view.preferences && view.profiles.size() == 2);
            const auto preferences = view.preferences;
            const auto profiles = view.profiles;
            const auto scope = *view.clearScope;
            actions.clear(scope);
            QCOMPARE(server.writes, 1);
            const auto& deletion = std::get<ClearAllNodes>(server.payload);
            QVERIFY(!deletion.confirmation.subscriptionId &&
                    deletion.confirmation.activeNodeId == state.activeNodeId &&
                    deletion.confirmation.selectedNodeId == state.selectedNodeId);
            confirmStop(state);
            publishConnection(server);
            QVERIFY(view.clearingNodes && !view.clearScope && view.nodes.size() == 4 &&
                    view.groups.size() == 2 && view.selected == 7);
            ++state.catalogRevision.value;
            ++state.runtimeRevision.value;
            state.nodeGroups.clear();
            state.selectedNodeId.reset();
            state.fallbackEnabled = false;
            state.fallbackGroupId.reset();
            publishConnection(server, RequestResult{server.submitted, RequestStatus::succeeded,
                                                    OperationKind::clearAllNodes});
            QVERIFY(view.error.empty() && !view.busy && view.available && !view.clearingNodes);
            QVERIFY(view.groups.empty() && view.nodes.empty() && !view.selected &&
                    !view.connection && !view.connectionGeneration && !view.clearScope &&
                    view.subscriptionRemovals.empty() && !view.canToggleConnection);
            QVERIFY(view.routing.fallback == false && !view.routing.fallbackGroupId &&
                    !view.routing.canChangeFallback && !view.routing.groupsAvailable);
            QVERIFY(view.preferences == preferences && view.profiles == profiles);
            actions.clear(scope);
            QCOMPARE(server.writes, 1);
        }
    }

    void clearingAllNodesRejectsResidualReferencesAndAnUnchangedCatalog() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            for (int fault = 0; fault != 6; ++fault) {
                tests::DesktopProtocolDouble server;
                prepareConnection(server);
                auto& state = server.snapshot;
                SdkClient client(server, server, server,
                                 [&](auto task) { server.queue.push_back(std::move(task)); });
                CatalogView view;
                client.observeCatalog([&](auto next) { view = std::move(next); });
                client.start([](ConnectionView) {});
                server.drain();
                QVERIFY(view.clearScope);
                client.catalogActions().clear(*view.clearScope);
                state.nodeGroups.clear();
                state.selectedNodeId.reset();
                if (fault != 0)
                    ++state.catalogRevision.value;
                if (fault == 1)
                    state.nodeGroups.push_back({GroupId{8}, "Empty", {}, SubscriptionId{71}});
                if (fault == 2)
                    state.activeNodeId = NodeId{7};
                if (fault == 3)
                    state.runtimeGeneration = RuntimeGeneration{6};
                if (fault == 4)
                    state.connectionEnabled = true;
                if (fault == 5)
                    state.fallbackGroupId = GroupId{8};
                publishConnection(server, RequestResult{server.submitted, RequestStatus::succeeded,
                                                        OperationKind::clearAllNodes});
                QCOMPARE(view.error, english ? "Deletion unconfirmed." : "删除结果未确认");
                QVERIFY(!view.busy && !view.clearingNodes && !view.clearScope);
                QCOMPARE(server.writes, 1);
            }
        }
    }

    void nodeRemovalRetainsTheDirectoryUntilReleaseAndStorageAreConfirmed() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            prepareOnlineSelection(server);
            auto& state = server.snapshot;
            state.activeNodeId = NodeId{9};
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(view.clearScope && view.connection && !view.available);
            const auto original = *view.clearScope;
            const auto nodes = view.nodes;
            QVERIFY(original.generation == 6 && original.selected == 7 && original.active == 9);
            for (int invalid = 0; invalid < 7; ++invalid) {
                auto stale = original;
                if (invalid == 0)
                    ++stale.instance;
                if (invalid == 1)
                    ++stale.catalogRevision;
                if (invalid == 2)
                    ++stale.runtimeRevision;
                if (invalid == 3)
                    stale.generation.reset();
                if (invalid == 4)
                    stale.active = 7;
                if (invalid == 5)
                    stale.selected = 9;
                if (invalid == 6)
                    --stale.count;
                actions.clear(stale);
            }
            QCOMPARE(server.writes, 0);
            actions.clear(original);
            actions.clear(original);
            QCOMPARE(server.writes, 1);
            QVERIFY(!view.clearScope && view.busy && view.clearingNodes && view.nodes == nodes);
            state.proxyLeaseState = ProxyLeaseState::unknown;
            state.connectionState = ConnectionState::fault;
            RequestResult failed{server.submitted, RequestStatus::failed,
                                 OperationKind::clearAllNodes};
            failed.error = PublicError{"RUNTIME.UNCONFIRMED", "stop",          true, "retry",
                                       OperationId{4},        server.submitted};
            publishConnection(server, failed);
            QCOMPARE(view.error,
                     english ? "System proxy restoration unconfirmed." : "系统代理恢复未确认");
            QVERIFY(!view.busy && !view.clearScope && !view.clearingNodes && view.nodes == nodes);
            actions.clear(original);
            QCOMPARE(server.writes, 1);
            confirmStop(state);
            publishConnection(server);
            QVERIFY(view.clearScope && view.available && !view.clearScope->generation &&
                    !view.clearScope->active && view.clearScope->selected == 7);
            actions.clear(original);
            QCOMPARE(server.writes, 1);
            actions.clear(*view.clearScope);
            QCOMPARE(server.writes, 2);
            failed.requestId = server.submitted;
            failed.error = PublicError{"CATALOG.UNAVAILABLE", "catalog",       true, "retry",
                                       OperationId{5},        server.submitted};
            publishConnection(server, failed);
            QCOMPARE(view.error,
                     english ? "Could not delete nodes. Try again." : "删除失败，请重试");
            QVERIFY(view.available && view.clearScope && !view.connection && view.nodes == nodes);
            actions.clear(*view.clearScope);
            state.catalogAvailable = false;
            state.catalogVerification =
                CatalogVerification{server.submitted, CatalogCommitStatus::checking};
            failed.requestId = server.submitted;
            failed.error = PublicError{"RUNTIME.UNCONFIRMED", "catalog",       true, "retry",
                                       OperationId{6},        server.submitted};
            publishConnection(server, failed);
            QVERIFY(view.clearingNodes && !view.clearScope && view.busy && view.nodes == nodes);
            state.catalogAvailable = true;
            state.catalogVerification->status = CatalogCommitStatus::notCommitted;
            publishConnection(server);
            QVERIFY(view.clearScope && !view.clearingNodes && !view.busy && !view.error.empty() &&
                    view.nodes == nodes && !view.connection);
            QCOMPARE(server.writes, 3);
        }
    }

    void predictionUsesTheActiveProfileAndRejectsMismatchedOrLeakingReplies() {
        tests::DesktopProtocolDouble server;
        prepareConnection(server);
        auto& state = server.snapshot;
        state.routingProfiles = {{1, "default.conf", 0, 11}, {7, "work.conf", 1700000000, 39}};
        state.defaultRoutingProfileId = 1;
        state.activeRoutingProfileId = 7;
        state.routeMode = RouteMode::proxy;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        int deliveries = 0;
        std::optional<RoutePredictionView> displayed;
        const auto display = [&](auto value) {
            ++deliveries;
            displayed = std::move(value);
        };
        actions.predictDomainRoute(1, "x.local", display);
        actions.predictDomainRoute(7, std::string(4097, 'a'), display);
        QVERIFY(deliveries == 2 && !displayed && !server.replyPrediction);
        const std::string url = "https://X.local/path?query=private";
        actions.predictDomainRoute(7, url, display);
        const auto first = server.predictionInput;
        QVERIFY(first.validEnvelope() && first.profileId == 7 && first.destination == url &&
                first.catalogRevision == state.catalogRevision &&
                first.runtimeRevision == state.runtimeRevision &&
                first.sdkInstanceId == state.sdkInstanceId);
        const DomainRoutePrediction good{
            7, state.catalogRevision,  state.runtimeRevision, RouteMode::proxy,
            2, PredictedRoute::direct, PredictedRoute::proxy, "x.local"};
        const auto stale = server.replyPrediction;
        actions.cancelDetails();
        stale({first.queryId, state.sdkInstanceId, good});
        server.drain();
        QCOMPARE(deliveries, 2);
        const auto reply = [&](const DomainRoutePrediction& result) {
            const auto count = deliveries;
            actions.predictDomainRoute(7, url, display);
            QVERIFY(server.predictionInput.queryId != first.queryId);
            server.replyPrediction({server.predictionInput.queryId, state.sdkInstanceId, result});
            server.drain();
            QCOMPARE(deliveries, count + 1);
        };
        for (int i = 0; i < 6; ++i) {
            auto bad = good;
            if (i == 0)
                bad.profileId = 1;
            if (i == 1)
                ++bad.runtimeRevision.value;
            if (i == 2)
                ++bad.catalogRevision.value;
            if (i == 3)
                bad.routeMode = RouteMode::profile;
            if (i == 4)
                bad.effective = PredictedRoute::direct;
            if (i == 5)
                bad.host = url;
            reply(bad);
            QVERIFY(!displayed);
        }
        reply(good);
        QVERIFY(displayed && displayed->host == "x.local" && displayed->ruleLine == 2 &&
                displayed->matched == PredictedAction::Direct &&
                displayed->effective == PredictedAction::Proxy &&
                displayed->mode == RouteViewMode::Proxy);
        reply({7, state.catalogRevision, state.runtimeRevision, RouteMode::proxy});
        QVERIFY(displayed && !displayed->ruleLine && displayed->host.empty() &&
                displayed->effective == PredictedAction::Unknown);
        const auto count = deliveries;
        actions.predictDomainRoute(7, url, display);
        ++state.runtimeRevision.value;
        publishConnection(server);
        server.replyPrediction({server.predictionInput.queryId, state.sdkInstanceId, good});
        server.drain();
        QCOMPARE(deliveries, count);
        QVERIFY(!view.busy && view.error.empty() && !server.writes);
    }

    void directKeepsTheEntryAndChangesOnlyTheSelectedTarget() {
        tests::DesktopProtocolDouble server;
        prepareOnlineSelection(server);
        auto& state = server.snapshot;
        state.routingProfiles = {{1, "default.conf", 0, 11}};
        state.defaultRoutingProfileId = state.activeRoutingProfileId = 1;
        state.onlineProfileActivationAvailable = true;
        state.routeMode = RouteMode::proxy;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        actions.setRouteMode(RouteViewMode::Direct, 5, 4);
        QCOMPARE(server.writes, 1);
        QCOMPARE(std::get<SetRouteMode>(server.payload).routeMode, RouteMode::direct);
        QVERIFY(view.connection && view.connection->active == "First" && view.busy);
        RequestResult direct{server.submitted, RequestStatus::succeeded,
                             OperationKind::setRouteMode};
        direct.targetRouteMode = state.routeMode = RouteMode::direct;
        state.activeNodeId.reset();
        ++state.runtimeRevision.value;
        direct.eventSequence = ++state.eventSequence;
        server.delayResult = true;
        server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
        server.drain();
        QVERIFY(view.connection && view.connection->active == "First" && view.busy &&
                view.routing.choices[1].selected &&
                server.pendingReplies.contains(direct.requestId.value));
        server.deliverResult(direct);
        server.drain();
        QVERIFY(view.connection && !view.connection->active && view.canToggleConnection &&
                view.connectionGeneration == 6 && view.selected == 7 && !view.available &&
                view.canSelectOnline && view.error.empty());
        QCOMPARE(view.routing.choices.size(), 3u);
        QVERIFY(view.routing.choices[2].effective && view.routing.choices[2].selected);
        actions.select(9);
        actions.select(9);
        QCOMPARE(server.writes, 2);
        QVERIFY(view.busy && view.selected == 7 && view.connection && !view.connection->active);
        RequestResult selected{server.submitted, RequestStatus::succeeded,
                               OperationKind::selectNode};
        state.selectedNodeId = selected.targetNodeId = NodeId{9};
        ++state.runtimeRevision.value;
        publishConnection(server, selected);
        QVERIFY(view.connection && !view.connection->active && view.selected == 9 &&
                view.canSelectOnline && view.error.empty());
        int shown = 0;
        const auto details = [&](std::optional<NodeId> active) {
            actions.requestConnectionDetails([&](ActiveConnectionDetailsView result) {
                ++shown;
                QVERIFY(!result.active && !result.previousNodeId);
                QCOMPARE(result.route, view.routing.choices[2].name);
            });
            ConnectionDetails reply{NodeId{9},         active, RuntimeGeneration{6},
                                    RouteMode::direct, 12,     NodeId{7}};
            server.replyConnectionDetails(
                {server.connectionDetailsInput.queryId, state.sdkInstanceId, reply});
            server.drain();
        };
        details(std::nullopt);
        QCOMPARE(shown, 1);
        details(NodeId{9});
        QVERIFY(shown == 1 && !view.error.empty());
        actions.setRouteMode(RouteViewMode::Proxy, 5, 6);
        RequestResult failed{server.submitted, RequestStatus::failed, OperationKind::setRouteMode};
        failed.targetRouteMode = RouteMode::proxy;
        failed.error = PublicError{"RUNTIME.UNAVAILABLE", "switch",        true, "retry",
                                   OperationId{1},        server.submitted};
        publishConnection(server, failed);
        QVERIFY(view.connection && !view.connection->active && view.selected == 9 &&
                view.routing.choices[2].effective && view.routing.canChangeMode &&
                !view.error.empty());
        actions.setRouteMode(RouteViewMode::Proxy, 5, 6);
        RequestResult proxy{server.submitted, RequestStatus::succeeded,
                            OperationKind::setRouteMode};
        proxy.targetRouteMode = state.routeMode = RouteMode::proxy;
        state.activeNodeId = NodeId{9};
        ++state.runtimeRevision.value;
        publishConnection(server, proxy);
        QVERIFY(view.connection && view.connection->active == "Exit" && view.selected == 9 &&
                view.routing.choices[1].effective && !view.routing.choices[2].selected &&
                view.error.empty());
        state.routeMode = RouteMode::direct;
        publishConnection(server);
        QVERIFY(!view.connection && !view.canSelectOnline && !view.canToggleConnection);
        state.routeMode = RouteMode::proxy;
        state.activeNodeId.reset();
        publishConnection(server);
        QVERIFY(!view.connection && !view.canSelectOnline && !view.canToggleConnection);
        QCOMPARE(server.writes, 4);
    }

    void routingRequiresTheCurrentVersionsAndAConfirmedModeSnapshot() {
        for (bool online : {false, true}) {
            tests::DesktopProtocolDouble server;
            if (online)
                prepareOnlineSelection(server);
            else
                prepareConnection(server);
            auto& state = server.snapshot;
            state.routingProfiles = {{1, "default.conf", 0, 11}, {7, "work.conf", 1700000000, 39}};
            state.defaultRoutingProfileId = 1;
            state.activeRoutingProfileId = 7;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(view.routingAvailable && !view.routing.showLayout);
            QCOMPARE(view.routing.choices.size(), 3u);
            const auto before = view.routing.choices;
            const auto profiles = view.profiles;
            QVERIFY(before[0].mode == RouteViewMode::Profile && before[0].selected &&
                    before[0].effective == online && before[1].mode == RouteViewMode::Proxy &&
                    !before[1].selected && !before[1].effective &&
                    before[2].mode == RouteViewMode::Direct && !before[2].selected &&
                    !before[2].effective);
            if (online) {
                QVERIFY(!view.routing.canChangeMode);
                actions.setRouteMode(RouteViewMode::Proxy, 5, 4);
                state.onlineProfileActivationAvailable = true;
                publishConnection(server);
            }
            QVERIFY(view.routing.canChangeMode);
            actions.setRouteMode(RouteViewMode::Profile, 5, 4);
            actions.setRouteMode(static_cast<RouteViewMode>(8), 5, 4);
            actions.setRouteMode(RouteViewMode::Proxy, 4, 4);
            actions.setRouteMode(RouteViewMode::Proxy, 5, 3);
            QCOMPARE(server.writes, 0);
            actions.setRouteMode(RouteViewMode::Proxy, 5, 4);
            actions.setRouteMode(RouteViewMode::Proxy, 5, 4);
            QCOMPARE(server.writes, 1);
            const SetRouteMode expected{RouteMode::proxy, state.catalogRevision,
                                        state.runtimeRevision};
            QCOMPARE(std::get<SetRouteMode>(server.payload), expected);
            QVERIFY(view.busy && !view.routing.canChangeMode && view.routing.changingMode &&
                    view.routing.choices == before && !view.canActivateProfile);
            RequestResult failed{server.submitted, RequestStatus::failed,
                                 OperationKind::setRouteMode};
            failed.targetRouteMode = RouteMode::proxy;
            failed.error = PublicError{"REQUEST.BUSY", "catalog",      true,
                                       "retry",        OperationId{1}, server.submitted};
            publishConnection(server, failed);
            QVERIFY(!view.busy && !view.error.empty() && view.routing.canChangeMode &&
                    !view.routing.changingMode && view.routing.choices == before);
            actions.setRouteMode(RouteViewMode::Proxy, 5, 4);
            RequestResult success{server.submitted, RequestStatus::succeeded,
                                  OperationKind::setRouteMode};
            success.targetRouteMode = RouteMode::proxy;
            ++state.runtimeRevision.value;
            state.routeMode = RouteMode::proxy;
            if (online) {
                success.eventSequence = ++state.eventSequence;
                server.delayResult = true;
                server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
                server.drain();
                QVERIFY(view.busy && view.routingAvailable && view.routing.choices == before &&
                        view.connection && view.connection->route == before[0].name &&
                        server.pendingReplies.contains(success.requestId.value));
                server.deliverResult(success);
                server.drain();
            } else {
                publishConnection(server, success);
            }
            QVERIFY(!view.busy && view.error.empty() && view.routing.canChangeMode &&
                    !view.routing.changingMode && view.catalogRevision == 5 &&
                    view.runtimeRevision == 5);
            QCOMPARE(view.routing.choices.size(), 3u);
            QVERIFY(!view.routing.choices[0].selected && !view.routing.choices[0].effective &&
                    view.routing.choices[1].selected &&
                    view.routing.choices[1].effective == online);
            QVERIFY(view.profiles == profiles && view.selected == 7 &&
                    view.connection.has_value() == online);
            if (online)
                QCOMPARE(view.connection->route, view.routing.choices[1].name);
            actions.setRouteMode(RouteViewMode::Profile, 5, 5);
            RequestResult wrongTarget{server.submitted, RequestStatus::succeeded,
                                      OperationKind::setRouteMode};
            wrongTarget.targetRouteMode = RouteMode::proxy;
            publishConnection(server, wrongTarget);
            QVERIFY(!view.busy && !view.error.empty() && view.routing.choices[1].selected);
            QCOMPARE(server.writes, 3);
        }
    }

    void defaultAndRestoreChangeOnlyTheirOwnMarkAndVersion() {
        for (bool online : {false, true}) {
            tests::DesktopProtocolDouble server;
            if (online)
                prepareOnlineSelection(server);
            else
                prepareConnection(server);
            auto& state = server.snapshot;
            state.routingProfiles = {{1, "default.conf", 0, 12}, {7, "work.conf", 1700000000, 39}};
            state.defaultRoutingProfileId = state.activeRoutingProfileId = 1;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            if (online) {
                actions.setDefaultProfile(7, 5, 4);
                state.onlineProfileActivationAvailable = true;
                publishConnection(server);
            }
            actions.restoreDefaultProfile(7, 5, 4);
            actions.restoreDefaultProfile(1, 5, 4);
            actions.setDefaultProfile(1, 5, 4);
            actions.setDefaultProfile(7, 4, 4);
            actions.setDefaultProfile(7, 5, 3);
            QCOMPARE(server.writes, 0);
            const auto before = view.profiles;
            actions.setDefaultProfile(7, 5, 4);
            actions.setDefaultProfile(7, 5, 4);
            QCOMPARE(server.writes, 1);
            QVERIFY(view.busy && view.settingDefaultProfile && !view.activatingProfile &&
                    view.profiles == before);
            const SetDefaultRoutingProfile expected{7, state.catalogRevision,
                                                    state.runtimeRevision};
            QCOMPARE(std::get<SetDefaultRoutingProfile>(server.payload), expected);
            RequestResult set{server.submitted, RequestStatus::succeeded,
                              OperationKind::setDefaultRoutingProfile};
            set.targetProfileId = 7;
            ++state.catalogRevision.value;
            state.defaultRoutingProfileId = 7;
            publishConnection(server, set);
            QVERIFY(!view.busy && view.error.empty() && view.profiles[0].active &&
                    !view.profiles[0].isDefault && view.profiles[1].isDefault &&
                    !view.profiles[1].active && view.catalogRevision == 6 &&
                    view.runtimeRevision == 4);
            actions.restoreDefaultProfile(7, 5, 4);
            actions.restoreDefaultProfile(7, 6, 3);
            actions.setDefaultProfile(7, 6, 4);
            QCOMPARE(server.writes, 1);
            const auto selected = view.profiles;
            for (bool success : {false, true}) {
                actions.restoreDefaultProfile(7, 6, 4);
                const auto change = std::get<ActivateRoutingProfile>(server.payload);
                QVERIFY(change.profileId == 7 && change.requireDefault &&
                        change.catalogRevision == state.catalogRevision &&
                        change.runtimeRevision == state.runtimeRevision);
                QVERIFY(view.activatingProfile && !view.settingDefaultProfile &&
                        view.profiles == selected);
                RequestResult result{server.submitted,
                                     success ? RequestStatus::succeeded : RequestStatus::failed,
                                     OperationKind::activateRoutingProfile};
                result.targetProfileId = 7;
                if (success) {
                    ++state.runtimeRevision.value;
                    state.activeRoutingProfileId = 7;
                } else {
                    result.error = PublicError{"REQUEST.BUSY", "catalog",      true,
                                               "retry",        OperationId{1}, server.submitted};
                }
                publishConnection(server, result);
                if (!success)
                    QVERIFY(!view.error.empty() && view.profiles == selected);
            }
            QVERIFY(!view.busy && view.error.empty() && view.catalogRevision == 6 &&
                    view.runtimeRevision == 5 && view.profiles[1].active &&
                    view.profiles[1].isDefault && !view.profiles[0].active &&
                    !view.profiles[0].isDefault);
            actions.restoreDefaultProfile(7, 6, 5);
            QCOMPARE(server.writes, 3);
        }
    }

    void profileDetailsKeepTheRuleOrderAndRejectExpiredQueries() {
        tests::DesktopProtocolDouble server;
        prepareConnection(server);
        auto& state = server.snapshot;
        state.routingProfiles = {{1, "default.conf", 0, 11}, {7, "work.conf", 1700000000, 39}};
        state.defaultRoutingProfileId = state.activeRoutingProfileId = 1;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        std::vector<std::string> displayed;
        const auto display = [&](auto rules) { displayed = std::move(rules); };
        actions.requestProfileDetails(404, display);
        QVERIFY(!server.replyProfile);
        actions.requestProfileDetails(7, display);
        QVERIFY(server.replyProfile && server.profileInput.validEnvelope());
        QCOMPARE(server.profileInput.catalogRevision, state.catalogRevision);
        QCOMPARE(server.profileInput.profileId, 7u);
        const auto first = server.profileInput;
        const auto late = server.replyProfile;
        const RoutingProfileDetails detail{7,
                                           state.catalogRevision,
                                           "work.conf",
                                           {"DOMAIN,example.invalid,DIRECT", "MATCH,PROXY"}};
        actions.cancelDetails();
        actions.requestProfileDetails(7, display);
        late({first.queryId, first.sdkInstanceId, detail});
        server.drain();
        QVERIFY(displayed.empty() && view.error.empty());
        auto wrong = detail;
        wrong.profileId = 1;
        server.replyProfile({server.profileInput.queryId, state.sdkInstanceId, wrong});
        server.drain();
        QVERIFY(displayed.empty() && !view.error.empty());
        actions.requestProfileDetails(7, display);
        server.replyProfile({server.profileInput.queryId, state.sdkInstanceId, detail});
        server.drain();
        QVERIFY(displayed == detail.rules && view.error.empty() && !server.writes);
    }

    void profileActivationRequiresPermissionAndVerifiedRuntimeProjection() {
        for (bool online : {false, true}) {
            tests::DesktopProtocolDouble server;
            if (online)
                prepareOnlineSelection(server);
            else
                prepareConnection(server);
            auto& state = server.snapshot;
            state.routingProfiles = {{1, "default.conf", 0, 11}, {7, "work.conf", 1700000000, 39}};
            state.defaultRoutingProfileId = state.activeRoutingProfileId = 1;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            if (online) {
                QVERIFY(!view.canActivateProfile);
                actions.activateProfile(7, 5, 4);
                state.onlineProfileActivationAvailable = true;
                publishConnection(server);
            }
            QVERIFY(view.canActivateProfile);
            actions.activateProfile(404, 5, 4);
            actions.activateProfile(7, 4, 4);
            actions.activateProfile(7, 5, 3);
            actions.activateProfile(1, 5, 4);
            QCOMPARE(server.writes, 0);
            const auto before = view.profiles;
            actions.activateProfile(7, 5, 4);
            actions.activateProfile(7, 5, 4);
            QCOMPARE(server.writes, 1);
            QVERIFY(view.busy && view.activatingProfile && !view.canActivateProfile &&
                    view.profiles == before);
            const ActivateRoutingProfile expected{7, state.catalogRevision, state.runtimeRevision};
            QCOMPARE(std::get<ActivateRoutingProfile>(server.payload), expected);
            RequestResult failed{server.submitted, RequestStatus::failed,
                                 OperationKind::activateRoutingProfile};
            failed.targetProfileId = 7;
            failed.error = PublicError{"REQUEST.BUSY", "catalog",      true,
                                       "retry",        OperationId{1}, server.submitted};
            publishConnection(server, failed);
            QVERIFY(!view.busy && !view.error.empty() && view.profiles == before);
            actions.activateProfile(7, 5, 4);
            RequestResult success{server.submitted, RequestStatus::succeeded,
                                  OperationKind::activateRoutingProfile};
            success.targetProfileId = 7;
            ++state.runtimeRevision.value;
            state.activeRoutingProfileId = 7;
            if (online) {
                success.eventSequence = ++state.eventSequence;
                server.delayResult = true;
                server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
                server.drain();
                QVERIFY(view.busy && view.profiles == before &&
                        server.pendingReplies.contains(success.requestId.value));
                server.deliverResult(success);
                server.drain();
            } else {
                publishConnection(server, success);
            }
            QVERIFY(!view.busy && view.error.empty() && view.canActivateProfile &&
                    !view.activatingProfile && view.catalogRevision == 5 &&
                    view.runtimeRevision == 5);
            QVERIFY(view.profiles[0].isDefault && !view.profiles[0].active &&
                    !view.profiles[1].isDefault && view.profiles[1].active);
            QVERIFY(view.selected == 7 && view.connection.has_value() == online);
            QCOMPARE(server.writes, 2);
        }
    }

    void replacementRequiresAFailedSourceAndItsOwnPreviewPurpose() {
        for (bool online : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineRefresh(server);
            auto& state = server.snapshot;
            if (!online)
                confirmStop(state);
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            int ready = 0, bad = 0;
            const auto prepare = [&](std::uint64_t source) {
                actions.prepareSubscriptionReplacement(
                    source, "https://source.invalid/new",
                    [&](auto preview) { preview ? ++ready : ++bad; });
            };
            prepare(1);
            prepare(71);
            QVERIFY(!server.preview && !view.groups.back().replaceSource && bad == 2);
            state.nodeGroups.back().lastRefresh = SubscriptionRefreshResult{
                SubscriptionId{71}, RefreshStatus::failed,
                online ? RecoveryAction::replaceSource : RecoveryAction::retry};
            publishConnection(server);
            QVERIFY(view.groups.back().replaceSource);
            const auto answer = [&](PreviewToken token) {
                ImportPreview preview{};
                preview.subscription = SubscriptionPreview{token, "Pacific", 1};
                server.preview({server.input.queryId, state.sdkInstanceId, preview});
                server.drain();
            };
            const auto ordinary = PreviewToken{(6ull << 61) | 1};
            const auto replacement = PreviewToken{(7ull << 61) | 2};
            prepare(71);
            QVERIFY(view.busy && server.preview && server.input.source);
            const auto& input = std::get<SubscriptionReplacement>(*server.input.source);
            QCOMPARE(input.subscriptionId, SubscriptionId{71});
            QCOMPARE(input.url, "https://source.invalid/new");
            answer(ordinary);
            QVERIFY(!view.busy && bad == 3 && ready == 0);
            QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token, ordinary);
            prepare(71);
            answer(replacement);
            QCOMPARE(ready, 1);
            actions.resolveSubscription(true);
            actions.confirm();
            QCOMPARE(server.writes, 1);
            actions.resolveSubscriptionReplacement(false);
            actions.resolveSubscriptionReplacement(true);
            QCOMPARE(server.writes, 2);
            QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token, replacement);
            prepare(71);
            answer(PreviewToken{replacement.value + 1});
            if (online)
                state.runtimeGeneration = RuntimeGeneration{8};
            else
                ++state.runtimeRevision.value;
            publishConnection(server);
            actions.resolveSubscriptionReplacement(true);
            QCOMPARE(server.writes, 3);
            QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token.value,
                     replacement.value + 1);
            const auto time = view.groups.back().updatedAt;
            for (bool success : {false, true}) {
                prepare(71);
                const auto token = PreviewToken{replacement.value + (success ? 3 : 2)};
                answer(token);
                actions.resolveSubscriptionReplacement(true);
                actions.resolveSubscriptionReplacement(true);
                QCOMPARE(server.writes, success ? 5 : 4);
                const auto command = std::get<ReplaceNodeSubscriptionSource>(server.payload);
                QVERIFY(command.subscriptionId == SubscriptionId{71} &&
                        command.previewToken == token &&
                        command.catalogRevision == state.catalogRevision &&
                        command.runtimeRevision == state.runtimeRevision);
                QVERIFY(view.busy && view.groups.back().refresh == GroupRefresh::Retrying);
                RequestResult result{server.submitted,
                                     success ? RequestStatus::succeeded : RequestStatus::failed,
                                     OperationKind::replaceNodeSubscriptionSource};
                result.targetSubscriptionId = SubscriptionId{71};
                if (success) {
                    ++state.catalogRevision.value;
                    state.nodeGroups.back().updatedAtUtc += 100;
                    state.nodeGroups.back().lastRefresh.reset();
                } else {
                    result.error = PublicError{"PREVIEW.EXPIRED", "catalog",      false,
                                               "retry",           OperationId{1}, server.submitted};
                }
                publishConnection(server, result);
                QVERIFY(!view.busy && view.error.empty() && view.selected == 7);
                QCOMPARE(view.groups.back().replaceSource, !success);
                QCOMPARE(view.groups.back().updatedAt != time, success);
                QVERIFY(view.groups.back().refresh ==
                        (success ? GroupRefresh::Idle : GroupRefresh::Failed));
                actions.resolveSubscriptionReplacement(true);
                QCOMPARE(server.writes, success ? 5 : 4);
            }
        }
    }

    void replacementSurvivesSameGenerationEventsAndKeepsANewerFailure() {
        tests::DesktopProtocolDouble server;
        prepareOnlineRefresh(server);
        auto& state = server.snapshot;
        auto& group = state.nodeGroups.back();
        const SubscriptionRefreshResult failure{SubscriptionId{71}, RefreshStatus::failed,
                                                RecoveryAction::retry};
        group.lastRefresh = failure;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        bool ready = false;
        actions.prepareSubscriptionReplacement(71, "https://source.invalid/new",
                                               [&](auto preview) { ready = preview.has_value(); });
        QVERIFY(server.preview);
        DesktopEvent event{state.sdkInstanceId, ++state.eventSequence, RuntimeStateReconciled{}};
        event.catalogRevision = state.catalogRevision;
        event.runtimeRevision = state.runtimeRevision;
        event.runtimeGeneration = state.runtimeGeneration;
        event.connectionState = state.connectionState;
        event.proxyLeaseState = state.proxyLeaseState;
        server.publish(std::move(event));
        server.drain();
        ImportPreview preview{};
        preview.subscription = SubscriptionPreview{PreviewToken{(7ull << 61) | 1}, "Pacific", 1};
        server.preview({server.input.queryId, state.sdkInstanceId, preview});
        server.drain();
        QVERIFY(ready && !server.writes);
        actions.resolveSubscriptionReplacement(true);
        RequestResult success{server.submitted, RequestStatus::succeeded,
                              OperationKind::replaceNodeSubscriptionSource};
        success.targetSubscriptionId = SubscriptionId{71};
        success.eventSequence = ++state.eventSequence;
        ++state.catalogRevision.value;
        group.updatedAtUtc += 60;
        group.lastRefresh.reset();
        server.delayResult = true;
        server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
        server.drain();
        QVERIFY(view.busy && server.pendingReplies.contains(success.requestId.value));
        const auto confirmed = view.groups.back().updatedAt;
        group.lastRefresh = failure;
        publishConnection(server);
        server.deliverResult(success);
        server.drain();
        QVERIFY(!view.busy && view.error.empty() && view.canRefreshSubscription);
        QVERIFY(view.groups.back().refresh == GroupRefresh::Failed &&
                view.groups.back().replaceSource);
        QCOMPARE(view.groups.back().updatedAt, confirmed);
        QCOMPARE(server.writes, 1);
    }

    void refreshAllFreezesSourcesAndPreservesEachResultThroughCancellationAndExpiry() {
        for (bool expire : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineRefresh(server);
            auto& state = server.snapshot;
            state.nodeGroups.push_back({GroupId{9},
                                        "East",
                                        {{NodeId{22}, "B", "HTTP"}},
                                        SubscriptionId{72},
                                        {},
                                        1700000100});
            state.nodeGroups.push_back({GroupId{10},
                                        "West",
                                        {{NodeId{23}, "C", "HTTP"}},
                                        SubscriptionId{73},
                                        {},
                                        1700000200});
            CatalogView view;
            {
                SdkClient client(server, server, server,
                                 [&](auto task) { server.queue.push_back(std::move(task)); });
                client.observeCatalog([&](CatalogView next) { view = std::move(next); });
                client.start([](ConnectionView) {});
                server.drain();
                const auto actions = client.catalogActions();
                const auto prior = view.groups;
                actions.refreshAll();
                actions.refreshAll();
                actions.refreshSubscription(72);
                actions.cancelRefreshAll();
                QCOMPARE(server.writes, 1);
                const auto original = server.submitted;
                const auto batch = std::get<RefreshAllNodeSubscriptions>(server.payload);
                QVERIFY(batch.batchId.valid() && batch.catalogRevision == state.catalogRevision &&
                        batch.runtimeRevision == state.runtimeRevision);
                QVERIFY(view.busy && view.canToggleConnection && !view.canRefreshSubscription &&
                        view.refreshBatch == RefreshBatchState::Waiting &&
                        view.groups[0] == prior[0]);
                QVERIFY(view.groups[1].refresh == GroupRefresh::Pending &&
                        view.groups[3].refresh == GroupRefresh::Pending);
                server.receipt({state.sdkInstanceId, original});
                server.drain();
                QVERIFY(view.refreshBatch == RefreshBatchState::Cancellable);
                const auto source = [&](int index, RefreshStatus status, RecoveryAction recovery) {
                    auto& group = state.nodeGroups[index];
                    group.lastRefresh =
                        SubscriptionRefreshResult{*group.subscriptionId, status, recovery};
                    publishConnection(
                        server, {}, {},
                        SubscriptionRefreshFact{original, batch.batchId, *group.lastRefresh});
                };
                ++state.catalogRevision.value;
                state.nodeGroups[1].updatedAtUtc += 60;
                source(1, RefreshStatus::succeeded, RecoveryAction::none);
                QVERIFY(view.groups[1].updatedAt != prior[1].updatedAt &&
                        view.groups[1].refresh == GroupRefresh::Idle);
                source(2, RefreshStatus::failed, RecoveryAction::retry);
                QVERIFY(view.groups[2].updatedAt == prior[2].updatedAt &&
                        view.groups[2].refresh == GroupRefresh::Failed &&
                        view.groups[3].refresh == GroupRefresh::Pending);
                actions.cancelRefreshAll();
                actions.cancelRefreshAll();
                actions.refreshSubscription(72);
                QCOMPARE(server.writes, 2);
                QCOMPARE(std::get<CancelRequest>(server.payload).targetRequestId, original);
                const auto cancel = server.submitted;
                server.receipt({state.sdkInstanceId, cancel});
                server.drain();
                source(3, RefreshStatus::skipped, RecoveryAction::none);
                QVERIFY(view.refreshBatch == RefreshBatchState::Cancelling &&
                        view.groups[3].refresh == GroupRefresh::Skipped &&
                        view.groups[3].updatedAt == prior[3].updatedAt);
                RequestResult summary{original, RequestStatus::failed,
                                      OperationKind::refreshAllNodeSubscriptions};
                summary.batchId = batch.batchId;
                summary.error = PublicError{"SERVICE.UNAVAILABLE", "catalog", false, "reload",
                                            OperationId{5},        original};
                for (int index : {1, 2, 3})
                    summary.refreshResults.push_back(*state.nodeGroups[index].lastRefresh);
                QVERIFY(summary.validTerminal());
                if (expire) {
                    server.resultStatus = RequestStatus::expired;
                    server.publish({state.sdkInstanceId, ++state.eventSequence, ResyncRequired{}});
                    server.drain();
                    QCOMPARE(server.resultQueries, 2);
                } else {
                    publishConnection(server, summary);
                    QVERIFY(view.busy && !view.canRefreshSubscription);
                    publishConnection(server, RequestResult{cancel, RequestStatus::succeeded,
                                                            OperationKind::cancelRequest});
                }
                QVERIFY(!view.busy && view.error.empty() && view.canRefreshSubscription &&
                        view.refreshBatch == RefreshBatchState::Idle);
                QVERIFY(view.groups[2].refresh == GroupRefresh::Failed &&
                        view.groups[0] == prior[0]);
                QCOMPARE(server.writes, 2);
            }
            SdkClient reopened(server, server, server,
                               [&](auto task) { server.queue.push_back(std::move(task)); });
            reopened.observeCatalog([&](CatalogView next) { view = std::move(next); });
            reopened.start([](ConnectionView) {});
            server.drain();
            QVERIFY(view.groups[1].refresh == GroupRefresh::Idle &&
                    view.groups[2].refresh == GroupRefresh::Failed &&
                    view.groups[3].refresh == GroupRefresh::Skipped);
            reopened.catalogActions().refreshSubscription(72);
            QCOMPARE(std::get<RefreshNodeSubscription>(server.payload).subscriptionId,
                     SubscriptionId{72});
            QVERIFY(view.groups[2].refresh == GroupRefresh::Retrying);
            QCOMPARE(server.writes, 3);
        }
    }

    void restoredBatchUsesOnlyItsVerifiedRequestForCancellationAndStop() {
        tests::DesktopProtocolDouble server;
        prepareOnlineRefresh(server);
        auto& state = server.snapshot;
        const auto original = RequestId{67890};
        state.pendingRequestIds = {original};
        state.nodeGroups[1].lastRefresh = SubscriptionRefreshResult{
            SubscriptionId{71}, RefreshStatus::failed, RecoveryAction::retry};
        server.delayResult = true;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        actions.cancelRefreshAll();
        QCOMPARE(server.writes, 0);
        RequestResult pending{original, RequestStatus::pending,
                              OperationKind::refreshAllNodeSubscriptions, true};
        pending.batchId = BatchId{81};
        server.pendingReplies.at(original.value)(pending);
        server.drain();
        QVERIFY(view.busy && view.canToggleConnection &&
                view.refreshBatch == RefreshBatchState::Cancellable &&
                view.groups[1].refresh == GroupRefresh::Failed);
        actions.cancelRefreshAll();
        QCOMPARE(std::get<CancelRequest>(server.payload).targetRequestId, original);
        actions.toggleConnection();
        actions.toggleConnection();
        QCOMPARE(server.writes, 2);
        QVERIFY(!std::get<SetConnectionEnabled>(server.payload).enabled);
        confirmStop(state);
        publishConnection(server, RequestResult{server.submitted, RequestStatus::succeeded,
                                                OperationKind::setConnectionEnabled});
        QVERIFY(!view.connection && !view.canToggleConnection && view.busy &&
                view.refreshBatch == RefreshBatchState::Cancelling);
    }

    void priorityStopAndRefreshKeepSeparateResultsInEitherOrder() {
        for (bool stopFirst : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineRefresh(server);
            auto& state = server.snapshot;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            ConnectionView runtime;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([&](ConnectionView next) { runtime = next; });
            server.drain();
            const auto actions = client.catalogActions();
            const auto prior = view.groups.back().updatedAt;
            actions.refreshSubscription(71);
            const auto refresh = server.submitted;
            const auto refreshReceipt = server.receipt;
            QVERIFY(view.busy && view.canToggleConnection && !view.canSelectOnline &&
                    !view.canRefreshSubscription && !view.canAppendSubscriptionOnline);
            actions.toggleConnection();
            const auto stop = server.submitted;
            QVERIFY(stop != refresh &&
                    std::get<SetConnectionEnabled>(server.payload) == SetConnectionEnabled{false});
            actions.toggleConnection();
            QVERIFY(!client.requestDisconnect());
            actions.select(9);
            QCOMPARE(server.writes, 2);
            server.receipt({state.sdkInstanceId, stop});
            refreshReceipt({state.sdkInstanceId, refresh});
            server.drain();
            QVERIFY(runtime.stop == StopState::Waiting && view.disconnecting && view.connection &&
                    !view.canToggleConnection &&
                    view.groups.back().refresh == GroupRefresh::Updating);
            const auto finishStop = [&] {
                confirmStop(state);
                publishConnection(server, RequestResult{stop, RequestStatus::succeeded,
                                                        OperationKind::setConnectionEnabled});
            };
            if (stopFirst) {
                finishStop();
                QVERIFY(view.busy && !view.connection && !view.disconnecting &&
                        !view.canToggleConnection &&
                        view.groups.back().refresh == GroupRefresh::Updating);
                actions.toggleConnection();
                actions.select(9);
            }
            RequestResult result{refresh, RequestStatus::succeeded,
                                 OperationKind::refreshNodeSubscription};
            result.targetSubscriptionId = SubscriptionId{71};
            result.refreshResults = {{SubscriptionId{71}, RefreshStatus::succeeded}};
            state.nodeGroups.back().lastRefresh = result.refreshResults.front();
            state.nodeGroups.back().updatedAtUtc += 60;
            ++state.catalogRevision.value;
            publishConnection(server, result);
            if (!stopFirst) {
                QVERIFY(view.busy && view.disconnecting && view.connection &&
                        !view.canToggleConnection && !view.canSelectOnline &&
                        !view.canAppendSubscriptionOnline && !view.canRefreshSubscription);
                actions.toggleConnection();
                actions.refreshSubscription(71);
                finishStop();
            }
            QVERIFY(view.groups.back().refresh == GroupRefresh::Idle &&
                    view.groups.back().updatedAt != prior);
            QVERIFY(runtime.stop == StopState::Succeeded && runtime.confirmedOff &&
                    !view.disconnecting && !view.connection && !view.busy && view.error.empty());
            QVERIFY(view.selected == 7 && view.available && view.canToggleConnection);
            QCOMPARE(server.writes, 2);
        }
    }

    void missingStopAndRefreshEventsAreQueriedByTheirOriginalIds() {
        for (bool close : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineRefresh(server);
            auto& state = server.snapshot;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            ConnectionView runtime;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([&](ConnectionView next) { runtime = next; });
            server.drain();
            const auto actions = client.catalogActions();
            actions.refreshSubscription(71);
            const auto refresh = server.submitted;
            actions.toggleConnection();
            const auto stop = server.submitted;
            if (close) {
                client.beginShutdown();
                client.retryShutdown();
                actions.toggleConnection();
            }
            QCOMPARE(server.writes, 2);
            confirmStop(state);
            RequestResult stopped{stop, RequestStatus::succeeded,
                                  OperationKind::setConnectionEnabled};
            stopped.eventSequence = ++state.eventSequence;
            RequestResult cancelled{refresh, RequestStatus::cancelled,
                                    OperationKind::refreshNodeSubscription};
            cancelled.targetSubscriptionId = SubscriptionId{71};
            cancelled.refreshResults = {{SubscriptionId{71}, RefreshStatus::cancelled}};
            cancelled.eventSequence = ++state.eventSequence;
            state.nodeGroups.back().lastRefresh = cancelled.refreshResults.front();
            server.delayResult = true;
            server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
            server.drain();
            QCOMPARE(server.resultQueries, 2);
            QVERIFY(server.pendingReplies.contains(stop.value) &&
                    server.pendingReplies.contains(refresh.value));
            server.pendingReplies.at(refresh.value)(cancelled);
            server.drain();
            QVERIFY(view.busy && !view.canToggleConnection && !view.canRefreshSubscription &&
                    runtime.stop == StopState::Waiting);
            server.pendingReplies.at(stop.value)(stopped);
            server.drain();
            QVERIFY(!view.connection && !view.disconnecting && view.error.empty());
            QVERIFY(runtime.confirmedOff && runtime.stop == StopState::Succeeded);
            QVERIFY(view.groups.back().refresh == GroupRefresh::Cancelled);
            QCOMPARE(view.busy, close);
            QCOMPARE(view.canToggleConnection, !close);
            QCOMPARE(server.writes, 2);
        }
    }

    void priorityStopCanRetryDuringVerificationWithoutLosingTheGroup() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            prepareOnlineRefresh(server);
            auto& state = server.snapshot;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            const auto prior = view.groups.back().updatedAt;
            actions.refreshSubscription(71);
            const auto refresh = server.submitted;
            state.catalogAvailable = false;
            state.catalogVerification = CatalogVerification{refresh, CatalogCommitStatus::checking};
            RequestResult unknown{refresh, RequestStatus::failed,
                                  OperationKind::refreshNodeSubscription};
            unknown.targetSubscriptionId = SubscriptionId{71};
            unknown.refreshResults = {
                {SubscriptionId{71}, RefreshStatus::checking, RecoveryAction::verify}};
            unknown.error = PublicError{"RUNTIME.UNCONFIRMED", "catalog", false, "reload",
                                        OperationId{5},        refresh};
            state.nodeGroups.back().lastRefresh = unknown.refreshResults.front();
            publishConnection(server, unknown);
            QVERIFY(view.connection && view.busy && view.canToggleConnection && !view.available &&
                    !view.canSelectOnline && view.groups.back().refresh == GroupRefresh::Checking);
            actions.toggleConnection();
            const auto rejected = server.submitted;
            server.receipt(
                {state.sdkInstanceId, rejected,
                 PublicError{"REQUEST.BUSY", "stop", true, "retry", OperationId{6}, rejected}});
            server.drain();
            QVERIFY(view.connection && !view.disconnecting && view.canToggleConnection &&
                    view.busy);
            QCOMPARE(view.error, english ? "Disconnect failed. Try again." : "断开失败，请重试");
            actions.toggleConnection();
            const auto stop = server.submitted;
            QVERIFY(stop != rejected && view.disconnecting && view.error.empty());
            confirmStop(state);
            publishConnection(server, RequestResult{stop, RequestStatus::succeeded,
                                                    OperationKind::setConnectionEnabled});
            QVERIFY(!view.connection && !view.disconnecting && !view.canToggleConnection &&
                    view.busy && view.groups.back().refresh == GroupRefresh::Checking);
            state.catalogVerification->status = CatalogCommitStatus::notCommitted;
            state.catalogAvailable = true;
            state.nodeGroups.back().lastRefresh = SubscriptionRefreshResult{
                SubscriptionId{71}, RefreshStatus::failed, RecoveryAction::retry};
            publishConnection(server);
            QVERIFY(!view.connection && !view.busy && view.available && view.error.empty());
            QVERIFY(view.groups.back().refresh == GroupRefresh::Failed &&
                    view.groups.back().updatedAt == prior && view.canRefreshSubscription);
            QCOMPARE(server.writes, 3);
        }
    }

    void singleRefreshIsGrantedSeparatelyAndCanRetryOnlyTheOriginalSource() {
        for (bool online : {false, true}) {
            tests::DesktopProtocolDouble server;
            if (online)
                prepareOnlineSelection(server);
            else
                prepareConnection(server);
            auto& state = server.snapshot;
            state.nodeGroups.push_back({GroupId{8},
                                        "Pacific",
                                        {{NodeId{21}, "Old", "HTTP", true}},
                                        SubscriptionId{71},
                                        {},
                                        1700000000});
            state.nodeGroups.push_back({GroupId{9},
                                        "East",
                                        {{NodeId{22}, "Other", "HTTP"}},
                                        SubscriptionId{72},
                                        {},
                                        1700000200});
            if (online) {
                state.fallbackEnabled = true;
                state.fallbackGroupId = GroupId{9};
                state.activeNodeId = NodeId{22};
            }
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(actions.refreshSubscription && actions.refreshAll && actions.cancelRefreshAll);
            QVERIFY(!view.canRefreshSubscription);
            actions.refreshSubscription(71);
            state.subscriptionRefreshAvailable = true;
            publishConnection(server);
            if (online) {
                QVERIFY(!view.canRefreshSubscription);
                actions.refreshSubscription(71);
                state.onlineSubscriptionAvailable = true;
                publishConnection(server);
            }
            QVERIFY(view.canRefreshSubscription && view.groups.size() == 3);
            actions.refreshSubscription(0);
            actions.refreshSubscription(1);
            actions.refreshSubscription(8);
            QCOMPARE(server.writes, 0);
            const auto time = view.groups[1].updatedAt;
            const auto other = view.groups[2];
            const auto nodes = view.nodes;
            actions.refreshSubscription(71);
            actions.refreshSubscription(72);
            QCOMPARE(server.writes, 1);
            const auto command = std::get<RefreshNodeSubscription>(server.payload);
            QCOMPARE(command.subscriptionId, SubscriptionId{71});
            QCOMPARE(command.catalogRevision, state.catalogRevision);
            QCOMPARE(command.runtimeRevision, state.runtimeRevision);
            server.receipt({state.sdkInstanceId, server.submitted});
            server.drain();
            QVERIFY(view.busy && !view.canRefreshSubscription && view.error.empty());
            QVERIFY(view.groups[1].refresh == GroupRefresh::Updating &&
                    view.groups[1].updatedAt == time && view.groups[2] == other);
            RequestResult failure{server.submitted, RequestStatus::failed,
                                  OperationKind::refreshNodeSubscription};
            failure.error = PublicError{"SERVICE.UNAVAILABLE", "catalog",       true, "retry",
                                        OperationId{5},        server.submitted};
            failure.targetSubscriptionId = SubscriptionId{71};
            failure.refreshResults = {
                {SubscriptionId{71}, RefreshStatus::failed, RecoveryAction::retry}};
            state.nodeGroups[1].lastRefresh = failure.refreshResults.front();
            publishConnection(server, failure);
            QVERIFY(view.error.empty() && !view.busy && view.canRefreshSubscription);
            QVERIFY(view.groups[1].refresh == GroupRefresh::Failed &&
                    view.groups[1].updatedAt == time && view.groups[2] == other);
            QVERIFY(view.nodes == nodes && view.selected == 7);
            if (online)
                QVERIFY(view.connection && view.connection->activeNodeId == 22);
            actions.refreshSubscription(71);
            QCOMPARE(server.writes, 2);
            QVERIFY(server.submitted != failure.requestId);
            QVERIFY(view.groups[1].refresh == GroupRefresh::Retrying);
            // 丢弃重试成功的最后一条事件，只从本实例补同步一次。
            RequestResult success{server.submitted, RequestStatus::succeeded,
                                  OperationKind::refreshNodeSubscription};
            success.targetSubscriptionId = SubscriptionId{71};
            success.refreshResults = {{SubscriptionId{71}, RefreshStatus::succeeded}};
            success.eventSequence = ++state.eventSequence;
            state.nodeGroups[1].lastRefresh = success.refreshResults.front();
            state.nodeGroups[1].updatedAtUtc += 60;
            state.nodeGroups[1].nodes[0].displayName = "New";
            ++state.catalogRevision.value;
            if (online)
                state.recentRequestResults = {success};
            server.delayResult = true;
            server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
            server.drain();
            QCOMPARE(server.resultQueries, online ? 0 : 1);
            if (!online) {
                QVERIFY(view.busy && server.pendingReplies.contains(success.requestId.value));
                server.deliverResult(success);
                server.drain();
            }
            QVERIFY(view.error.empty() && !view.busy && view.canRefreshSubscription);
            QVERIFY(view.groups[1].refresh == GroupRefresh::Idle &&
                    view.groups[1].updatedAt != time && view.groups[2] == other);
            const auto fresh = std::ranges::find(view.nodes, 21u, &NodeView::id);
            QVERIFY(fresh != view.nodes.end() && fresh->name == "New" && fresh->favorite);
            QVERIFY(view.selected == 7 && view.connection.has_value() == online);
            if (online)
                QVERIFY(view.connection->activeNodeId == 22 && view.connection->active == "Other");
            QCOMPARE(server.writes, 2);
        }
    }

    void lateRefreshReplyCannotUndoANewerSourceFailure() {
        tests::DesktopProtocolDouble server;
        prepareConnection(server);
        auto& state = server.snapshot;
        state.subscriptionRefreshAvailable = true;
        state.nodeGroups.push_back({GroupId{8},
                                    "Pacific",
                                    {{NodeId{21}, "Old", "HTTP"}},
                                    SubscriptionId{71},
                                    {},
                                    1700000000});
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        client.catalogActions().refreshSubscription(71);
        RequestResult success{server.submitted, RequestStatus::succeeded,
                              OperationKind::refreshNodeSubscription};
        success.targetSubscriptionId = SubscriptionId{71};
        success.refreshResults = {{SubscriptionId{71}, RefreshStatus::succeeded}};
        success.eventSequence = ++state.eventSequence;
        ++state.catalogRevision.value;
        state.nodeGroups.back().updatedAtUtc += 60;
        state.nodeGroups.back().lastRefresh = success.refreshResults.front();
        server.delayResult = true;
        server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
        server.drain();
        QVERIFY(view.busy && server.pendingReplies.contains(success.requestId.value));
        const auto confirmed = view.groups.back().updatedAt;
        // 查询发出后，另一个请求在同一目录版本上失败。旧成功只能结清本窗口的等待。
        state.nodeGroups.back().lastRefresh = SubscriptionRefreshResult{
            SubscriptionId{71}, RefreshStatus::failed, RecoveryAction::retry};
        publishConnection(server);
        server.deliverResult(success);
        server.drain();
        QVERIFY(!view.busy && view.error.empty() && view.canRefreshSubscription);
        QVERIFY(view.groups.back().refresh == GroupRefresh::Failed);
        QCOMPARE(view.groups.back().updatedAt, confirmed);
        QCOMPARE(server.writes, 1);
    }

    void refreshVerificationKeepsItsSourceAcrossWindowRecreation() {
        for (bool committed : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareConnection(server);
            auto& state = server.snapshot;
            state.subscriptionRefreshAvailable = true;
            state.nodeGroups.push_back({GroupId{8},
                                        "Pacific",
                                        {{NodeId{21}, "Old", "HTTP"}},
                                        SubscriptionId{71},
                                        {},
                                        1700000000});
            const auto id = RequestId{42};
            RequestResult failure{id, RequestStatus::failed,
                                  OperationKind::refreshNodeSubscription};
            failure.error =
                PublicError{"RUNTIME.UNCONFIRMED", "catalog", false, "reload", OperationId{5}, id};
            failure.targetSubscriptionId = SubscriptionId{71};
            failure.refreshResults = {
                {SubscriptionId{71}, RefreshStatus::checking, RecoveryAction::verify}};
            failure.eventSequence = state.eventSequence;
            state.catalogAvailable = false;
            state.catalogVerification = CatalogVerification{id, CatalogCommitStatus::checking};
            state.nodeGroups.back().lastRefresh = failure.refreshResults.front();
            if (committed)
                state.recentRequestResults = {failure};
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            QVERIFY(view.busy && !view.canRefreshSubscription && view.error.empty());
            QVERIFY(view.groups.size() == 2 &&
                    view.groups.back().refresh == GroupRefresh::Checking);
            const auto original = view.groups.back().updatedAt;
            client.catalogActions().refreshSubscription(71);
            state.catalogAvailable = true;
            state.catalogVerification->status =
                committed ? CatalogCommitStatus::committed : CatalogCommitStatus::notCommitted;
            if (committed) {
                ++state.catalogRevision.value;
                state.nodeGroups.back().updatedAtUtc += 60;
            }
            state.nodeGroups.back().lastRefresh = SubscriptionRefreshResult{
                SubscriptionId{71}, committed ? RefreshStatus::succeeded : RefreshStatus::failed,
                committed ? RecoveryAction::none : RecoveryAction::retry};
            publishConnection(server);
            QVERIFY(!view.busy && view.error.empty() && view.canRefreshSubscription);
            QCOMPARE(view.groups.back().updatedAt != original, committed);
            QVERIFY(view.groups.back().refresh ==
                    (committed ? GroupRefresh::Idle : GroupRefresh::Failed));
            QCOMPARE(server.writes, 0);
        }
    }

    void onlineSubscriptionDoesNotInheritHttpAndCannotCrossGenerations() {
        tests::DesktopProtocolDouble server;
        prepareOnlineSelection(server);
        auto& state = server.snapshot;
        state.onlineAppendAvailable = true;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        int shown = 0;
        auto prepare = [&] {
            actions.prepareSubscription({"East", "https://source.invalid/list", "", "", 1},
                                        [&](auto preview) { shown += preview ? 1 : 0; });
        };
        prepare();
        QVERIFY(!server.preview && !view.canAppendSubscriptionOnline && view.canAppendHttpOnline);
        state.onlineAppendAvailable = false;
        state.onlineSubscriptionAvailable = true;
        publishConnection(server);
        actions.preview({"other.invalid", 80, "Second"});
        QVERIFY(!server.preview && view.canAppendSubscriptionOnline && !view.canAppendHttpOnline);
        prepare();
        QVERIFY(server.preview && view.busy && !view.available);
        const auto old = server.preview;
        const auto id = server.input.queryId;
        state.runtimeGeneration = RuntimeGeneration{7};
        publishConnection(server);
        ImportPreview result{};
        result.subscription = SubscriptionPreview{PreviewToken{(3ull << 62) | 5}, "East", 1};
        old({id, state.sdkInstanceId, result});
        server.drain();
        QCOMPARE(shown, 0);
        QCOMPARE(server.writes, 1);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token, result.subscription->token);
        prepare();
        ++result.subscription->token.value;
        server.preview({server.input.queryId, state.sdkInstanceId, result});
        server.drain();
        QCOMPARE(shown, 1);
        actions.confirm();
        actions.resolveProfile(true);
        QCOMPARE(server.writes, 1);
        state.onlineSubscriptionAvailable = false;
        publishConnection(server);
        actions.resolveSubscription(true);
        QCOMPARE(server.writes, 2);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token, result.subscription->token);
    }

    void onlineSubscriptionCancelWaitsForTheOriginalCommitAndRecovery() {
        for (bool committed : {false, true}) {
            tests::DesktopProtocolDouble server;
            prepareOnlineSelection(server);
            auto& state = server.snapshot;
            state.onlineSubscriptionAvailable = true;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            actions.prepareSubscription(
                {"East", "https://source.invalid/list", "", "", 1},
                [](auto preview) { QVERIFY(preview && preview->name == "East"); });
            ImportPreview result{};
            result.subscription = SubscriptionPreview{PreviewToken{(3ull << 62) | 5}, "East", 1};
            QVERIFY(server.preview);
            server.preview({server.input.queryId, state.sdkInstanceId, result});
            server.drain();
            actions.resolveSubscription(true);
            actions.resolveSubscription(true);
            actions.cancelSubscriptionCommit();
            QCOMPARE(server.writes, 1);
            const auto original = server.submitted;
            const auto commit = std::get<CommitImport>(server.payload);
            QVERIFY(commit.subscription && commit.token == result.subscription->token &&
                    commit.catalogRevision == state.catalogRevision &&
                    commit.runtimeRevision == state.runtimeRevision);
            server.receipt({state.sdkInstanceId, original});
            server.drain();
            QVERIFY(view.busy && view.canCancelSubscription && !view.cancellingSubscription);
            actions.cancelSubscriptionCommit();
            actions.cancelSubscriptionCommit();
            QCOMPARE(server.writes, 2);
            QCOMPARE(std::get<CancelRequest>(server.payload).targetRequestId, original);
            const auto cancel = server.submitted;
            server.receipt({state.sdkInstanceId, cancel});
            server.drain();
            QVERIFY(view.busy && !view.canCancelSubscription && view.cancellingSubscription);
            if (!committed) {
                publishConnection(server, RequestResult{original, RequestStatus::cancelled,
                                                        OperationKind::commitImport});
                QVERIFY(view.subscriptionCancelled && !view.busy && view.groups.size() == 1);
                publishConnection(server, RequestResult{cancel, RequestStatus::succeeded,
                                                        OperationKind::cancelRequest});
            } else {
                state.catalogVerification =
                    CatalogVerification{original, CatalogCommitStatus::checking};
                state.catalogAvailable = false;
                publishConnection(server,
                                  RequestResult{original, RequestStatus::failed,
                                                OperationKind::commitImport, false,
                                                PublicError{"RUNTIME.UNCONFIRMED", "catalog", false,
                                                            "reload", OperationId{5}, original}});
                QVERIFY(view.busy && !view.canCancelSubscription && !view.error.empty());
                state.connectionEnabled = false;
                state.connectionState = ConnectionState::off;
                state.proxyLeaseState = ProxyLeaseState::none;
                state.runtimeGeneration.reset();
                state.activeNodeId.reset();
                publishConnection(server);
                QVERIFY(view.busy && !view.connection);
                state.catalogVerification->status = CatalogCommitStatus::committed;
                state.catalogAvailable = true;
                state.catalogRevision = CatalogRevision{6};
                state.nodeGroups.push_back({GroupId{2},
                                            "East",
                                            {{NodeId{13}, "New", "HTTP"}},
                                            SubscriptionId{2},
                                            {},
                                            1700000000});
                publishConnection(server);
                QVERIFY(view.available && !view.connection && !view.subscriptionCancelled);
                QVERIFY(view.groups.size() == 2 && view.groups.back().updatedAt.size() == 19);
                publishConnection(server,
                                  RequestResult{cancel, RequestStatus::failed,
                                                OperationKind::cancelRequest, false,
                                                PublicError{"STATE.CONFLICT", "cancel", false,
                                                            "none", OperationId{6}, cancel}});
            }
            QVERIFY(!view.busy && view.selected == 7 && view.error.empty());
            QCOMPARE(server.writes, 2);
        }
    }

    void onlineAppendRequiresAnExplicitCapabilityAndTheCurrentHttpPreview() {
        tests::DesktopProtocolDouble server;
        prepareOnlineSelection(server);
        auto& state = server.snapshot;
        state.onlineSelectionAvailable = false;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        ManualNodeInput http{"other.invalid", 80, "Second"};
        actions.preview(http);
        QVERIFY(!view.canAppendHttpOnline && !server.preview);
        state.onlineAppendAvailable = true;
        state.proxyLeaseState = ProxyLeaseState::unknown;
        publishConnection(server);
        actions.preview(http);
        QVERIFY(!view.canAppendHttpOnline && !server.preview);
        state.proxyLeaseState = ProxyLeaseState::held;
        publishConnection(server);
        QVERIFY(view.canAppendHttpOnline && !view.available && !view.canSelectOnline);
        actions.favorite(7, true);
        actions.clear({});
        actions.select(9);
        actions.requestDetails(7, [](auto) {});
        QVERIFY(!server.detailsInput.forEditing);
        for (auto protocol : {PasswordViewProtocol::Socks5, PasswordViewProtocol::TrojanTls,
                              PasswordViewProtocol::ShadowsocksAes128Gcm}) {
            auto other = http;
            other.passwordProtocol = protocol;
            actions.preview(other);
        }
        auto other = http;
        other.vless = VlessViewOptions{};
        actions.preview(other);
        other = http;
        other.edit = NodeEditTarget{7, 5, false};
        actions.preview(other);
        actions.confirm();
        QVERIFY(!server.preview && !view.busy);
        QCOMPARE(server.writes, 0);
        actions.preview(http);
        QVERIFY(server.preview && view.busy);
        const auto old = server.preview;
        const auto first = server.input.queryId;
        state.runtimeGeneration = RuntimeGeneration{7};
        publishConnection(server);
        old({first, state.sdkInstanceId, ImportPreview{PreviewToken{2}, "Second"}});
        server.drain();
        actions.confirm();
        QVERIFY(!view.previewName && !view.busy);
        QCOMPARE(server.writes, 1);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token.value, 2u);

        actions.preview(http);
        server.preview(
            {server.input.queryId, state.sdkInstanceId, ImportPreview{PreviewToken{3}, "Second"}});
        server.drain();
        QCOMPARE(view.previewName.value_or(""), "Second");
        publishConnection(server);
        QVERIFY(view.previewName);
        state.connectionEnabled = false;
        state.connectionState = ConnectionState::off;
        state.proxyLeaseState = ProxyLeaseState::none;
        state.runtimeGeneration.reset();
        state.activeNodeId.reset();
        publishConnection(server);
        actions.confirm();
        QVERIFY(view.available && !view.canAppendHttpOnline && !view.previewName);
        QCOMPARE(server.writes, 2);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token.value, 3u);
    }

    void onlineAppendRetriesOnlyOnUserConfirmationAndPreservesTheActiveNode() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            prepareOnlineSelection(server);
            auto& state = server.snapshot;
            state.onlineAppendAvailable = true;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            for (int attempt = 1; attempt <= 2; ++attempt) {
                actions.preview({"other.invalid", 80, "Second"});
                QVERIFY(view.busy && server.preview && !view.canAppendHttpOnline);
                server.preview({server.input.queryId, state.sdkInstanceId,
                                ImportPreview{PreviewToken{std::uint64_t(attempt)}, "Second"}});
                server.drain();
                QVERIFY(!view.busy && view.previewName && !view.canSelectOnline);
                actions.confirm();
                actions.confirm();
                actions.clear({});
                actions.preview({"hidden.invalid", 80, "Third"});
                QCOMPARE(server.writes, attempt);
                const auto commit = std::get<CommitImport>(server.payload);
                QCOMPARE(commit.catalogRevision, state.catalogRevision);
                QCOMPARE(commit.runtimeRevision, state.runtimeRevision);
                QCOMPARE(commit.token.value, std::uint64_t(attempt));
                QVERIFY(!commit.subscription && !commit.routingProfile && !commit.demoList);
                server.receipt({state.sdkInstanceId, server.submitted});
                server.drain();
                QVERIFY(view.busy && view.nodes.size() == 3 && view.selected == 7);
                RequestResult result{server.submitted, RequestStatus::failed,
                                     OperationKind::commitImport};
                if (attempt == 1) {
                    result.error =
                        PublicError{"SERVICE.UNAVAILABLE", "catalog",       true, "retry",
                                    OperationId{5},        server.submitted};
                    publishConnection(server, result);
                    QCOMPARE(view.error, english ? "Could not add the node. Try again."
                                                 : "添加节点失败，请重试");
                    QVERIFY(view.canAppendHttpOnline && view.nodes.size() == 3);
                } else {
                    result.status = RequestStatus::succeeded;
                    state.catalogRevision = CatalogRevision{6};
                    state.nodeGroups.front().nodes.push_back({NodeId{13}, "Second", "HTTP"});
                    publishConnection(server, result);
                    QVERIFY(view.error.empty() && view.nodes.size() == 4);
                }
                QVERIFY(!view.busy && view.selected == 7 && view.connection &&
                        view.connection->active == "First" && !view.available);
                QCOMPARE(server.writes, attempt);
            }
        }
    }

    void uncertainOnlineAppendWaitsForItsOwnCatalogFactEvenAfterDisconnect() {
        tests::DesktopProtocolDouble server;
        prepareOnlineSelection(server);
        auto& state = server.snapshot;
        state.onlineAppendAvailable = true;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        actions.preview({"other.invalid", 80, "Second", "test", "fixture"});
        QVERIFY(server.input.passwordFields() && server.preview);
        server.preview(
            {server.input.queryId, state.sdkInstanceId, ImportPreview{PreviewToken{3}, "Second"}});
        server.drain();
        actions.confirm();
        const auto id = server.submitted;
        const auto late = server.receipt;
        state.catalogAvailable = false;
        state.catalogVerification = CatalogVerification{id, CatalogCommitStatus::checking};
        publishConnection(server, RequestResult{id, RequestStatus::failed,
                                                OperationKind::commitImport, false,
                                                PublicError{"RUNTIME.UNCONFIRMED", "catalog", false,
                                                            "reload", OperationId{5}, id}});
        QVERIFY(view.busy && !view.error.empty() && !view.canAppendHttpOnline);
        state.connectionEnabled = false;
        state.connectionState = ConnectionState::off;
        state.proxyLeaseState = ProxyLeaseState::none;
        state.runtimeGeneration.reset();
        state.activeNodeId.reset();
        publishConnection(server);
        actions.confirm();
        actions.preview({"other.invalid", 80, "Second"});
        QVERIFY(view.busy && !view.available && !view.connection);
        state.catalogAvailable = true;
        state.catalogVerification->status = CatalogCommitStatus::committed;
        state.catalogRevision = CatalogRevision{6};
        state.nodeGroups.front().nodes.push_back({NodeId{13}, "Second", "HTTP"});
        publishConnection(server);
        late({state.sdkInstanceId, id});
        server.drain();
        QVERIFY(view.available && !view.busy && !view.connection && !view.canAppendHttpOnline);
        QVERIFY(view.nodes.size() == 4 && view.error.empty() && view.selected == 7);
        QCOMPARE(server.writes, 1);
    }

    void ratesBelongToOneWindowOneInstanceAndOneRuntime() {
        tests::DesktopProtocolDouble server;
        prepareOnlineSelection(server);
        auto& state = server.snapshot;
        const auto id = state.sdkInstanceId;
        const auto generation = *state.runtimeGeneration;
        SdkClient client(server, server, server,
                         [&](auto task) { server.queue.push_back(std::move(task)); });
        int projections = 0;
        client.observeCatalog([&](CatalogView) { ++projections; });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        const auto before = projections;
        QCOMPARE(server.rateSubscriptions, 0);
        std::vector<std::optional<TrafficRatesView>> seen;
        const ShowConnectionRates show = [&](auto rates) { seen.push_back(rates); };
        auto release = actions.observeRates(show);
        QVERIFY(release && server.rateInput.valid());
        QCOMPARE(server.rateInput.sdkInstanceId, id);
        QCOMPARE(server.rateInput.runtimeGeneration, generation);
        const auto first = server.publishRate;
        first({SdkInstanceId{99}, generation, 50, TrafficRates{}});
        first({id, RuntimeGeneration{5}, 51, TrafficRates{}});
        first({id, generation, 0, TrafficRates{}});
        first({id, generation, 1, TrafficRates{128000, 2480000}});
        first({id, generation, 1, {}});
        first({id, generation, 20, {}});
        first({id, generation, 19, TrafficRates{}});
        first({id, generation, 21, TrafficRates{}});
        QVERIFY(seen.empty());
        server.drain();
        QCOMPARE(seen.size(), 3u);
        QVERIFY(seen[0] && !seen[1] && seen[2]);
        QCOMPARE(seen[0]->uploadBytesPerSecond, 128000u);
        QCOMPARE(seen[0]->downloadBytesPerSecond, 2480000u);
        QCOMPARE(seen[2]->downloadBytesPerSecond, 0u);
        QCOMPARE(projections, before);

        first({id, generation, 22, {}});
        release();
        auto reopened = actions.observeRates(show);
        QVERIFY(reopened);
        release();
        first({id, generation, 23, {}});
        server.publishRate({id, generation, 1, TrafficRates{8, 9}});
        server.drain();
        QCOMPARE(server.rateReleases, 1);
        QCOMPARE(seen.size(), 4u);
        QVERIFY(seen.back() && seen.back()->downloadBytesPerSecond == 9);
        state.runtimeGeneration = RuntimeGeneration{7};
        state.runtimeRevision = RuntimeRevision{5};
        publishConnection(server);
        QCOMPARE(server.rateReleases, 2);
        server.publishRate({id, generation, 24, {}});
        auto current = actions.observeRates(show);
        QVERIFY(current && server.rateInput.runtimeGeneration == *state.runtimeGeneration);
        reopened();
        server.publishRate({id, generation, 25, {}});
        server.drain();
        QCOMPARE(seen.size(), 4u);
        QCOMPARE(server.rateReleases, 2);
        state.connectionEnabled = false;
        state.connectionState = ConnectionState::off;
        state.proxyLeaseState = ProxyLeaseState::none;
        state.runtimeGeneration.reset();
        state.activeNodeId.reset();
        state.runtimeRevision = RuntimeRevision{6};
        publishConnection(server);
        QVERIFY(!actions.observeRates(show));
        current();
        QCOMPARE(server.rateSubscriptions, 3);
        QCOMPARE(server.rateReleases, 3);
        QCOMPARE(server.snapshots, 1);
        QCOMPARE(server.writes, 0);
    }

    void staleOnlineSelectionRequiresManualRetryAndRecoversOnlyTheNewRequest() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            for (bool receipt : {false, true}) {
                tests::DesktopProtocolDouble server;
                prepareOnlineSelection(server);
                auto& state = server.snapshot;
                SdkClient client(server, server, server,
                                 [&](auto task) { server.queue.push_back(std::move(task)); });
                CatalogView view;
                client.observeCatalog([&](CatalogView next) { view = std::move(next); });
                client.start([](ConnectionView) {});
                server.drain();
                const auto actions = client.catalogActions();
                actions.select(11);
                const auto stale = server.submitted;
                const auto late = server.receipt;
                state.runtimeRevision = RuntimeRevision{5};
                state.activeNodeId = state.selectedNodeId = NodeId{9};
                RequestResult prior{RequestId{5000}, RequestStatus::succeeded,
                                    OperationKind::selectNode};
                prior.targetNodeId = NodeId{9};
                publishConnection(server, prior);
                QVERIFY(view.busy && view.selected == 9 && !view.canSelectOnline);
                actions.select(11);
                QCOMPARE(server.writes, 1);
                PublicError error{receipt ? "CATALOG.STALE" : "RUNTIME.STALE",
                                  "select",
                                  false,
                                  "reload",
                                  OperationId{3},
                                  stale};
                if (receipt) {
                    server.receipt({state.sdkInstanceId, stale, error});
                    server.drain();
                } else {
                    RequestResult failure{stale, RequestStatus::failed, OperationKind::selectNode};
                    failure.targetNodeId = NodeId{11};
                    failure.error = error;
                    publishConnection(server, failure);
                }
                QCOMPARE(view.error,
                         english ? "Nodes changed. Select again." : "节点已变化，请重新选择");
                QVERIFY(view.canSelectOnline && view.selected == 9 &&
                        view.connection->active == "Exit");
                QCOMPARE(server.writes, 1);
                actions.select(11);
                const auto retry = server.submitted;
                QVERIFY(stale != retry && view.error.empty() && view.busy && view.selected == 9);
                QCOMPARE(std::get<SelectNode>(server.payload).runtimeRevision, RuntimeRevision{5});
                // 丢掉最后一条终态。先走与截止计时相同的补同步，再按需查回原请求。
                state.activeNodeId = state.selectedNodeId = NodeId{11};
                state.runtimeRevision = RuntimeRevision{6};
                RequestResult success{retry, RequestStatus::succeeded, OperationKind::selectNode};
                success.targetNodeId = NodeId{11};
                success.eventSequence = ++state.eventSequence;
                if (receipt)
                    state.recentRequestResults = {success};
                server.delayResult = true;
                server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
                server.drain();
                QCOMPARE(server.snapshots, 2);
                QCOMPARE(server.resultQueries, receipt ? 0 : 1);
                if (!receipt) {
                    QVERIFY(view.busy && server.pendingReplies.contains(retry.value));
                    server.deliverResult(success);
                }
                late({state.sdkInstanceId, stale, error});
                server.drain();
                QVERIFY(!view.busy && view.canSelectOnline && view.selected == 11 &&
                        view.connection->active == "Third" && view.error.empty());
                QCOMPARE(server.writes, 2);
            }
        }
    }

    void onlineSelectionVerificationOutlivesAnUnknownReplyAndTheOriginalFailure() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            for (bool committed : {false, true}) {
                tests::DesktopProtocolDouble server;
                prepareOnlineSelection(server);
                server.delayResult = true;
                auto& state = server.snapshot;
                SdkClient client(server, server, server,
                                 [&](auto task) { server.queue.push_back(std::move(task)); });
                CatalogView view;
                client.observeCatalog([&](CatalogView next) { view = std::move(next); });
                client.start([](ConnectionView) {});
                server.drain();
                const auto actions = client.catalogActions();
                actions.select(9);
                const auto id = server.submitted;
                state.pendingRequestIds = {id};
                server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
                server.drain();
                QVERIFY(server.pendingReplies.contains(id.value));
                auto late = server.deliverResult;
                server.deliverResult({id, RequestStatus::unknown});
                server.drain();
                actions.select(11);
                QVERIFY(view.busy && !view.canSelectOnline && view.selected == 7);
                QCOMPARE(server.writes, 1);
                RequestResult failure{id, RequestStatus::failed, OperationKind::selectNode};
                failure.targetNodeId = NodeId{9};
                failure.error = PublicError{"RUNTIME.UNCONFIRMED", "catalog", false, "reload",
                                            OperationId{3},        id};
                failure.eventSequence = state.eventSequence + 1;
                state.pendingRequestIds.clear();
                state.catalogAvailable = false;
                state.recentRequestResults = {failure};
                state.catalogVerification = CatalogVerification{id, CatalogCommitStatus::checking};
                publishConnection(server, failure);
                late(failure);
                server.drain();
                QCOMPARE(view.error, english ? "Checking node switch." : "正在核查切换结果");
                QVERIFY(view.busy && !view.canSelectOnline && !view.connection &&
                        view.selected == 7);
                actions.select(11);
                actions.toggleConnection();
                QCOMPARE(server.writes, 1);
                state.catalogAvailable = true;
                if (committed) {
                    state.activeNodeId = state.selectedNodeId = NodeId{9};
                    state.runtimeRevision = RuntimeRevision{5};
                    state.catalogVerification->status = CatalogCommitStatus::committed;
                } else {
                    state.catalogVerification->status = CatalogCommitStatus::notCommitted;
                }
                publishConnection(server);
                QVERIFY(!view.busy && view.canSelectOnline && view.connection &&
                        view.selected == (committed ? 9 : 7));
                QCOMPARE(view.connection->active, committed ? "Exit" : "First");
                if (committed)
                    QVERIFY(view.error.empty());
                else
                    QCOMPARE(view.error, english ? "Could not switch nodes. Try again."
                                                 : "切换节点失败，请重试");
                const auto verified = view;
                server.publish({state.sdkInstanceId, state.eventSequence, ResyncRequired{}});
                server.drain();
                QVERIFY(view == verified);
                QCOMPARE(server.writes, 1);
            }
        }
    }

    void onlineSelectionRequiresAnExplicitGrantAndNeverMovesBeforeReadback() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            prepareConnection(server);
            auto& state = server.snapshot;
            state.connectionAvailable = state.connectionEnabled = true;
            state.connectionState = ConnectionState::on;
            state.proxyLeaseState = ProxyLeaseState::held;
            state.runtimeGeneration = RuntimeGeneration{6};
            state.activeNodeId = NodeId{7};
            state.measurementAvailable = true;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(view.connection && !view.available && !view.canSelectOnline);
            actions.select(9);
            state.onlineSelectionAvailable = true;
            state.connectionEnabled = false;
            publishConnection(server);
            QVERIFY(!view.canSelectOnline);
            actions.select(9);
            state.connectionEnabled = true;
            publishConnection(server);
            QVERIFY(view.canSelectOnline && !view.available);
            actions.select(7);
            actions.select(100);
            actions.testAll();
            actions.favorite(9, true);
            actions.clear({});
            QCOMPARE(server.writes, 0);
            actions.select(9);
            actions.select(9);
            QCOMPARE(server.writes, 1);
            const SelectNode expected{NodeId{9}, CatalogRevision{5}, RuntimeRevision{4}};
            QVERIFY(std::get<SelectNode>(server.payload) == expected);
            server.receipt({state.sdkInstanceId, server.submitted, {}});
            server.drain();
            QVERIFY(view.busy && !view.canSelectOnline && view.selected == 7 && view.connection &&
                    view.connection->active == "First");
            RequestResult failed{server.submitted, RequestStatus::failed,
                                 OperationKind::selectNode};
            failed.targetNodeId = NodeId{9};
            failed.error = PublicError{"RUNTIME.UNAVAILABLE", "switch",        true, "retry",
                                       OperationId{3},        server.submitted};
            publishConnection(server, failed);
            QVERIFY(view.canSelectOnline && view.selected == 7 && view.connection &&
                    view.connection->active == "First");
            QCOMPARE(view.error,
                     english ? "Could not switch nodes. Try again." : "切换节点失败，请重试");
            actions.select(9);
            QVERIFY(view.error.empty() && view.busy && view.selected == 7);
            state.activeNodeId = state.selectedNodeId = NodeId{9};
            state.runtimeRevision = RuntimeRevision{5};
            RequestResult switched{server.submitted, RequestStatus::succeeded,
                                   OperationKind::selectNode};
            switched.targetNodeId = NodeId{9};
            publishConnection(server, switched);
            QVERIFY(view.canSelectOnline && view.selected == 9 && view.connection &&
                    !view.connection->previousNodeId && view.connection->active == "Exit" &&
                    view.error.empty());
            for (auto previous : {9ULL, 42ULL, 7ULL}) {
                int shown = 0;
                actions.requestConnectionDetails([&](ActiveConnectionDetailsView value) {
                    ++shown;
                    if (previous == 7)
                        QVERIFY(value.previousNodeId == 7);
                    else
                        QVERIFY(!value.previousNodeId);
                });
                const ConnectionDetails current{NodeId{9},          NodeId{9}, RuntimeGeneration{6},
                                                RouteMode::profile, 6,         NodeId{previous}};
                server.replyConnectionDetails(
                    {server.connectionDetailsInput.queryId, state.sdkInstanceId, current});
                server.drain();
                QCOMPARE(shown, 1);
            }
            actions.select(7);
            const SelectNode back{NodeId{7}, CatalogRevision{5}, RuntimeRevision{5}};
            QVERIFY(std::get<SelectNode>(server.payload) == back);
            QCOMPARE(server.writes, 3);
            QVERIFY(view.selected == 9 && view.connection->active == "Exit");
            server.receipt({state.sdkInstanceId, server.submitted,
                            PublicError{"RUNTIME.STALE", "accept", false, "reload", OperationId{9},
                                        server.submitted}});
            server.drain();
            QCOMPARE(view.error,
                     english ? "Nodes changed. Select again." : "节点已变化，请重新选择");
            QVERIFY(view.selected == 9 && view.connection->active == "Exit");
        }
    }

    void shutdownRetainsTheReliableStreamAndOnlyRetriesRelease() {
        tests::DesktopProtocolDouble server;
        prepareConnection(server);
        auto& state = server.snapshot;
        state.connectionAvailable = true;
        state.preferences = DesktopPreferences{1};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        ConnectionView stop;
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([&](ConnectionView next) { stop = next; });
        server.drain();
        const auto actions = client.catalogActions();
        QVERIFY(view.available && view.canToggleConnection && view.canChangePreferences);
        client.beginShutdown();
        client.beginShutdown();
        QVERIFY(!view.available && !view.canToggleConnection && !view.canChangePreferences);
        QVERIFY(!stop.needsCloseRetry() && !client.requestDisconnect());
        actions.toggleConnection();
        actions.clear({});
        actions.select(9);
        actions.changeLanguage(LanguageChoice::English);
        actions.preview({"node.invalid", 80, "Unreachable"});
        QVERIFY(!server.preview && !server.writes && !server.released);
        state.connectionState = ConnectionState::fault;
        state.proxyLeaseState = ProxyLeaseState::unknown;
        publishConnection(server, {}, PublicError{"RUNTIME.UNCONFIRMED", "shutdown", true,
                                                  "retry", OperationId{1}});
        QVERIFY(stop.needsCloseRetry() && !stop.confirmedOff);
        client.retryShutdown();
        client.retryShutdown();
        QCOMPARE(server.writes, 1);
        QVERIFY(std::holds_alternative<RetryProxyRelease>(server.payload));
        QVERIFY(stop.stop == StopState::Waiting && !stop.needsCloseRetry());
        const auto first = server.submitted;
        RequestResult failure{first, RequestStatus::failed, OperationKind::setConnectionEnabled};
        failure.error = PublicError{"RUNTIME.UNCONFIRMED", "stop", true, "retry", OperationId{2},
                                    first};
        publishConnection(server, failure);
        QVERIFY(stop.needsCloseRetry() && stop.stop == StopState::Unknown);
        server.publish({state.sdkInstanceId, state.eventSequence + 1, PublicError{}});
        server.drain();
        QVERIFY(stop.sync == SyncState::Unavailable && stop.needsCloseRetry());
        client.retryShutdown();
        client.retryShutdown();
        QCOMPARE(server.writes, 1);
        server.drain();
        QCOMPARE(server.writes, 2);
        QVERIFY(std::holds_alternative<RetryProxyRelease>(server.payload));
        const auto retry = server.submitted;
        QVERIFY(retry != first);
        state.connectionState = ConnectionState::off;
        state.proxyLeaseState = ProxyLeaseState::restored;
        state.eventSequence += 2;
        server.delayResult = true;
        server.publish({state.sdkInstanceId, state.eventSequence, RuntimeStateReconciled{}});
        server.drain();
        QVERIFY(server.pendingReplies.contains(retry.value) && stop.stop == StopState::Waiting);
        client.retryShutdown();
        QCOMPARE(server.writes, 2);
        RequestResult success{retry, RequestStatus::succeeded, OperationKind::setConnectionEnabled};
        success.eventSequence = state.eventSequence;
        server.deliverResult(success);
        server.drain();
        QVERIFY(stop.confirmedOff && stop.stop == StopState::Succeeded && !stop.needsCloseRetry());
        QVERIFY(!view.available && !view.canToggleConnection && !view.canChangePreferences);
        actions.select(9);
        actions.clear({});
        actions.changeLanguage(LanguageChoice::English);
        QCOMPARE(server.writes, 2);
    }

    void cancelStartUsesOneOriginalRequestAndRequiresBothTerminals() {
        for (bool restored : {true, false}) {
            tests::DesktopProtocolDouble server;
            prepareConnection(server);
            auto& state = server.snapshot;
            state.connectionAvailable = true;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            actions.toggleConnection();
            const auto target = server.submitted;
            const auto startReceipt = server.receipt;
            QCOMPARE(view.connectionStart, ConnectionStart::Submitting);
            actions.cancelConnectionStart();
            QCOMPARE(server.writes, 1);
            startReceipt({state.sdkInstanceId, target, {}});
            server.drain();
            QCOMPARE(view.connectionStart, ConnectionStart::Cancellable);
            actions.cancelMeasurement();
            QCOMPARE(server.writes, 1);
            actions.cancelConnectionStart();
            const auto cancel = server.submitted;
            QVERIFY(cancel != target &&
                    std::get<CancelRequest>(server.payload).targetRequestId == target);
            server.receipt({state.sdkInstanceId, cancel, {}});
            server.drain();
            actions.cancelConnectionStart();
            actions.toggleConnection();
            QCOMPARE(server.writes, 2);
            QCOMPARE(view.connectionStart, ConnectionStart::Cancelling);
            RequestResult terminal{target, RequestStatus::cancelled,
                                   OperationKind::setConnectionEnabled};
            terminal.targetNodeId = NodeId{7};
            if (!restored) {
                state.connectionState = ConnectionState::fault;
                state.proxyLeaseState = ProxyLeaseState::unknown;
                terminal.status = RequestStatus::failed;
                terminal.error = PublicError{"RUNTIME.UNCONFIRMED", "start", true, "verify",
                                             OperationId{4},        target};
            }
            publishConnection(server, terminal);
            QVERIFY(view.busy && !view.connection && !view.canToggleConnection);
            QCOMPARE(view.connectionStart, ConnectionStart::Cancelling);
            actions.toggleConnection();
            QCOMPARE(server.writes, 2);
            RequestResult cancelled{cancel, RequestStatus::succeeded, OperationKind::cancelRequest};
            if (!restored) {
                cancelled.status = RequestStatus::failed;
                cancelled.error = PublicError{"RUNTIME.UNCONFIRMED", "catalog", false, "reload",
                                              OperationId{5},        cancel};
            }
            cancelled.eventSequence = ++state.eventSequence;
            DesktopEvent event{state.sdkInstanceId, state.eventSequence, cancelled};
            event.catalogRevision = state.catalogRevision;
            event.runtimeRevision = state.runtimeRevision;
            event.connectionState = state.connectionState;
            event.proxyLeaseState = state.proxyLeaseState;
            server.publish(event);
            server.drain();
            QVERIFY(!view.busy && !view.connection && view.selected == 7);
            QCOMPARE(view.canToggleConnection, restored);
            QCOMPARE(view.connectionStart, ConnectionStart::Idle);
            QCOMPARE(view.error, restored ? "" : "系统代理恢复未确认");
            // 已取消的旧流消息与迟到受理都不能复活先前的启动。
            startReceipt({state.sdkInstanceId, target, {}});
            auto stale = state;
            stale.eventSequence -= 1;
            stale.activeNodeId = NodeId{7};
            stale.connectionState = ConnectionState::on;
            stale.proxyLeaseState = ProxyLeaseState::held;
            stale.runtimeGeneration = RuntimeGeneration{4};
            event.eventSequence = stale.eventSequence;
            event.connectionState = stale.connectionState;
            event.proxyLeaseState = stale.proxyLeaseState;
            event.runtimeGeneration = stale.runtimeGeneration;
            event.payload = RequestResult{target, RequestStatus::succeeded,
                                          OperationKind::setConnectionEnabled};
            event.catalogSnapshot = std::make_shared<const DesktopSnapshot>(stale);
            server.publish(event);
            server.drain();
            QVERIFY(!view.busy && !view.connection && view.selected == 7);
            QCOMPARE(server.writes, 2);
        }
    }

    void rebuiltWindowOnlyCancelsTheConfirmedStartForTheCurrentSelection() {
        tests::DesktopProtocolDouble server;
        prepareConnection(server);
        auto& state = server.snapshot;
        state.connectionAvailable = true;
        state.pendingRequestIds = {RequestId{81}};
        server.delayResult = true;
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        actions.cancelConnectionStart();
        QCOMPARE(server.writes, 0);
        RequestResult pending{RequestId{81}, RequestStatus::pending,
                              OperationKind::setConnectionEnabled, true};
        pending.targetNodeId = NodeId{7};
        server.deliverResult(pending);
        server.drain();
        QCOMPARE(view.connectionStart, ConnectionStart::Cancellable);
        actions.cancelConnectionStart();
        QCOMPARE(std::get<CancelRequest>(server.payload).targetRequestId, RequestId{81});
        QCOMPARE(server.writes, 1);
        const auto cancel = server.submitted;
        state.pendingRequestIds.clear();
        // 序号跳过两条终态，快照中的取消可先被核对。原请求的归还失败不能丢失。
        state.connectionState = ConnectionState::fault;
        state.proxyLeaseState = ProxyLeaseState::unknown;
        RequestResult result{RequestId{81}, RequestStatus::failed,
                             OperationKind::setConnectionEnabled};
        result.targetNodeId = NodeId{7};
        result.error = PublicError{"RUNTIME.UNCONFIRMED", "start",         true, "verify",
                                   OperationId{1},        result.requestId};
        RequestResult failedCancel{cancel, RequestStatus::failed, OperationKind::cancelRequest};
        failedCancel.error =
            PublicError{"RUNTIME.UNCONFIRMED", "catalog", false, "reload", OperationId{2}, cancel};
        state.recentRequestResults = {result, failedCancel};
        state.eventSequence += 2;
        server.publish({state.sdkInstanceId, state.eventSequence, RuntimeStateReconciled{}});
        server.drain();
        QVERIFY(!view.busy && !view.canToggleConnection && !view.connection);
        QCOMPARE(view.error, "系统代理恢复未确认");
        QCOMPARE(view.connectionStart, ConnectionStart::Idle);
        QCOMPARE(server.writes, 1);
    }

    void exitRevokesTheEndpointBeforeLeaseReturnAndInvalidatesDetails() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            for (bool core : {true, false}) {
                tests::DesktopProtocolDouble server;
                prepareConnection(server);
                auto& state = server.snapshot;
                state.connectionAvailable = true;
                state.connectionState = ConnectionState::on;
                state.proxyLeaseState = ProxyLeaseState::held;
                state.activeNodeId = NodeId{7};
                state.runtimeGeneration = RuntimeGeneration{3};
                SdkClient client(server, server, server,
                                 [&](auto task) { server.queue.push_back(std::move(task)); });
                CatalogView view;
                client.observeCatalog([&](CatalogView next) { view = std::move(next); });
                client.start([](ConnectionView) {});
                server.drain();
                QVERIFY(view.connection && view.canToggleConnection);
                const auto actions = client.catalogActions();
                actions.requestConnectionDetails([](auto) { QFAIL("Exited generation reopened"); });
                const PublicError exit{"RUNTIME.UNAVAILABLE", core ? "coreExit" : "guardExit", true,
                                       "retry", OperationId{8}};
                state.connectionState = ConnectionState::fault;
                state.proxyLeaseState = ProxyLeaseState::releasing;
                state.activeNodeId.reset();
                publishConnection(server, {}, exit);
                QVERIFY(!view.connection && !view.canToggleConnection && !view.available);
                QCOMPARE(view.error, english ? (core ? "Core exited. Restoring system proxy."
                                                     : "Guard exited. Restoring system proxy.")
                                             : (core ? "内核已退出，正在恢复系统代理"
                                                     : "守护进程已退出，正在恢复系统代理"));
                server.replyConnectionDetails(
                    {server.connectionDetailsInput.queryId, state.sdkInstanceId,
                     ConnectionDetails{NodeId{7}, NodeId{7}, RuntimeGeneration{3}}});
                server.drain();
                actions.toggleConnection();
                QCOMPARE(server.writes, 0);
                state.proxyLeaseState = ProxyLeaseState::unknown;
                publishConnection(server, {}, exit);
                QCOMPARE(view.error,
                         english ? "System proxy restoration unconfirmed." : "系统代理恢复未确认");
                QVERIFY(!view.canToggleConnection && !view.available);
                state.connectionState = ConnectionState::off;
                state.proxyLeaseState = ProxyLeaseState::none;
                state.runtimeGeneration.reset();
                publishConnection(server, {}, exit);
                QVERIFY(view.canToggleConnection && view.available && !view.connection &&
                        view.selected == 7);
                QCOMPARE(view.error, english ? (core ? "Core exited. Reconnect to continue."
                                                     : "Guard exited. Reconnect to continue.")
                                             : (core ? "内核已退出，请重新连接"
                                                     : "守护进程已退出，请重新连接"));
                QCOMPARE(server.writes, 0);
            }
        }
    }

    void connectionRequiresHostPermissionAndConfirmedEndpoint() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            prepareConnection(server);
            auto& state = server.snapshot;
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(std::move(task)); });
            CatalogView view;
            client.observeCatalog([&](CatalogView next) { view = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            const auto actions = client.catalogActions();
            QVERIFY(!view.canToggleConnection && !view.connection);
            actions.toggleConnection();
            QCOMPARE(server.writes, 0);
            state.connectionAvailable = true;
            state.selectedNodeId = NodeId{100};
            publishConnection(server);
            QVERIFY(!view.canToggleConnection);
            state.selectedNodeId = NodeId{7};
            publishConnection(server);
            QVERIFY(view.canToggleConnection);
            actions.toggleConnection();
            actions.toggleConnection();
            QCOMPARE(server.writes, 1);
            const SetConnectionEnabled start{true, NodeId{7}, CatalogRevision{5},
                                             RuntimeRevision{4}};
            QVERIFY(std::get<SetConnectionEnabled>(server.payload) == start);
            server.receipt({state.sdkInstanceId, server.submitted, {}});
            server.drain();
            QVERIFY(view.busy && !view.canToggleConnection && !view.connection);
            RequestResult failed{server.submitted, RequestStatus::failed,
                                 OperationKind::setConnectionEnabled};
            failed.targetNodeId = NodeId{7};
            failed.error = PublicError{"RUNTIME.UNAVAILABLE", "start",         true, "retry",
                                       OperationId{1},        server.submitted};
            publishConnection(server, failed);
            QVERIFY(view.canToggleConnection && !view.connection && view.selected == 7);
            QCOMPARE(view.error, english ? "Connection failed. Try again or select another node."
                                         : "连接失败，请重试或选择其他节点");
            actions.select(9);
            QCOMPARE(std::get<SelectNode>(server.payload).nodeId, NodeId{9});
            QCOMPARE(*view.selected, 7ULL);
            state.selectedNodeId = NodeId{9};
            state.runtimeRevision = RuntimeRevision{5};
            publishConnection(server, RequestResult{server.submitted, RequestStatus::succeeded,
                                                    OperationKind::selectNode});
            QVERIFY(view.selected == 9 && !view.connection && view.error.empty());
            actions.toggleConnection();
            QCOMPARE(server.writes, 3);
            const SetConnectionEnabled retry{true, NodeId{9}, CatalogRevision{5},
                                             RuntimeRevision{5}};
            QVERIFY(std::get<SetConnectionEnabled>(server.payload) == retry);
            state.connectionEnabled = true;
            state.connectionState = ConnectionState::on;
            state.proxyLeaseState = ProxyLeaseState::held;
            state.activeNodeId = NodeId{9};
            RequestResult success{server.submitted, RequestStatus::succeeded,
                                  OperationKind::setConnectionEnabled};
            success.targetNodeId = NodeId{9};
            publishConnection(server, success);
            QVERIFY(!view.canToggleConnection && !view.connection && !view.error.empty());
            state.runtimeGeneration = RuntimeGeneration{8};
            state.proxyLeaseState = ProxyLeaseState::unknown;
            publishConnection(server);
            QVERIFY(!view.canToggleConnection && !view.connection);
            state.proxyLeaseState = ProxyLeaseState::held;
            state.activeNodeId = NodeId{99};
            publishConnection(server);
            QVERIFY(!view.connection);
            state.activeNodeId = NodeId{9};
            publishConnection(server);
            QVERIFY(view.connection && view.canToggleConnection && !view.available);
            actions.select(7);
            actions.clear({});
            QCOMPARE(server.writes, 3);
            actions.toggleConnection();
            actions.toggleConnection();
            QCOMPARE(server.writes, 4);
            QVERIFY(std::get<SetConnectionEnabled>(server.payload) == SetConnectionEnabled{false});
            QVERIFY(view.connection && !view.canToggleConnection);
            state.connectionState = ConnectionState::off;
            state.proxyLeaseState = ProxyLeaseState::restored;
            state.connectionEnabled = false;
            state.activeNodeId.reset();
            state.runtimeGeneration.reset();
            publishConnection(server, RequestResult{server.submitted, RequestStatus::succeeded,
                                                    OperationKind::setConnectionEnabled});
            QVERIFY(!view.connection && view.canToggleConnection && view.available &&
                    view.error.empty() && view.selected == 9);
        }
    }

    void missingConnectionResultQueriesOnlyOriginalRequestAndDetailsFollowGeneration() {
        tests::DesktopProtocolDouble server;
        prepareConnection(server);
        auto& state = server.snapshot;
        state.connectionAvailable = true;
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto actions = client.catalogActions();
        actions.toggleConnection();
        const auto request = server.submitted;
        state.connectionState = ConnectionState::on;
        state.proxyLeaseState = ProxyLeaseState::held;
        state.connectionEnabled = true;
        state.activeNodeId = NodeId{9};
        state.runtimeGeneration = RuntimeGeneration{4};
        state.eventSequence += 2;
        server.delayResult = true;
        server.publish({state.sdkInstanceId, state.eventSequence, RuntimeStateReconciled{}});
        server.drain();
        QCOMPARE(server.writes, 1);
        QVERIFY(server.pendingReplies.contains(request.value));
        QVERIFY(view.busy && !view.canToggleConnection);
        RequestResult success{request, RequestStatus::succeeded,
                              OperationKind::setConnectionEnabled};
        success.targetNodeId = NodeId{7};
        success.eventSequence = state.eventSequence;
        server.deliverResult(success);
        server.drain();
        QVERIFY(!view.busy && view.selected == 7 && view.connection &&
                view.connection->active == "Exit" && view.error.empty());
        int shown = 0;
        auto display = [&](ActiveConnectionDetailsView detail) {
            ++shown;
            QCOMPARE(detail.active, "Exit");
            QCOMPARE(detail.route, "配置");
            QCOMPARE(detail.duration, "25:01:01");
        };
        actions.requestConnectionDetails(display);
        const auto old = server.connectionDetailsInput;
        QVERIFY(old.validEnvelope() && old.sdkInstanceId == state.sdkInstanceId &&
                old.runtimeGeneration == RuntimeGeneration{4});
        auto late = server.replyConnectionDetails;
        state.runtimeGeneration = RuntimeGeneration{5};
        publishConnection(server);
        late({old.queryId, state.sdkInstanceId,
              ConnectionDetails{NodeId{7}, NodeId{9}, old.runtimeGeneration, RouteMode::profile,
                                1}});
        server.drain();
        QCOMPARE(shown, 0);
        ConnectionDetails detail{NodeId{7}, NodeId{9}, RuntimeGeneration{5}, RouteMode::profile,
                                 90061};
        for (int fault = 0; fault < 5; ++fault) {
            actions.requestConnectionDetails(display);
            auto reply = detail;
            if (fault == 0)
                reply.activeNodeId = NodeId{7};
            if (fault == 1)
                reply.selectedNodeId = NodeId{9};
            if (fault == 2)
                reply.runtimeGeneration = RuntimeGeneration{4};
            if (fault == 3)
                reply.routeMode = RouteMode::proxy;
            if (fault == 4)
                actions.cancelDetails();
            server.replyConnectionDetails(
                {server.connectionDetailsInput.queryId, state.sdkInstanceId, reply});
            server.drain();
            QCOMPARE(shown, 0);
        }
        actions.requestConnectionDetails(display);
        server.replyConnectionDetails(
            {server.connectionDetailsInput.queryId, state.sdkInstanceId, detail});
        server.drain();
        QCOMPARE(shown, 1);
        QCOMPARE(server.writes, 1);
    }

    void renameSubscriptionRequiresTheDisplayedGroupAndBothRevisions() {
        tests::DesktopProtocolDouble server;
        auto& state = server.snapshot;
        state.catalogAvailable = true;
        state.catalogRevision = CatalogRevision{4};
        state.runtimeRevision = RuntimeRevision{3};
        state.nodeGroups.push_back({GroupId{4},
                                    "Pacific",
                                    {{NodeId{6}, "Edge", "HTTP"}},
                                    SubscriptionId{4},
                                    {},
                                    1700000000});
        state.selectedNodeId = NodeId{6};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](auto current) { view = std::move(current); });
        client.start([](ConnectionView) {});
        server.drain();
        QVERIFY(view.groups.size() == 1 && view.groups.front().updatedAt.size() == 19);
        QVERIFY(view.groups.front().subscriptionId == 4 && view.nodes.front().groupId == 4);
        const auto actions = client.catalogActions();
        actions.renameSubscription(1, "Studio", 4, 3);
        actions.renameSubscription(4, "Studio", 3, 3);
        actions.renameSubscription(4, "Studio", 4, 2);
        QCOMPARE(server.writes, 0);
        actions.renameSubscription(4, "Studio", 4, 3);
        actions.renameSubscription(4, "Studio", 4, 3);
        QCOMPARE(server.writes, 1);
        const auto request = std::get<RenameNodeSubscription>(server.payload);
        QCOMPARE(request.subscriptionId, SubscriptionId{4});
        QCOMPARE(request.displayName, "Studio");
        QCOMPARE(request.catalogRevision, state.catalogRevision);
        QCOMPARE(request.runtimeRevision, state.runtimeRevision);
        QVERIFY(view.busy && view.groups.front().name == "Pacific");
    }

    void subscriptionConfirmationUsesOnlyTheBoundTokenAndVersions() {
        tests::DesktopProtocolDouble server;
        auto& state = server.snapshot;
        state.catalogAvailable = true;
        state.catalogRevision = CatalogRevision{4};
        state.runtimeRevision = RuntimeRevision{3};
        state.nodeGroups.push_back({GroupId{4},
                                    "Pacific",
                                    {{NodeId{6}, "Edge", "HTTP"}},
                                    SubscriptionId{4},
                                    {},
                                    1700000000});
        state.selectedNodeId = NodeId{6};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](auto current) { view = std::move(current); });
        client.start([](ConnectionView) {});
        server.drain();
        QVERIFY(view.groups.size() == 1 && view.groups.front().updatedAt.size() == 19);
        QVERIFY(view.groups.front().subscriptionId == 4 && view.nodes.front().groupId == 4);
        const auto actions = client.catalogActions();
        int shown = 0;
        actions.prepareSubscription({"Study", "https://source.invalid/list", "", "", 1},
                                    [&](std::optional<SubscriptionPreviewView> result) {
                                        QVERIFY(result && result->name == "Study" &&
                                                result->nodeCount == 1);
                                        ++shown;
                                    });
        ImportPreview result{};
        result.subscription = SubscriptionPreview{PreviewToken{(3ull << 62) | 5}, "Study", 1};
        server.preview({server.input.queryId, state.sdkInstanceId, result});
        server.drain();
        QCOMPARE(shown, 1);
        actions.resolveSubscription(true);
        actions.resolveSubscription(true);
        QCOMPARE(server.writes, 1);
        const auto commit = std::get<CommitImport>(server.payload);
        QVERIFY(commit.subscription && !commit.routingProfile && !commit.demoList);
        QCOMPARE(commit.token, result.subscription->token);
        QCOMPARE(commit.catalogRevision, state.catalogRevision);
        QCOMPARE(commit.runtimeRevision, state.runtimeRevision);
        QVERIFY(view.groups.size() == 1 && view.busy);
    }

    void subscriptionSummaryCannotCommitAsNodeOrProfile() {
        tests::DesktopProtocolDouble server;
        auto& state = server.snapshot;
        state.catalogAvailable = true;
        state.catalogRevision = CatalogRevision{4};
        state.runtimeRevision = RuntimeRevision{3};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](auto current) { view = std::move(current); });
        client.start([](ConnectionView) {});
        server.drain();
        auto actions = client.catalogActions();
        int shown = 0;
        auto start = [&] {
            actions.prepareSubscription({"Studio", "https://source.invalid/sub", "Test", "Edge", 2},
                                        [&](std::optional<SubscriptionPreviewView> summary) {
                                            QVERIFY(summary && summary->name == "Studio" &&
                                                    summary->nodeCount == 2);
                                            ++shown;
                                        });
        };
        start();
        QVERIFY(view.busy && server.input.source);
        auto* sent = std::get_if<SubscriptionSource>(&*server.input.source);
        QVERIFY(sent && sent->name == "Studio" && sent->userAgent == "Test" &&
                sent->filter == "Edge" && sent->limit == 2);
        auto delayed = server.preview;
        auto id = server.input.queryId;
        actions.resolveSubscription(false);
        start();
        ImportPreview result{};
        result.subscription = SubscriptionPreview{PreviewToken{3ull << 62}, "Studio", 2};
        delayed({id, state.sdkInstanceId, result});
        server.drain();
        QCOMPARE(shown, 0);
        QCOMPARE(server.writes, 1);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token, result.subscription->token);
        ++result.subscription->token.value;
        server.preview({server.input.queryId, state.sdkInstanceId, result});
        server.drain();
        QCOMPARE(shown, 1);
        QVERIFY(!view.busy && !view.previewName);
        actions.confirm();
        actions.resolveProfile(true);
        QCOMPARE(server.writes, 1);
        actions.resolveSubscription(false);
        actions.resolveSubscription(false);
        QCOMPARE(server.writes, 2);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token, result.subscription->token);
    }

    void thrownProfileDispatchRevokesImmediatelyAndOnlyOnce() {
        struct Queries final : DesktopQueries {
            tests::DesktopProtocolDouble server;
            QueryHandle runQuery(GetDesktopSnapshot query,
                                 std::function<void(SnapshotReply)> receive) override {
                return server.runQuery(query, std::move(receive));
            }
            QueryHandle runQuery(GetNodeDetails, std::function<void(NodeDetailsReply)>) override {
                return {};
            }
            QueryHandle runQuery(GetRequestResult,
                                 std::function<void(RequestResultReply)>) override {
                return {};
            }
            QueryHandle runQuery(PreviewImport, std::function<void(PreviewReply)>) override {
                throw std::runtime_error("unavailable");
            }
        } queries;
        auto& server = queries.server;
        server.snapshot.catalogAvailable = true;
        server.snapshot.catalogRevision = CatalogRevision{1};
        server.snapshot.runtimeRevision = RuntimeRevision{1};
        server.snapshot.routingProfiles = {{1, "default.conf", 0, 12}};
        server.snapshot.defaultRoutingProfileId = server.snapshot.activeRoutingProfileId = 1;
        int failures = 0, revoked = 0;
        {
            auto files = std::make_shared<ImportFileSelection>(
                [](SdkInstanceId, ImportFileKind) { return FileToken{7}; },
                [&](FileToken) { ++revoked; });
            SdkClient client(server, queries, server,
                             [&](auto task) { server.queue.push_back(task); });
            client.start([](ConnectionView) {});
            server.drain();
            auto actions = client.catalogActions(files);
            actions.prepareProfileFile([&](auto preview, bool cancel) {
                if (!preview && !cancel)
                    ++failures;
            });
            QCOMPARE(failures, 1);
            QCOMPARE(revoked, 1);
            actions.resolveProfile(false);
        }
        QCOMPARE(revoked, 1);
        QCOMPARE(server.writes, 0);
    }

    void fileProfileBindsOneChoiceToOneQueryAndIgnoresRevokedView() {
        tests::DesktopProtocolDouble server;
        server.snapshot.catalogAvailable = true;
        server.snapshot.catalogRevision = CatalogRevision{1};
        server.snapshot.runtimeRevision = RuntimeRevision{1};
        server.snapshot.routingProfiles = {{1, "default.conf", 0, 12}};
        server.snapshot.defaultRoutingProfileId = server.snapshot.activeRoutingProfileId = 1;
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        client.start([](ConnectionView) {});
        server.drain();
        int choices = 0, revoked = 0, cancelled = 0;
        CatalogActions actions;
        auto files = std::make_shared<ImportFileSelection>(
            [&](SdkInstanceId, ImportFileKind purpose) -> std::optional<FileToken> {
                if (purpose != ImportFileKind::RoutingProfile)
                    return {};
                if (++choices == 1)
                    return {};
                if (choices == 2)
                    actions.resolveProfile(false);
                return FileToken{static_cast<std::uint64_t>(choices)};
            },
            [&](FileToken) { ++revoked; });
        actions = client.catalogActions(files);
        auto report = [&](auto, bool quit) {
            if (quit)
                ++cancelled;
            else
                QFAIL("stale preview");
        };
        actions.prepareProfileFile(report);
        QCOMPARE(cancelled, 1);
        actions.prepareProfileFile(report);
        QCOMPARE(revoked, 1);
        QVERIFY(!server.preview);
        actions.prepareProfileFile(report);
        QVERIFY(server.preview && server.input.source);
        QCOMPARE(std::get<RoutingProfileFile>(*server.input.source).fileToken.value, 3u);
        actions.resolveProfile(false);
        QCOMPARE(revoked, 2);
        ImportPreview result{};
        result.routingProfile =
            RoutingProfilePreview{PreviewToken{(std::uint64_t{1} << 62) + 1}, "file.conf", 1, 11};
        server.preview({server.input.queryId, server.snapshot.sdkInstanceId, result});
        server.drain();
        QCOMPARE(server.writes, 1);
        QVERIFY(std::holds_alternative<ReleaseImportPreview>(server.payload));
        QCOMPARE(cancelled, 1);
    }

    void closeWhileProfileIsQueuedReleasesItExactlyOnce() {
        tests::DesktopProtocolDouble server;
        server.snapshot.catalogAvailable = true;
        server.snapshot.catalogRevision = CatalogRevision{1};
        server.snapshot.runtimeRevision = RuntimeRevision{1};
        server.snapshot.routingProfiles = {{1, "default.conf", 0, 12}};
        server.snapshot.defaultRoutingProfileId = server.snapshot.activeRoutingProfileId = 1;
        int shown = 0;
        const auto token = PreviewToken{(std::uint64_t{1} << 62) + 6};
        {
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(task); });
            client.start([](ConnectionView) {});
            server.drain();
            client.catalogActions().prepareProfile("work", "MATCH,PROXY", [&](auto) { ++shown; });
            ImportPreview preview{};
            preview.routingProfile = RoutingProfilePreview{token, "work.conf", 1, 11};
            server.preview({server.input.queryId, server.snapshot.sdkInstanceId, preview});
            QCOMPARE(server.writes, 0);
        }
        server.drain();
        QCOMPARE(shown, 0);
        QCOMPARE(server.writes, 1);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token, token);
    }

    void profilePreviewCannotBeReusedAsANodeOrByTheNextDialog_data() {
        QTest::addColumn<bool>("remote");
        QTest::newRow("new") << false;
        QTest::newRow("https") << true;
    }
    void profilePreviewCannotBeReusedAsANodeOrByTheNextDialog() {
        QFETCH(bool, remote);
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{4};
        snapshot.runtimeRevision = RuntimeRevision{3};
        snapshot.routingProfiles = {{1, "default.conf", 0, 12}, {4, "saved.conf", 1700000000, 12}};
        snapshot.defaultRoutingProfileId = 1;
        snapshot.activeRoutingProfileId = 1;
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](auto current) { view = std::move(current); });
        client.start([](ConnectionView) {});
        server.drain();
        QCOMPARE(view.profiles.size(), 2u);
        QVERIFY(view.profiles[0].isDefault && view.profiles[0].active && !view.profiles[1].active);
        auto actions = client.catalogActions();
        int completions = 0;
        auto complete = [&](std::optional<ProfilePreviewView> proposed) {
            ++completions;
            QVERIFY(proposed);
            QCOMPARE(proposed->name, "work.conf");
            QCOMPARE(proposed->sizeBytes, 12u);
        };
        auto start = [&] {
            if (remote)
                actions.prepareProfileUrl("work", "https://source.invalid/rules?key=test",
                                          complete);
            else
                actions.prepareProfile("work", "MATCH,PROXY\n", complete);
        };
        start();
        QVERIFY(view.busy && server.input.source && !view.previewName);
        if (remote) {
            auto* source = std::get_if<RemoteRoutingProfile>(&*server.input.source);
            QVERIFY(source && source->name == "work" &&
                    source->url == "https://source.invalid/rules?key=test");
        } else {
            QVERIFY(std::holds_alternative<NewRoutingProfile>(*server.input.source));
        }
        const auto initial = server.input.queryId;
        auto delayed = server.preview;
        actions.resolveProfile(false);
        QVERIFY(!view.busy);
        start();
        ImportPreview result{};
        const auto base = std::uint64_t{1} << 62;
        result.routingProfile = RoutingProfilePreview{PreviewToken{base + 2}, "work.conf", 1, 12};
        delayed({initial, snapshot.sdkInstanceId, result});
        server.drain();
        QCOMPARE(completions, 0);
        QCOMPARE(server.writes, 1);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token.value, base + 2);
        result.routingProfile->token = PreviewToken{base + 3};
        server.preview({server.input.queryId, snapshot.sdkInstanceId, result});
        server.drain();
        QCOMPARE(completions, 1);
        QVERIFY(!view.busy && !view.previewName);
        actions.confirm();
        QCOMPARE(server.writes, 1);
        actions.resolveProfile(true);
        actions.resolveProfile(true);
        QCOMPARE(server.writes, 2);
        const auto commit = std::get<CommitImport>(server.payload);
        QVERIFY(commit.routingProfile && !commit.demoList);
        QCOMPARE(commit.token.value, base + 3);
        QCOMPARE(commit.catalogRevision.value, 4u);
        QCOMPARE(commit.runtimeRevision.value, 3u);
    }

    void exportDetectsChangedNamesEvenWithSameRevisions() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{2};
        snapshot.runtimeRevision = RuntimeRevision{2};
        snapshot.nodeGroups = {{GroupId{1}, "Local", {{NodeId{2}, "A", "HTTP"}}}};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        client.start([](ConnectionView) {});
        server.drain();
        int revoked = 0;
        auto files = std::make_shared<ExportFileSelection>();
        files->choose = [&](SdkInstanceId) -> std::optional<WriteToken> {
            DesktopEvent event{};
            event.sdkInstanceId = snapshot.sdkInstanceId;
            event.eventSequence = ++snapshot.eventSequence;
            event.catalogRevision = snapshot.catalogRevision;
            event.runtimeRevision = snapshot.runtimeRevision;
            snapshot.nodeGroups.front().nodes.front().displayName = "B";
            event.catalogSnapshot = std::make_shared<DesktopSnapshot>(snapshot);
            server.publish(event);
            server.drain();
            return WriteToken{72};
        };
        files->revoke = [&](WriteToken token) {
            if (token == WriteToken{72})
                ++revoked;
        };
        client.catalogActions({}, files).exportNodeList();
        QCOMPARE(server.writes, 0);
        QCOMPARE(revoked, 1);
    }
    void exportCannotOutliveTheSdkClientInANestedPicker() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{2};
        snapshot.runtimeRevision = RuntimeRevision{2};
        snapshot.nodeGroups = {{GroupId{1}, "Local", {{NodeId{2}, "A", "HTTP"}}}};
        auto client = std::make_unique<SdkClient>(server, server, server,
                                                  [&](auto task) { server.queue.push_back(task); });
        client->start([](ConnectionView) {});
        server.drain();
        int revoked = 0, late = 0;
        client->observeCatalog([&](CatalogView) {
            if (!client)
                ++late;
        });
        auto files = std::make_shared<ExportFileSelection>();
        files->choose = [&](SdkInstanceId) -> std::optional<WriteToken> {
            client.reset();
            return WriteToken{71};
        };
        files->revoke = [&](WriteToken token) {
            if (token == WriteToken{71})
                ++revoked;
        };
        auto actions = client->catalogActions({}, files);
        actions.exportNodeList();
        server.drain();
        QCOMPARE(server.writes, 0);
        QCOMPARE(late, 0);
        QCOMPARE(revoked, 1);
    }

    void exportChoiceRechecksInstanceAfterThePickerReturns() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{2};
        snapshot.runtimeRevision = RuntimeRevision{2};
        snapshot.nodeGroups = {{GroupId{1}, "Local", {{NodeId{2}, "A", "HTTP"}}}};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        client.start([](ConnectionView) {});
        server.drain();
        auto files = std::make_shared<ExportFileSelection>();
        int picks = 0, revocations = 0;
        CatalogActions actions;
        files->choose = [&](SdkInstanceId) -> std::optional<WriteToken> {
            ++picks;
            if (picks == 1)
                return {};
            if (picks == 2) {
                actions.exportNodeList();
                auto event = DesktopEvent{};
                event.sdkInstanceId = snapshot.sdkInstanceId;
                event.eventSequence = snapshot.eventSequence + 3;
                snapshot.sdkInstanceId = SdkInstanceId{55};
                server.publish(event);
                server.drain();
            }
            return WriteToken{91};
        };
        files->revoke = [&](WriteToken target) {
            if (target.value == 91)
                ++revocations;
        };
        actions = client.catalogActions({}, files);
        actions.exportNodeList();
        QCOMPARE(server.writes, 0);
        actions.exportNodeList();
        QCOMPARE(picks, 2);
        QCOMPARE(revocations, 1);
        QCOMPARE(server.writes, 0);
    }

    void sampleReceptionNeverRequestsFileAccess() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{3};
        snapshot.runtimeRevision = RuntimeRevision{4};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        client.start([](ConnectionView) {});
        server.drain();
        int selections = 0;
        auto files = std::make_shared<ImportFileSelection>(
            [&](SdkInstanceId, ImportFileKind) {
                ++selections;
                return std::optional<FileToken>{};
            },
            [&](FileToken) { ++selections; });
        auto actions = client.catalogActions(files);
        int count = 0;
        actions.receiveDemoList(DemoListPolicy::Overwrite,
                                [&](auto plan) { count = plan ? plan->overwritten : -1; });
        QVERIFY(server.input.source &&
                std::holds_alternative<DemoListSample>(*server.input.source));
        QCOMPARE(std::get<DemoListSample>(*server.input.source).conflictPolicy,
                 NodeListConflictPolicy::overwriteProtocol);
        server.preview(
            {server.input.queryId, snapshot.sdkInstanceId,
             ImportPreview{{}, {}, 2, DemoListSummary{PreviewToken{1ull << 63}, 0, 2, 0, 0}}});
        server.drain();
        QCOMPARE(count, 2);
        actions.resolveDemoList(false);
        QCOMPARE(selections, 0);
        QCOMPARE(server.writes, 1);
        QVERIFY(std::holds_alternative<ReleaseImportPreview>(server.payload));
    }

    void demoPreviewCannotAcquireRealNodeAuthority() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{3};
        snapshot.runtimeRevision = RuntimeRevision{4};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView state;
        client.observeCatalog([&](CatalogView view) { state = std::move(view); });
        client.start([](ConnectionView) {});
        server.drain();
        int revoked = 0;
        auto files = std::make_shared<ImportFileSelection>(
            [](SdkInstanceId, ImportFileKind) { return std::optional{FileToken{9}}; },
            [&](FileToken) { ++revoked; });
        auto actions = client.catalogActions(files);
        int count = 0;
        auto read = [&] {
            actions.prepareDemoList(DemoListPolicy::Skip, [&](std::optional<DemoListCounts> value) {
                count = value ? value->added : 0;
            });
        };
        read();
        QVERIFY(server.input.source && std::holds_alternative<NodeListFile>(*server.input.source));
        server.preview(
            {server.input.queryId, snapshot.sdkInstanceId,
             ImportPreview{{}, {}, 3, DemoListSummary{PreviewToken{1ull << 63}, 3, 0, 0, 0}}});
        actions.cancelDemoList();
        server.drain();
        QCOMPARE(count, 0);
        QCOMPARE(revoked, 1);
        read();
        const ImportPreview mixed{PreviewToken{2}, "real", 3};
        server.preview({server.input.queryId, snapshot.sdkInstanceId, mixed});
        server.drain();
        QCOMPARE(count, -1);
        read();
        server.preview(
            {server.input.queryId, snapshot.sdkInstanceId,
             ImportPreview{
                 {}, {}, 500, DemoListSummary{PreviewToken{(1ull << 63) + 1}, 500, 0, 0, 0}}});
        server.drain();
        QCOMPARE(count, 500);
        actions.resolveDemoList(false);
        QCOMPARE(server.writes, 2);
        QVERIFY(std::holds_alternative<ReleaseImportPreview>(server.payload));
        actions.preview({"one.example", 8080, "one"});
        server.preview({server.input.queryId, snapshot.sdkInstanceId, mixed});
        server.drain();
        QVERIFY(!state.previewName);
        actions.confirm();
        QCOMPARE(server.writes, 2);
    }

    void importSelectionDeliversOnlyTheRequestedFileSource() {
        for (auto kind : {ImportFileKind::NodeList, ImportFileKind::RoutingProfile}) {
            const SdkInstanceId instance{41};
            const QueryId query{6};
            const FileToken token{17};
            int revoked = 0;
            int delivered = 0;
            ImportFileSelection selection(
                [&](SdkInstanceId id, ImportFileKind requested) -> std::optional<FileToken> {
                    if (id != instance || requested != kind)
                        return {};
                    return token;
                },
                [&](FileToken) { ++revoked; });
            std::optional<PreviewImport> received;
            QVERIFY(selection.choose(
                instance, kind, query, [] { return true; },
                [&](PreviewImport request) {
                    ++delivered;
                    received = std::move(request);
                    return true;
                }));
            QVERIFY(received && received->validEnvelope() && received->validPayload() &&
                    received->queryId == query && received->sdkInstanceId == instance &&
                    received->source);
            if (kind == ImportFileKind::NodeList) {
                const auto* list = std::get_if<NodeListFile>(&*received->source);
                QVERIFY(list && list->fileToken == token &&
                        list->conflictPolicy == NodeListConflictPolicy::skip);
            } else {
                const auto* profile = std::get_if<RoutingProfileFile>(&*received->source);
                QVERIFY(profile && profile->fileToken == token);
            }
            QCOMPARE(delivered, 1);
            QCOMPARE(revoked, 0);
        }
    }

    void importSelectionRejectsInvalidContextAndCancellation() {
        int picked = 0;
        int delivered = 0;
        int revoked = 0;
        ImportFileSelection selection(
            [&](SdkInstanceId, ImportFileKind) -> std::optional<FileToken> {
                if (++picked == 1)
                    return {};
                throw std::runtime_error("picker failed");
            },
            [&](FileToken) { ++revoked; });
        auto deliver = [&](PreviewImport) {
            ++delivered;
            return true;
        };
        auto current = [] { return true; };
        const SdkInstanceId instance{5};
        const QueryId query{3};
        const auto kind = ImportFileKind::NodeList;
        QVERIFY(!selection.choose({}, kind, query, current, deliver));
        QVERIFY(!selection.choose(instance, kind, {}, current, deliver));
        const auto invalidKind = static_cast<ImportFileKind>(9);
        QVERIFY(!selection.choose(instance, invalidKind, query, current, deliver));
        QVERIFY(!selection.choose(instance, kind, query, [] { return false; }, deliver));
        QCOMPARE(picked, 0);
        QVERIFY(!selection.choose(instance, kind, query, current, deliver));
        QVERIFY(!selection.choose(instance, kind, query, current, deliver));
        QCOMPARE(picked, 2);
        QCOMPARE(delivered, 0);
        QCOMPARE(revoked, 0);
    }

    void closingWindowInsidePickerRevokesLateGrant() {
        std::unique_ptr<ImportFileSelection> selection;
        std::vector<FileToken> revoked;
        int delivered = 0;
        selection = std::make_unique<ImportFileSelection>(
            [&](SdkInstanceId, ImportFileKind) {
                selection.reset();
                return FileToken{13};
            },
            [&](FileToken token) { revoked.push_back(token); });
        QVERIFY(!selection->choose(
            SdkInstanceId{5}, ImportFileKind::NodeList, QueryId{4},
            [&] { return selection != nullptr; },
            [&](PreviewImport) {
                ++delivered;
                return true;
            }));
        QVERIFY(!selection);
        QCOMPARE(delivered, 0);
        QVERIFY(revoked.size() == 1 && revoked.front() == FileToken{13});
    }

    void importSelectionRevokesRejectedOrUnusableGrantsOnce() {
        enum class Failure { InvalidToken, CheckThrows, Rejected, DeliveryThrows, RevokeThrows };
        for (auto failure : {Failure::InvalidToken, Failure::CheckThrows, Failure::Rejected,
                             Failure::DeliveryThrows, Failure::RevokeThrows}) {
            const auto token = failure == Failure::InvalidToken ? FileToken{} : FileToken{23};
            bool picked = false;
            int delivered = 0;
            std::vector<FileToken> revoked;
            ImportFileSelection selection(
                [&](SdkInstanceId, ImportFileKind) {
                    picked = true;
                    return token;
                },
                [&](FileToken grant) {
                    revoked.push_back(grant);
                    if (failure == Failure::RevokeThrows)
                        throw std::runtime_error("revoke failed");
                });
            QVERIFY(!selection.choose(
                SdkInstanceId{5}, ImportFileKind::RoutingProfile, QueryId{4},
                [&] {
                    if (picked && failure == Failure::CheckThrows)
                        throw std::runtime_error("window expired");
                    return true;
                },
                [&](PreviewImport) {
                    ++delivered;
                    if (failure == Failure::DeliveryThrows)
                        throw std::runtime_error("delivery failed");
                    return false;
                }));
            QVERIFY(revoked.size() == 1 && revoked.front() == token);
            const bool blocked =
                failure == Failure::InvalidToken || failure == Failure::CheckThrows;
            QCOMPARE(delivered, blocked ? 0 : 1);
        }
    }

    void legacyXudpCanBeReadButCannotBeSentInPreviewQueries() {
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            tests::DesktopProtocolDouble server;
            auto& snapshot = server.snapshot;
            snapshot.catalogAvailable = true;
            snapshot.catalogRevision = CatalogRevision{5};
            snapshot.runtimeRevision = RuntimeRevision{4};
            snapshot.nodeGroups = {{GroupId{1}, "Local", {{NodeId{2}, "A", "VLESS"}}}};
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(task); });
            CatalogView state;
            client.observeCatalog([&](CatalogView view) { state = std::move(view); });
            client.start([](ConnectionView) {});
            server.drain();
            auto actions = client.catalogActions();
            std::optional<NodeDetailsView> shown;
            NodeDetails details{
                snapshot.catalogRevision, GroupId{1}, "Local", {NodeId{2}, "A", "VLESS"}};
            details.editor = EditableEndpoint{"vless.invalid", 443, true, VlessOptions{}};
            details.editor->vless->xudp = true;
            actions.requestDetails(2, [&](NodeDetailsView next) { shown = std::move(next); });
            server.replyDetails({server.detailsInput.queryId, snapshot.sdkInstanceId, details});
            server.drain();
            QVERIFY(shown && shown->editor && shown->editor->vless && shown->editor->vless->xudp);
            ManualNodeInput input{"vless.invalid", 443, "A"};
            input.vless = shown->editor->vless;
            input.password = "e3ad4f94-d093-4f09-a89f-4a6ac2526ede";
            actions.preview(input);
            QVERIFY(!state.busy && !server.preview);
            QCOMPARE(state.error,
                     std::string(english ? "UDP forwarding is unavailable." : "UDP 转发不可用"));
            input.password.clear();
            input.edit = NodeEditTarget{2, 5, false};
            actions.preview(input);
            QVERIFY(!state.busy && !server.preview && !state.error.empty());
            input.vless->xudp = false;
            actions.preview(input);
            QVERIFY(server.input.validPayload() && server.input.source && state.error.empty());
            const auto* node = std::get_if<ManualVless>(&*server.input.source);
            QVERIFY(node && node->edit && node->edit->id == NodeId{2} && !node->options.xudp);
            actions.discard();
            QCOMPARE(server.writes, 0);
        }
    }

    void socks5QueriesKeepTheirProtocolForAnonymousAuthenticatedAndEditedNodes() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{5};
        snapshot.runtimeRevision = RuntimeRevision{4};
        snapshot.nodeGroups = {{GroupId{1}, "Local", {{NodeId{2}, "A", "SOCKS5"}}}};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView state;
        client.observeCatalog([&](CatalogView view) { state = std::move(view); });
        client.start([](ConnectionView) {});
        auto actions = client.catalogActions();
        server.drain();
        ManualNodeInput input{"socks.invalid", 1080, "A"};
        // 同样的匿名输入，旧版扁平字段只适用于 HTTP。
        actions.preview(input);
        QVERIFY(state.busy && !server.input.source && server.input.isManualHttp() &&
                server.input.host == input.host && server.input.port == input.port);
        actions.discard();
        input.passwordProtocol = PasswordViewProtocol::ShadowsocksAes128Gcm;
        actions.preview(input);
        QVERIFY(!state.busy && !state.error.empty());
        input.password = "fixture";
        actions.preview(input);
        QVERIFY(state.busy && server.input.source && server.input.validPayload() &&
                !server.input.isManualHttp());
        auto* ss = server.input.passwordFields();
        QVERIFY(ss && ss->username.empty() && ss->password == input.password &&
                ss->passwordProtocol == PasswordProtocol::ShadowsocksAes128Gcm);
        actions.discard();
        input.passwordProtocol = PasswordViewProtocol::TrojanTls;
        input.passwordTcpFastOpen = true;
        input.certificateName = "edge.example";
        actions.preview(input);
        QVERIFY(state.busy && server.input.source && server.input.validPayload() &&
                server.input.passwordFields() &&
                server.input.passwordFields()->passwordProtocol == PasswordProtocol::TrojanTls &&
                server.input.passwordFields()->certificateName == "edge.example" &&
                server.input.passwordFields()->tcpFastOpen);
        actions.discard();
        input.certificateName.clear();
        input.password.clear();
        input.passwordProtocol = PasswordViewProtocol::Http;
        actions.preview(input);
        QVERIFY(state.busy && server.input.source && server.input.validPayload() &&
                server.input.isManualHttp() && server.input.passwordFields()->tcpFastOpen);
        actions.discard();
        input.passwordTcpFastOpen = false;
        input.passwordProtocol = PasswordViewProtocol::Socks5;
        for (bool authenticated : {false, true}) {
            if (authenticated) {
                input.username = "demo";
                actions.preview(input);
                QVERIFY(!state.busy && !state.error.empty());
                input.password = "example";
            }
            actions.preview(input);
            const auto& request = server.input;
            QVERIFY(state.busy && request.host.empty() && request.port == 0 &&
                    request.validPayload() && !request.isManualHttp() && request.source);
            const auto* value = std::get_if<ManualPasswordNode>(&*request.source);
            QVERIFY(value && value->passwordProtocol == PasswordProtocol::Socks5 &&
                    value->username.empty() == !authenticated &&
                    value->password.empty() == !authenticated);
            actions.discard();
        }
        input.username.clear();
        input.password.clear();
        input.edit = NodeEditTarget{2, 5, true};
        actions.preview(input);
        QVERIFY(server.input.validPayload() && server.input.source);
        auto* edit = std::get_if<EditPasswordNode>(&*server.input.source);
        QVERIFY(edit && edit->nodeId == NodeId{2} && edit->revision == snapshot.catalogRevision &&
                edit->fields.passwordProtocol == PasswordProtocol::Socks5 && edit->favorite);
        actions.discard();
        input.vless = VlessViewOptions{};
        actions.preview(input);
        QVERIFY(!state.busy && !state.error.empty());
        input.vless.reset();
        input.passwordProtocol = static_cast<PasswordViewProtocol>(-1);
        actions.preview(input);
        QVERIFY(!state.busy && !state.error.empty());
        std::optional<NodeDetailsView> shown;
        NodeDetails details{
            snapshot.catalogRevision, GroupId{1}, "Local", {NodeId{2}, "A", "SOCKS5"}};
        details.editor =
            EditableEndpoint{"socks.invalid", 1080, true, {}, PasswordProtocol::Socks5};
        auto read = [&] {
            actions.requestDetails(2, [&](NodeDetailsView next) { shown = std::move(next); });
            server.replyDetails({server.detailsInput.queryId, snapshot.sdkInstanceId, details});
            server.drain();
        };
        read();
        QVERIFY(shown && shown->editor && shown->editor->authenticated &&
                shown->editor->passwordProtocol == PasswordViewProtocol::Socks5);
        shown.reset();
        details.editor->vless = VlessOptions{};
        read();
        QVERIFY(!shown && !state.error.empty());
        QCOMPARE(server.writes, 0);
    }

    void resyncConfirmsLostCancellationBeforePermittingManualRetry() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = snapshot.measurementAvailable = true;
        snapshot.catalogRevision = CatalogRevision{3};
        snapshot.runtimeRevision = RuntimeRevision{2};
        snapshot.nodeGroups = {{GroupId{1}, "Local", {{NodeId{2}, "A", "HTTP"}}}};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        auto actions = client.catalogActions();
        actions.testAll();
        const auto original = server.submitted;
        const auto plan = std::get<TestNodeLatency>(server.payload);
        snapshot.pendingRequestIds = {original};
        const auto sync = [&] {
            ++snapshot.eventSequence;
            server.publish({snapshot.sdkInstanceId, snapshot.eventSequence, ResyncRequired{}});
            server.drain();
        };
        sync();
        QVERIFY(view.measurementPending && view.canCancelMeasurement);
        QCOMPARE(server.resultQueries, 0);
        actions.cancelMeasurement();
        server.delayResult = true;
        sync();
        QVERIFY(view.measurementPending && !view.canCancelMeasurement);
        QCOMPARE(server.resultQueries, 1);
        RequestResult pending{original, RequestStatus::pending};
        pending.operationKind = OperationKind::testNodeLatency;
        pending.cancellable = true;
        pending.targetNodeIds = plan.nodeIds;
        pending.batchId = plan.batchId;
        server.pendingReplies.at(original.value)(pending);
        server.drain();
        QVERIFY(view.measurementPending && view.canCancelMeasurement);
        QCOMPARE(server.writes, 2);
        actions.cancelMeasurement();
        QCOMPARE(server.writes, 3);
        QVERIFY(std::get<CancelRequest>(server.payload).targetRequestId == original);
    }

    void recoveringPreferenceDoesNotStealMeasurementCancellation() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.measurementAvailable = true;
        snapshot.catalogRevision = CatalogRevision{4};
        snapshot.runtimeRevision = RuntimeRevision{2};
        snapshot.nodeGroups = {{GroupId{1}, "Local", {{NodeId{2}, "A", "HTTP"}}}};
        snapshot.preferences = DesktopPreferences{2, DesktopLanguage::English};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        auto actions = client.catalogActions();
        actions.testAll();
        const auto measurement = server.submitted;
        QVERIFY(view.measurementPending && view.canChangePreferences);
        QCOMPARE(view.nodes.at(0).latency, std::string("Testing"));
        ++snapshot.preferences->preferenceRevision;
        snapshot.preferences->language = DesktopLanguage::SimplifiedChinese;
        ++snapshot.eventSequence;
        DesktopEvent language{snapshot.sdkInstanceId, snapshot.eventSequence,
                              RuntimeStateReconciled{}};
        language.catalogRevision = snapshot.catalogRevision;
        language.runtimeRevision = snapshot.runtimeRevision;
        language.catalogSnapshot = std::make_shared<const DesktopSnapshot>(snapshot);
        server.publish(language);
        server.drain();
        QCOMPARE(view.nodes.at(0).latency, std::string("测试中"));
        actions.changeProbeMethod(ProbeChoice::Icmp);
        const auto preference = server.submitted;
        QVERIFY(preference != measurement && !view.canChangePreferences);
        actions.cancelMeasurement();
        QCOMPARE(server.writes, 3);
        QVERIFY(std::get<CancelRequest>(server.payload).targetRequestId == measurement);
        // 丢了两个可靠事件，重取同一快照。原批次取消和方法保存分开核实，不重放。
        RequestResult saved{preference, RequestStatus::succeeded};
        saved.operationKind = OperationKind::updateDesktopPreferences;
        saved.eventSequence = ++snapshot.eventSequence;
        RequestResult stopped{measurement, RequestStatus::cancelled};
        stopped.eventSequence = ++snapshot.eventSequence;
        snapshot.recentRequestResults = {saved, stopped};
        ++snapshot.preferences->preferenceRevision;
        snapshot.preferences->probeMethod = DesktopProbeMethod::Icmp;
        ++snapshot.eventSequence;
        server.publish({snapshot.sdkInstanceId, snapshot.eventSequence, ResyncRequired{}});
        server.drain();
        QVERIFY(!view.measurementPending && !view.busy && view.canChangePreferences);
        QVERIFY(!view.preferenceSaveUnconfirmed &&
                view.preferences->probeMethod == ProbeChoice::Icmp);
        QCOMPARE(server.writes, 3);
    }

    void changesOnlyTheConfirmedProbeMethodAndRejectsDelayedSnapshots() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.preferences = DesktopPreferences{3, DesktopLanguage::English};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        const auto submit = client.catalogActions().changeProbeMethod;
        QVERIFY(view.preferences && view.preferences->probeMethod == ProbeChoice::Tcp);
        submit(ProbeChoice::Tcp);
        submit(static_cast<ProbeChoice>(-1));
        QCOMPARE(server.writes, 0);
        submit(ProbeChoice::Icmp);
        submit(ProbeChoice::Http);
        QCOMPARE(server.writes, 1);
        const auto& update = std::get<UpdateDesktopPreferences>(server.payload);
        QCOMPARE(std::get<DesktopProbeMethod>(update.change), DesktopProbeMethod::Icmp);
        QCOMPARE(view.preferences->probeMethod, ProbeChoice::Tcp);
        RequestResult saved{server.submitted, RequestStatus::succeeded};
        saved.operationKind = OperationKind::updateDesktopPreferences;
        saved.eventSequence = ++snapshot.eventSequence;
        snapshot.recentRequestResults = {saved};
        snapshot.preferences->probeMethod = DesktopProbeMethod::Icmp;
        snapshot.preferences->preferenceRevision = 4;
        for (int pass = 0; pass < 2; ++pass) {
            ++snapshot.eventSequence;
            server.publish({snapshot.sdkInstanceId, snapshot.eventSequence, ResyncRequired{}});
            server.drain();
            QVERIFY(view.canChangePreferences && !view.preferenceSaveUnconfirmed);
            QCOMPARE(view.preferences->probeMethod, ProbeChoice::Icmp);
            snapshot.preferences = DesktopPreferences{3, DesktopLanguage::English};
        }
    }

    void unreadablePreferencesRevokeAuthorityUntilANonStaleSnapshotArrives() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.preferences = DesktopPreferences{4, DesktopLanguage::English};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        QVERIFY(view.canChangePreferences);
        auto resync = [&] {
            ++snapshot.eventSequence;
            server.publish({snapshot.sdkInstanceId, snapshot.eventSequence, ResyncRequired{}});
            server.drain();
        };
        const auto actions = client.catalogActions();
        actions.changeLogRetention(RetentionChoice::Days7);
        RequestResult success{server.submitted, RequestStatus::succeeded};
        success.operationKind = OperationKind::updateDesktopPreferences;
        success.eventSequence = ++snapshot.eventSequence;
        snapshot.recentRequestResults = {success};
        resync();
        QVERIFY(view.preferenceSaveUnconfirmed && !view.busy);
        snapshot.preferences->preferenceRevision = 5;
        snapshot.preferences->logRetention = static_cast<DesktopLogRetention>(99);
        resync();
        QVERIFY(!view.canChangePreferences && !view.preferences);
        actions.changeLogRetention(RetentionChoice::Days30);
        snapshot.preferences = DesktopPreferences{4, DesktopLanguage::English};
        resync();
        QVERIFY(!view.preferences);
        snapshot.preferences = DesktopPreferences{5, DesktopLanguage::SimplifiedChinese};
        resync();
        QVERIFY(view.preferences && view.preferenceSaveUnconfirmed);
        snapshot.preferences->preferenceRevision = 6;
        snapshot.preferences->logRetention = DesktopLogRetention::Days7;
        resync();
        QVERIFY(view.preferences && view.canChangePreferences && !view.preferenceSaveUnconfirmed);
        snapshot.preferences.reset();
        resync();
        QVERIFY(!view.preferences && !view.canChangePreferences);
        actions.changeLogRetention(RetentionChoice::Hours24);
        QCOMPARE(server.writes, 1);
    }

    void retentionIsAConfirmedSingleFieldWithoutCatalogWriteAuthority() {
        tests::DesktopProtocolDouble server;
        DesktopPreferences stored{10, DesktopLanguage::SimplifiedChinese};
        stored.logRetention = DesktopLogRetention::Days30;
        server.snapshot.preferences = stored;
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        QVERIFY(view.canChangePreferences && view.preferences);
        QCOMPARE(view.preferences->logRetention, RetentionChoice::Days30);
        const auto submit = client.catalogActions().changeLogRetention;
        submit(RetentionChoice::Days30);
        submit(static_cast<RetentionChoice>(-1));
        QCOMPARE(server.writes, 0);
        submit(RetentionChoice::Hours24);
        submit(RetentionChoice::Off);
        QCOMPARE(server.writes, 1);
        const auto& request = std::get<UpdateDesktopPreferences>(server.payload);
        QCOMPARE(request.expectedPreferenceRevision, 10u);
        QCOMPARE(std::get<DesktopLogRetention>(request.change), DesktopLogRetention::Hours24);
        QVERIFY(!view.canChangePreferences &&
                view.preferences->logRetention == RetentionChoice::Days30);
    }

    void preferenceSwitchesAreVersionedAndNeverOptimistic() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.preferences = DesktopPreferences{9, DesktopLanguage::English};
        snapshot.preferences->excludeRoute = true;
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        QVERIFY(view.preferences && view.canChangePreferences && view.preferences->excludeRoute);
        const auto actions = client.catalogActions();
        actions.changePreferenceSwitch(ui::presentation::PreferenceSwitch::ExcludeRoute, true);
        actions.changePreferenceSwitch(static_cast<ui::presentation::PreferenceSwitch>(77), true);
        QCOMPARE(server.writes, 0);
        actions.changePreferenceSwitch(ui::presentation::PreferenceSwitch::ExcludeRoute, false);
        actions.changePreferenceSwitch(ui::presentation::PreferenceSwitch::VpnReminder, true);
        QCOMPARE(server.writes, 1);
        const auto& request = std::get<UpdateDesktopPreferences>(server.payload);
        QCOMPARE(request.expectedPreferenceRevision, 9u);
        const auto& setting = std::get<SetPreferenceSwitch>(request.change);
        QCOMPARE(setting.target, contract::PreferenceSwitch::ExcludeRoute);
        QVERIFY(!setting.enabled && view.preferences->excludeRoute &&
                !view.preferences->vpnReminder);
        QVERIFY(!view.canChangePreferences);
    }
    void saveFrequencySubmitsOnlyOneSettingAtTheConfirmedRevision() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.preferences =
            DesktopPreferences{8, DesktopLanguage::English, DesktopUpdateFrequency::Daily,
                               DesktopUpdateFrequency::Weekly, DesktopUpdateFrequency::Manual};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        QVERIFY(view.preferences && view.canChangePreferences);
        QCOMPARE(view.preferences->profileUpdate, UpdateFrequency::Daily);
        const auto actions = client.catalogActions();
        actions.changeUpdateFrequency(ui::presentation::UpdateTarget::Subscriptions,
                                      UpdateFrequency::Weekly);
        QCOMPARE(server.writes, 0);
        actions.changeUpdateFrequency(ui::presentation::UpdateTarget::RegionDatabase,
                                      UpdateFrequency::Hours6);
        actions.changeUpdateFrequency(ui::presentation::UpdateTarget::Profiles,
                                      UpdateFrequency::Manual);
        QCOMPARE(server.writes, 1);
        const auto& request = std::get<UpdateDesktopPreferences>(server.payload);
        QCOMPARE(request.expectedPreferenceRevision, 8u);
        const auto& field = std::get<SetUpdateFrequency>(request.change);
        QCOMPARE(field.target, contract::UpdateTarget::RegionDatabase);
        QCOMPARE(field.frequency, DesktopUpdateFrequency::Hours6);
        QCOMPARE(view.preferences->regionDatabaseUpdate, UpdateFrequency::Manual);
        QVERIFY(!view.canChangePreferences);
    }
    void languageIsIndependentOfDisconnectedCatalogPermission() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{7};
        snapshot.runtimeRevision = RuntimeRevision{2};
        snapshot.connectionState = ConnectionState::on;
        snapshot.preferences = DesktopPreferences{3, DesktopLanguage::Default};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView view;
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        QVERIFY(!view.available && view.preferences && view.canChangePreferences);
        const auto actions = client.catalogActions();
        actions.changeLanguage(LanguageChoice::Default);
        QCOMPARE(server.writes, 0);
        actions.changeLanguage(LanguageChoice::English);
        actions.changeLanguage(LanguageChoice::SimplifiedChinese);
        QCOMPARE(server.writes, 1);
        const auto* update = std::get_if<UpdateDesktopPreferences>(&server.payload);
        QVERIFY(update && update->expectedPreferenceRevision == 3 &&
                std::get<DesktopLanguage>(update->change) == DesktopLanguage::English);
        QVERIFY(!view.canChangePreferences &&
                view.preferences->language == LanguageChoice::Default);
        RequestResult cancelled{server.submitted, RequestStatus::cancelled};
        cancelled.eventSequence = ++snapshot.eventSequence;
        DesktopEvent terminal{snapshot.sdkInstanceId, snapshot.eventSequence, cancelled};
        terminal.connectionState = ConnectionState::on;
        server.publish(terminal);
        server.drain();
        QVERIFY(view.preferenceSaveUnconfirmed && view.error.empty());
        snapshot.preferences = DesktopPreferences{4, DesktopLanguage::English};
        ++snapshot.eventSequence;
        DesktopEvent checked{snapshot.sdkInstanceId, snapshot.eventSequence,
                             RuntimeStateReconciled{}};
        checked.connectionState = ConnectionState::on;
        checked.catalogSnapshot = std::make_shared<const DesktopSnapshot>(snapshot);
        checked.catalogRevision = snapshot.catalogRevision;
        checked.runtimeRevision = snapshot.runtimeRevision;
        server.publish(checked);
        server.drain();
        QVERIFY(!view.preferenceSaveUnconfirmed &&
                view.preferences->language == LanguageChoice::English && !view.available);
        QCOMPARE(server.writes, 1);

        // 丢失两个相邻事件时，补同步快照同时交付原终态和更高偏好版本。
        actions.changeLanguage(LanguageChoice::SimplifiedChinese);
        QCOMPARE(server.writes, 2);
        RequestResult previous{server.submitted, RequestStatus::cancelled};
        previous.eventSequence = ++snapshot.eventSequence;
        snapshot.recentRequestResults = {previous};
        snapshot.preferences = DesktopPreferences{5, DesktopLanguage::SimplifiedChinese};
        ++snapshot.eventSequence;
        server.publish({snapshot.sdkInstanceId, snapshot.eventSequence, ResyncRequired{}});
        server.drain();
        QVERIFY(view.preferences && view.preferences->revision == 5 &&
                !view.preferenceSaveUnconfirmed && !view.busy);
        QCOMPARE(server.writes, 2);
    }

    void detailRepliesMatchOneInstanceVersionAndIdentity() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{5};
        snapshot.runtimeRevision = RuntimeRevision{4};
        snapshot.nodeGroups = {
            {GroupId{1}, "本地", {{NodeId{2}, "A", "HTTP"}, {NodeId{3}, "B", "HTTP"}}}};
        snapshot.selectedNodeId = NodeId{3};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView state;
        client.observeCatalog([&](CatalogView next) { state = std::move(next); });
        client.start([](ConnectionView) {});
        auto actions = client.catalogActions();
        server.drain();
        int opens = 0;
        auto show = [&](NodeDetailsView detail) {
            QCOMPARE(detail.id, 2u);
            QCOMPARE(detail.latency, std::string{"42 ms"});
            QVERIFY(detail.udpForwarding && !*detail.udpForwarding);
            QVERIFY(!detail.tcpFastOpen);
            ++opens;
        };
        NodeDetails details{
            CatalogRevision{5}, GroupId{1}, "本地", {NodeId{2}, "A", "HTTP", false, 42}, false, {}};
        actions.requestDetails(2, show);
        const auto earlier = server.detailsInput;
        auto late = server.replyDetails;
        QVERIFY(earlier.nodeId == NodeId{2} && earlier.catalogRevision == snapshot.catalogRevision);
        actions.cancelDetails();
        actions.requestDetails(2, show);
        late({earlier.queryId, snapshot.sdkInstanceId, details});
        server.drain();
        QCOMPARE(opens, 0);
        server.replyDetails({server.detailsInput.queryId, snapshot.sdkInstanceId, details});
        server.drain();
        QCOMPARE(opens, 1);
        actions.requestDetails(2, show);
        details.catalogRevision = CatalogRevision{4};
        server.replyDetails({server.detailsInput.queryId, snapshot.sdkInstanceId, details});
        server.drain();
        QCOMPARE(opens, 1);
        QVERIFY(!state.error.empty() && state.selected == 3);
        QCOMPARE(server.writes, 0);
    }

    void inheritedPreferenceFailureDoesNotRaiseCatalogError() {
        tests::DesktopProtocolDouble server;
        server.delayResult = true;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{2};
        snapshot.runtimeRevision = RuntimeRevision{2};
        snapshot.preferences = DesktopPreferences{4, DesktopLanguage::English};
        snapshot.pendingRequestIds = {RequestId{41}};
        CatalogView view;
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        client.observeCatalog([&](CatalogView next) { view = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        QVERIFY(view.busy);
        RequestResult failed{RequestId{41}, RequestStatus::failed};
        failed.operationKind = OperationKind::updateDesktopPreferences;
        failed.error = PublicError{"STATE.CONFLICT", "preferences",  false,
                                   "reload",         OperationId{6}, failed.requestId};
        QVERIFY(failed.validTerminal());
        server.pendingReplies.at(41)(failed);
        server.drain();
        QVERIFY(view.error.empty() && !view.busy && view.canChangePreferences);
        QVERIFY(view.preferences && view.preferences->revision == 4);
        QCOMPARE(server.writes, 0);
    }

    void newWindowTracksTwoRequestsByIdAndIgnoresLateQuery() {
        tests::DesktopProtocolDouble server;
        server.delayResult = true;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{2};
        snapshot.runtimeRevision = RuntimeRevision{2};
        snapshot.pendingRequestIds = {RequestId{41}, RequestId{42}};
        snapshot.selectedNodeId = NodeId{7};
        CatalogView state;
        {
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(task); });
            client.observeCatalog([&](CatalogView next) { state = std::move(next); });
            client.start([](ConnectionView) {});
            server.drain();
            QCOMPARE(server.resultQueries, 2);
            QVERIFY(state.busy);
            client.catalogActions().select(9);
            QCOMPARE(server.writes, 0);
            auto late = server.pendingReplies.at(41);
            RequestResult waiting{RequestId{42}, RequestStatus::pending};
            waiting.operationKind = OperationKind::selectNode;
            waiting.targetNodeId = NodeId{9};
            server.pendingReplies.at(42)(waiting);
            server.drain();
            QCOMPARE(server.activeResultQueries, 1);
            RequestResult completed{RequestId{41}, RequestStatus::cancelled};
            completed.eventSequence = 40;
            server.publish({snapshot.sdkInstanceId, 40, completed});
            server.drain();
            QCOMPARE(server.activeResultQueries, 0);
            QVERIFY(state.busy);
            completed.requestId = RequestId{42};
            completed.eventSequence = 41;
            server.publish({snapshot.sdkInstanceId, 41, completed});
            late({RequestId{41}, RequestStatus::pending});
            server.drain();
            QVERIFY(!state.busy && state.selected == 7);
        }
        QCOMPARE(server.released, 1);
        QCOMPARE(server.activeResultQueries, 0);
        QCOMPARE(server.writes, 0);
    }

    void replacedInstanceInvalidatesInheritedPendingResultsAndOldStream() {
        tests::DesktopProtocolDouble server;
        server.delayResult = true;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{2};
        snapshot.runtimeRevision = RuntimeRevision{2};
        snapshot.pendingRequestIds = {RequestId{50}};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView state;
        client.observeCatalog([&](CatalogView next) { state = std::move(next); });
        client.start([](ConnectionView) {});
        server.drain();
        QVERIFY(state.busy && server.activeResultQueries == 1);
        auto old = server.publish;
        const auto instance = snapshot.sdkInstanceId;
        snapshot.sdkInstanceId = SdkInstanceId{92};
        snapshot.pendingRequestIds.clear();
        snapshot.selectedNodeId = NodeId{12};
        old({instance, 40, ResyncRequired{}});
        server.drain();
        old({instance, 40, ResyncRequired{}});
        server.pendingReplies.at(50)({RequestId{50}, RequestStatus::expired});
        server.drain();
        QCOMPARE(server.snapshots, 2);
        QCOMPARE(server.activeResultQueries, 0);
        QVERIFY(!state.busy && state.selected == 12);
        QCOMPARE(server.writes, 0);
    }

    void cancelledPreviewCannotReplaceAnotherOrSurviveWindow() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{4};
        snapshot.runtimeRevision = RuntimeRevision{3};
        CatalogView state;
        CatalogActions actions;
        {
            SdkClient client(server, server, server,
                             [&](auto task) { server.queue.push_back(task); });
            client.observeCatalog([&](CatalogView view) { state = std::move(view); });
            client.start([](ConnectionView) {});
            actions = client.catalogActions();
            server.drain();
            QVERIFY(state.available);
            QVERIFY(state.routingAvailable && state.routing.showLayout);
            QVERIFY(!state.routing.fallback && state.routing.choices.empty());
            actions.preview({"one.example", 8080, "one"});
            QVERIFY(state.busy);
            server.preview({server.input.queryId, snapshot.sdkInstanceId,
                            ImportPreview{PreviewToken{4}, "one"}});
            actions.discard();
            QCOMPARE(server.cancellations, 1);
            actions.preview({"two.example", 8081, "two"});
            server.preview({server.input.queryId, snapshot.sdkInstanceId,
                            ImportPreview{PreviewToken{5}, "two"}});
            server.drain();
            QCOMPARE(server.writes, 1);
            QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token.value, 4u);
            QVERIFY(!state.busy && state.previewName == "two");
        }
        QCOMPARE(server.writes, 2);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token.value, 5u);
        actions.confirm();
        actions.select(15);
        actions.clear({});
        QCOMPARE(server.writes, 2);
    }

    void newerCatalogInvalidatesConfirmation() {
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{1};
        snapshot.runtimeRevision = RuntimeRevision{1};
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        CatalogView state;
        client.observeCatalog([&](CatalogView view) { state = std::move(view); });
        client.start([](ConnectionView) {});
        auto actions = client.catalogActions();
        server.drain();
        actions.preview({"one.example", 80, "one"});
        server.preview(
            {server.input.queryId, snapshot.sdkInstanceId, ImportPreview{PreviewToken{7}, "one"}});
        server.drain();
        QVERIFY(state.previewName.has_value());
        snapshot.catalogRevision = CatalogRevision{2};
        ++snapshot.eventSequence;
        DesktopEvent event{snapshot.sdkInstanceId, snapshot.eventSequence,
                           RuntimeStateReconciled{}};
        event.catalogSnapshot = std::make_shared<const DesktopSnapshot>(snapshot);
        event.catalogRevision = snapshot.catalogRevision;
        event.runtimeRevision = snapshot.runtimeRevision;
        server.publish(event);
        server.drain();
        QVERIFY(!state.previewName && !state.error.empty());
        actions.confirm();
        QCOMPARE(server.writes, 1);
        QCOMPARE(std::get<ReleaseImportPreview>(server.payload).token.value, 7u);
    }

    void oldWindowCannotReceive() {
        tests::DesktopProtocolDouble server;
        int notifications = 0;
        {
            SdkClient client(server, server, server, [&](auto t) { server.queue.push_back(t); });
            client.start([&](auto) { ++notifications; });
            QVERIFY(!client.requestDisconnect());
        }
        server.drain();
        QCOMPARE(notifications, 1);
        QVERIFY(!server.publish);
    }

    void unsupportedVersion() {
        tests::DesktopProtocolDouble server;
        server.snapshot.protocolVersion.major = 9;
        SdkClient client(server, server, server, [&](auto t) { server.queue.push_back(t); });
        ConnectionView observed;
        client.start([&](auto view) { observed = view; });
        server.drain();
        QVERIFY(observed.sync == SyncState::Incompatible);
        QVERIFY(!client.requestDisconnect());
        QCOMPARE(server.writes, 0);
    }

    void coalescesGapAndDropsStaleDelivery() {
        tests::DesktopProtocolDouble server;
        server.snapshot.catalogAvailable = true;
        server.snapshot.catalogRevision = CatalogRevision{2};
        server.snapshot.runtimeRevision = RuntimeRevision{2};
        SdkClient client(server, server, server, [&](auto t) { server.queue.push_back(t); });
        ConnectionView observed;
        client.start([&](auto view) { observed = view; });
        server.drain();
        std::vector<bool> visibility;
        client.observeCatalog([&](CatalogView view) {
            QCOMPARE(view.routingAvailable, view.available);
            QCOMPARE(view.routing.showLayout, view.available);
            visibility.push_back(view.routingAvailable);
        });
        QCOMPARE(observed.sequence, 39u);
        auto old = server.publish;
        auto id = server.snapshot.sdkInstanceId;
        server.snapshot.eventSequence = 42;
        old({id, 41, contract::RequestResult{}});
        old({id, 41, contract::RequestResult{}});
        server.drain();
        old({id, 43, contract::RequestResult{}});
        server.drain();
        QCOMPARE(server.released, 1);
        QCOMPARE(server.snapshots, 2);
        QCOMPARE(observed.sequence, 42u);
        QVERIFY(visibility.size() >= 3 && visibility.front() && visibility.back());
        QVERIFY(std::ranges::find(visibility, false) != visibility.end());
    }
};

QTEST_GUILESS_MAIN(ClientSyncTests)
#include "sdk-client.unit-tests.moc"
