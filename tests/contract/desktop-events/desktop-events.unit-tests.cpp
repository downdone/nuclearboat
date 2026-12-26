// U14-1 至 U14-5 · 独立快照与释放权。CTest 无窗口运行。
#include "desktop-events.hpp"

#include <QtTest/QTest>

#include <memory>
#include <type_traits>
#include <utility>

using namespace nuclearboat::contract;

template <class T>
concept HasEndpoint = requires(T value) { value.host; };
template <class T>
concept HasToken = requires(T value) { value.token; };
template <class T>
concept HasRules = requires(T value) { value.rules; };

class DesktopEventsTest : public QObject {
    Q_OBJECT
private slots:
    void missingAndUnknownNetworkFactsRemainDistinctFromOffline() {
        DesktopSnapshot state{SdkInstanceId{1}};
        QVERIFY(!state.networkStatus);
        state.networkStatus = NetworkAvailability::unknown;
        const auto observed = state;
        state.networkStatus = NetworkAvailability::offline;
        const auto offline = state;
        state.networkStatus = NetworkAvailability::online;
        QVERIFY(observed.networkStatus && observed.networkStatus == NetworkAvailability::unknown &&
                offline.networkStatus == NetworkAvailability::offline &&
                state.networkStatus == NetworkAvailability::online);
        QVERIFY(!state.connectionEnabled && !state.runtimeGeneration && !state.activeNodeId);
    }

    void earlyResumeResultNeverCarriesAnAlternateTarget() {
        RequestResult resume{RequestId{8}, RequestStatus::pending, OperationKind::resumeConnection};
        QVERIFY(resume.validPending());
        resume.targetNodeId = NodeId{2};
        QVERIFY(!resume.validPending());
        resume.status = RequestStatus::succeeded;
        QVERIFY(!resume.validTerminal());
        resume.targetNodeId.reset();
        resume.targetRouteMode = RouteMode::direct;
        QVERIFY(!resume.validTerminal());
        resume.targetRouteMode.reset();
        QVERIFY(resume.validTerminal());
    }

    void pausedSnapshotRequiresAnIdentifiedScheduleAndNoRunningService() {
        DesktopSnapshot paused{SdkInstanceId{2}};
        QVERIFY(paused.validPause());
        paused.connectionState = ConnectionState::paused;
        paused.connectionEnabled = true;
        paused.selectedNodeId = NodeId{9};
        paused.resumeAtUtc = 1800000300000;
        QVERIFY(!paused.validPause());
        paused.pauseId = 8;
        QVERIFY(paused.validPause());
        const auto rejects = [&](auto member, auto value) {
            auto invalid = paused;
            invalid.*member = value;
            return !invalid.validPause();
        };
        QVERIFY(rejects(&DesktopSnapshot::resumeAtUtc, 0u));
        QVERIFY(rejects(&DesktopSnapshot::connectionEnabled, false));
        QVERIFY(rejects(&DesktopSnapshot::connectionState, ConnectionState::on));
        QVERIFY(rejects(&DesktopSnapshot::selectedNodeId, std::nullopt));
        QVERIFY(rejects(&DesktopSnapshot::selectedNodeId, NodeId{}));
        QVERIFY(rejects(&DesktopSnapshot::runtimeGeneration, RuntimeGeneration{1}));
        QVERIFY(rejects(&DesktopSnapshot::activeNodeId, NodeId{9}));
        QVERIFY(rejects(&DesktopSnapshot::interruptedNodeId, NodeId{9}));
        QVERIFY(rejects(&DesktopSnapshot::connectedAtUnixMs, 1u));
        QVERIFY(rejects(&DesktopSnapshot::proxyLeaseState, ProxyLeaseState::unknown));

        RequestResult request{RequestId{2}, RequestStatus::pending, OperationKind::pauseConnection};
        QVERIFY(request.validPending());
        request.targetNodeId = NodeId{9};
        QVERIFY(!request.validPending());
        request.status = RequestStatus::succeeded;
        QVERIFY(!request.validTerminal());
        request.targetNodeId.reset();
        QVERIFY(request.validTerminal());
    }

    void fallbackResultCannotCarryAWiderScopeOrRoutingMode() {
        RequestResult result{RequestId{9}, RequestStatus::pending,
                             OperationKind::setFallbackPolicy};
        QVERIFY(!result.validPending());
        result.targetFallbackEnabled = false;
        QVERIFY(result.validPending());
        result.targetFallbackGroupId = GroupId{2};
        QVERIFY(!result.validPending());
        result.targetFallbackEnabled = true;
        QVERIFY(result.validPending());
        result.targetRouteMode = RouteMode::direct;
        QVERIFY(!result.validPending());
    }

    void sceneEditIsNotASelection() {
        RequestResult result{RequestId{2}, RequestStatus::pending,
                             OperationKind::setSceneRouteMode};
        result.targetSceneId = SceneId::office;
        result.targetRouteMode = RouteMode::direct;
        QVERIFY(result.validPending());
        result.targetRouteMode = RouteMode::scene;
        QVERIFY(!result.validPending());
        result.operationKind = OperationKind::setRouteMode;
        QVERIFY(result.validPending());
        result.targetSceneId = static_cast<SceneId>(42);
        QVERIFY(!result.validPending());
    }

    void routeModeRequiresAnIndependentTarget() {
        RequestResult result{RequestId{3}, RequestStatus::pending, OperationKind::setRouteMode};
        QVERIFY(!result.validPending());
        result.targetRouteMode = RouteMode::proxy;
        QVERIFY(result.validPending());
        result.targetProfileId = 1;
        QVERIFY(!result.validPending());
        result.targetProfileId.reset();
        result.targetRouteMode = RouteMode::direct;
        QVERIFY(result.validPending());
        result.targetRouteMode = RouteMode::scene;
        QVERIFY(!result.validPending());
    }

    void defaultChangeReportsOnlyItsTargetProfile() {
        RequestResult result{RequestId{3}, RequestStatus::pending,
                             OperationKind::setDefaultRoutingProfile};
        QVERIFY(!result.validPending());
        result.targetProfileId = 7;
        QVERIFY(result.validPending());
        result.status = RequestStatus::succeeded;
        result.eventSequence = 1;
        QVERIFY(result.validTerminal());
        result.targetProfileId = 0;
        QVERIFY(!result.validTerminal());
    }

    void activationRequiresOneProfileWithoutOtherTargets() {
        RequestResult pending{RequestId{7}, RequestStatus::pending,
                              OperationKind::activateRoutingProfile};
        QVERIFY(!pending.validPending());
        pending.targetProfileId = 2;
        QVERIFY(pending.validPending());
        pending.status = RequestStatus::succeeded;
        pending.eventSequence = 7;
        QVERIFY(pending.validTerminal());
        pending.targetNodeId = NodeId{2};
        QVERIFY(!pending.validTerminal());
        pending.targetNodeId.reset();
        pending.operationKind = OperationKind::commitImport;
        QVERIFY(!pending.validTerminal());
    }

    void routingProfileSnapshotOwnsOnlyLabelsTimesAndSizes() {
        static_assert(!HasRules<RoutingProfileSummary> && !HasToken<RoutingProfileSummary>);
        DesktopSnapshot snapshot;
        QVERIFY(snapshot.routingProfiles.empty() && !snapshot.defaultRoutingProfileId &&
                !snapshot.activeRoutingProfileId);
        snapshot.routingProfiles = {{1, "default.conf", 0, 11}, {2, "Work.conf", 1711111111, 20}};
        snapshot.defaultRoutingProfileId = 1;
        snapshot.activeRoutingProfileId = 1;
        const auto frozen = snapshot;
        snapshot.routingProfiles[1].displayName = "changed.conf";
        snapshot.defaultRoutingProfileId = 2;
        const auto& [id, name, time, bytes] = frozen.routingProfiles[1];
        QVERIFY(id == 2 && name == "Work.conf" && time == 1711111111 && bytes == 20);
        QVERIFY(frozen.defaultRoutingProfileId == 1 && frozen.activeRoutingProfileId == 1 &&
                snapshot.defaultRoutingProfileId == 2 && snapshot.activeRoutingProfileId == 1);
    }

    void probeMethodIsAConfirmedPreferenceNotAnAvailabilityClaim() {
        DesktopSnapshot snapshot;
        QVERIFY(!snapshot.preferences);
        snapshot.preferences = DesktopPreferences{2, DesktopLanguage::English};
        QCOMPARE(snapshot.preferences->probeMethod, DesktopProbeMethod::Tcp);
        snapshot.preferences->probeMethod = DesktopProbeMethod::Http;
        const auto frozen = snapshot;
        snapshot.preferences->probeMethod = static_cast<DesktopProbeMethod>(-1);
        QVERIFY(!snapshot.preferences->valid());
        QVERIFY(frozen.preferences->valid() && !frozen.measurementAvailable &&
                frozen.preferences->probeMethod == DesktopProbeMethod::Http);
    }

    void retentionDistinguishesOffFromUnavailable() {
        DesktopSnapshot snapshot;
        QVERIFY(!snapshot.preferences);
        snapshot.preferences = DesktopPreferences{1, DesktopLanguage::English};
        QVERIFY(snapshot.preferences->valid() &&
                snapshot.preferences->logRetention == DesktopLogRetention::Off);
        snapshot.preferences->logRetention = static_cast<DesktopLogRetention>(-1);
        QVERIFY(!snapshot.preferences->valid());
    }

    void preferenceSwitchesBelongToTheConfirmedSnapshot() {
        DesktopSnapshot snapshot;
        QVERIFY(!snapshot.preferences);
        snapshot.preferences = DesktopPreferences{1, DesktopLanguage::English};
        const auto frozen = snapshot;
        snapshot.preferences->vpnReminder = true;
        snapshot.preferences->gentlePolicy = false;
        snapshot.preferences->excludeRoute = true;
        QVERIFY(!frozen.preferences->vpnReminder && frozen.preferences->gentlePolicy &&
                !frozen.preferences->excludeRoute);
        QVERIFY(frozen.preferences != snapshot.preferences);
    }

    void preferencesRequireACompleteValidProjection() {
        DesktopPreferences settings{1, DesktopLanguage::English};
        QVERIFY(settings.valid());
        for (auto* value : {&settings.profileUpdate, &settings.subscriptionUpdate,
                            &settings.regionDatabaseUpdate}) {
            *value = static_cast<DesktopUpdateFrequency>(4);
            QVERIFY(!settings.valid());
            *value = DesktopUpdateFrequency::Weekly;
            QVERIFY(settings.valid());
        }
        settings.preferenceRevision = 0;
        QVERIFY(!settings.valid());
    }

    // U14-2 · 逐项绑定公开字段，新增成员必须先复核脱敏范围。旧样本省略可选字段。
    void telemetrySeparatesMissingDataFromValidIdleRates() {
        SubscribeToTelemetry request{SdkInstanceId{7}, RuntimeGeneration{8}};
        QVERIFY(request.valid());
        ConnectionRateSample update{request.sdkInstanceId, request.runtimeGeneration, 3};
        QVERIFY(!update.rates);
        update.rates = TrafficRates{0, 0};
        const auto& [instance, generation, sample, rates] = update;
        QVERIFY(instance == request.sdkInstanceId && generation == request.runtimeGeneration);
        QVERIFY(sample == 3 && rates && !rates->downloadBytesPerSecond &&
                !rates->uploadBytesPerSecond);
        request.protocolVersion = {2, 0};
        QVERIFY(!request.valid());
    }

    void singleRefreshRequiresExactlyItsOwnGroupResult() {
        RequestResult result{RequestId{4}, RequestStatus::succeeded,
                             OperationKind::refreshNodeSubscription};
        result.targetSubscriptionId = SubscriptionId{2};
        QVERIFY(!result.validTerminal());
        result.refreshResults.push_back({SubscriptionId{3}, RefreshStatus::succeeded});
        QVERIFY(!result.validTerminal());
        result.refreshResults.front().subscriptionId = SubscriptionId{2};
        QVERIFY(result.validTerminal());
        result.refreshResults.push_back(result.refreshResults.front());
        QVERIFY(!result.validTerminal());
    }

    void publicSnapshotResultAndErrorOnlyExposeReviewedFields() {
        const DesktopSnapshot snapshot{SdkInstanceId{1}, 8};
        const auto& [instance, sequence, version, catalog, runtime, generation, enabled, connection,
                     lease, selected, active, groups, pending, recent, available, verification,
                     measurement, preferences, profiles, defaultProfile, activeProfile, canConnect,
                     connectedAt, route, canSwitch, canAppend, canSubscribe, canRefresh,
                     canActivate, scene, mappings, interrupted, fallback, scope, pauseId,
                     resumeAtUtc, networkStatus, onlineMeasurement] = snapshot;
        QVERIFY(!onlineMeasurement);
        QVERIFY(!networkStatus);
        QVERIFY(!pauseId && !resumeAtUtc);
        QVERIFY(!fallback && !scope);
        QVERIFY(!interrupted);
        QVERIFY(!scene && std::ranges::all_of(
                              mappings, [](auto item) { return item == RouteMode::profile; }));
        QVERIFY(!canConnect && !connectedAt && route == RouteMode::profile && !canSwitch &&
                !canAppend && !canSubscribe && !canRefresh && !canActivate);
        QVERIFY(profiles.empty() && !defaultProfile && !activeProfile);
        QVERIFY(instance == SdkInstanceId{1} && sequence == 8 && version.supported());
        QVERIFY(!catalog.valid() && !runtime.valid() && !generation);
        QVERIFY(!enabled && connection == ConnectionState::off && lease == ProxyLeaseState::none);
        QVERIFY(!selected && !active && groups.empty() && pending.empty() && recent.empty());
        QVERIFY(!available && !verification && !measurement && !preferences);

        const RequestResult terminal{RequestId{2}, RequestStatus::succeeded};
        const auto& [request, status, kind, cancellable, error, event, operation, target, batch,
                     subscription, targets, refreshResults, nodeListExport, profileId, modeTarget,
                     sceneTarget, targetFallback, targetGroup, clearedLogs] = terminal;
        QVERIFY(!targetFallback && !targetGroup && !clearedLogs);
        QVERIFY(request == RequestId{2} && status == RequestStatus::succeeded);
        QVERIFY(!kind && !cancellable && !error && !event && !operation && !target);
        QVERIFY(!batch && !subscription && targets.empty() && refreshResults.empty() &&
                !nodeListExport && !profileId && !modeTarget && !sceneTarget);

        PublicError failure{"INPUT.INVALID", "validate", false, "reload", OperationId{3}};
        const auto& [code, stage, retryable, action, operationId, requestId] = failure;
        QVERIFY(failure.valid() && !requestId && operationId == OperationId{3});
        QVERIFY(code == "INPUT.INVALID" && stage == "validate" && !retryable && action == "reload");
        failure.requestId = RequestId{};
        QVERIFY(!failure.valid());
        failure.requestId = request;
        QVERIFY(failure.valid());
        failure.operationId = {};
        QVERIFY(!failure.valid());
    }

    void clearActivityRequiresAnExactCountOnlyOnSuccess() {
        RequestResult result{RequestId{3}, RequestStatus::pending,
                             OperationKind::clearActivityLogs};
        QVERIFY(result.validPending());
        result.clearedLogCount = 0;
        QVERIFY(!result.validPending());
        result.status = RequestStatus::succeeded;
        QVERIFY(result.validTerminal());
        result.clearedLogCount = 14;
        QVERIFY(result.validTerminal());
        result.targetNodeId = NodeId{7};
        QVERIFY(!result.validTerminal());
        result.targetNodeId.reset();
        result.operationKind = OperationKind::clearAllNodes;
        QVERIFY(!result.validTerminal());
        result.operationKind = OperationKind::clearActivityLogs;
        result.clearedLogCount.reset();
        QVERIFY(!result.validTerminal());
        result.status = RequestStatus::cancelled;
        QVERIFY(result.validTerminal());
        result.clearedLogCount = 0;
        QVERIFY(!result.validTerminal());
        result.status = RequestStatus::failed;
        result.error = PublicError{"SERVICE.UNAVAILABLE", "clearActivity", false, "reload",
                                   OperationId{4},        result.requestId};
        QVERIFY(!result.validTerminal());
        result.clearedLogCount.reset();
        QVERIFY(result.validTerminal());
    }

    void exportSummaryOnlyAppearsOnSuccessfulExport() {
        RequestResult result{RequestId{3}, RequestStatus::pending, OperationKind::exportNodeList};
        QVERIFY(result.validPending());
        result.nodeListExport = NodeListExportSummary{1, 52};
        const auto [count, bytes] = *result.nodeListExport;
        QVERIFY(count == 1 && bytes == 52);
        QVERIFY(!result.validPending());
        result.status = RequestStatus::succeeded;
        QVERIFY(result.validTerminal());
        result.nodeListExport = NodeListExportSummary{500, 1024 * 1024};
        QVERIFY(result.validTerminal());
        result.targetNodeId = NodeId{7};
        QVERIFY(!result.validTerminal());
        result.targetNodeId.reset();
        for (auto invalid :
             {NodeListExportSummary{0, 52}, NodeListExportSummary{501, 52},
              NodeListExportSummary{1, 0}, NodeListExportSummary{1, 1024 * 1024 + 1}}) {
            result.nodeListExport = invalid;
            QVERIFY(!result.validTerminal());
        }
        result.nodeListExport.reset();
        QVERIFY(!result.validTerminal());
        result.nodeListExport = NodeListExportSummary{1, 52};
        result.operationKind = OperationKind::commitImport;
        QVERIFY(!result.validTerminal());
        result.operationKind = OperationKind::exportNodeList;
        result.status = RequestStatus::cancelled;
        QVERIFY(!result.validTerminal());
        result.status = RequestStatus::failed;
        result.error = PublicError{"SERVICE.UNAVAILABLE", "export",        false, "verify",
                                   OperationId{4},        result.requestId};
        QVERIFY(!result.validTerminal());
        result.nodeListExport.reset();
        QVERIFY(result.validTerminal());
    }

    void immutableCatalogEventExcludesEndpointAndGrant() {
        static_assert(!HasEndpoint<NodeSummary> && !HasEndpoint<DesktopSnapshot>);
        static_assert(!HasToken<RequestResult> && !HasToken<DesktopSnapshot>);
        DesktopSnapshot source{SdkInstanceId{1}, 5};
        source.catalogAvailable = true;
        source.catalogRevision = CatalogRevision{2};
        source.selectedNodeId = NodeId{2};
        source.nodeGroups.push_back({GroupId{1}, "本地", {{NodeId{2}, "A", "HTTP", true}}});
        DesktopEvent event{source.sdkInstanceId, 5, RequestResult{RequestId{8}}};
        event.catalogSnapshot = std::make_shared<const DesktopSnapshot>(source);
        source.nodeGroups.clear();
        const auto& frozen = *event.catalogSnapshot;
        QVERIFY(frozen.catalogAvailable && frozen.nodeGroups.size() == 1);
        const auto& [groupId, groupName, nodes, subscription, refresh, updatedAtUtc] =
            frozen.nodeGroups.front();
        QVERIFY(!subscription && !refresh && !updatedAtUtc);
        QVERIFY(groupId == GroupId{1} && groupName == "本地" && nodes.size() == 1);
        const auto& [nodeId, displayName, protocol, favorite, latency, failure] = nodes.front();
        QVERIFY(!latency && !failure);
        QVERIFY(nodeId == NodeId{2} && displayName == "A" && protocol == "HTTP" && favorite);
        QVERIFY(frozen.selectedNodeId == nodeId && !frozen.activeNodeId);
        QCOMPARE(frozen.eventSequence, event.eventSequence);
    }

    void eachLeaseReleasesOnce() {
        static_assert(!std::is_copy_constructible_v<Subscription>);
        int released = 0;
        {
            Subscription first{[&] { ++released; }};
            Subscription second{[&] { ++released; }};
            second = std::move(first);
            QCOMPARE(released, 1);
            first.release();
            second.release();
            second.release();
        }
        QCOMPARE(released, 2);
    }

    void previousSnapshotOwnsItsPendingIds() {
        DesktopSnapshot previous;
        DesktopSnapshot next;
        {
            DesktopSnapshot current{SdkInstanceId{1}, 7};
            current.runtimeGeneration = RuntimeGeneration{8};
            current.runtimeRevision = RuntimeRevision{5};
            current.pendingRequestIds.emplace_back(9);
            current.recentRequestResults.push_back({RequestId{8}, RequestStatus::cancelled});
            previous = current;
            current.pendingRequestIds.clear();
            current.recentRequestResults.front() = {RequestId{9}, RequestStatus::succeeded};
            current.runtimeRevision = RuntimeRevision{6};
            current.eventSequence++;
            next = current;
        }
        QVERIFY(previous.sdkInstanceId == next.sdkInstanceId &&
                next.sdkInstanceId == SdkInstanceId{1});
        QVERIFY(previous.runtimeGeneration == next.runtimeGeneration &&
                next.runtimeGeneration == RuntimeGeneration{8});
        QVERIFY(previous.recentRequestResults.front().requestId == RequestId{8});
        QVERIFY(next.recentRequestResults.front().requestId == RequestId{9});
        QVERIFY(next.pendingRequestIds.empty() && next.runtimeRevision == RuntimeRevision{6});
        QCOMPARE(next.eventSequence, 8u);
        QCOMPARE(previous.pendingRequestIds.at(0).value, 9u);
        QCOMPARE(previous.runtimeRevision.value, 5u);
        QCOMPARE(previous.eventSequence, 7u);
        PublicError failure{"RUNTIME.UNCONFIRMED", "stop", true, "retry", {}};
        QVERIFY(!failure.valid());
        failure.operationId = OperationId{1};
        QVERIFY(failure.valid() && !failure.requestId);
    }

    void pendingBatchPreservesOnlyItsOwnTargets() {
        RequestResult pending{RequestId{9}, RequestStatus::pending, OperationKind::testNodeLatency,
                              true};
        pending.batchId = BatchId{2};
        QVERIFY(!pending.validPending());
        pending.targetNodeIds = {NodeId{7}, NodeId{8}};
        QVERIFY(pending.validPending());
        auto copy = pending;
        pending.targetNodeIds.clear();
        pending.cancellable = false;
        pending.operationKind = OperationKind::refreshAllNodeSubscriptions;
        QVERIFY(pending.validPending() && copy.validPending());
        QVERIFY(copy.cancellable && copy.targetNodeIds.size() == 2);
        pending.targetSubscriptionId = SubscriptionId{1};
        QVERIFY(!pending.validPending());
        pending.operationKind = OperationKind::refreshNodeSubscription;
        pending.batchId.reset();
        QVERIFY(pending.validPending());
        pending.targetSubscriptionId.reset();
        QVERIFY(!pending.validPending());
        pending.operationKind = static_cast<OperationKind>(-1);
        QVERIFY(!pending.validPending());
        pending.operationKind = OperationKind::selectNode;
        QVERIFY(!pending.validPending());
        pending.targetNodeId = NodeId{1};
        QVERIFY(pending.validPending());
        pending.operationKind = OperationKind::exportNodeList;
        QVERIFY(!pending.validPending());
    }
};

QTEST_APPLESS_MAIN(DesktopEventsTest)
#include "desktop-events.unit-tests.moc"
