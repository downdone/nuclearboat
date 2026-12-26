// I5-1 至 I5-7 · 仅组合公开消息，核对身份、授权与逐源事实。
#include "desktop-commands.hpp"
#include "desktop-events.hpp"
#include "desktop-queries.hpp"

#include <QtTest/QTest>

#include <type_traits>
#include <variant>

using namespace nuclearboat::contract;

class ContractIntegrationTest : public QObject {
    Q_OBJECT
private slots:
    void localTrafficRangesCarryIndependentSnapshotsAndQueryIdentities() {
        const DesktopSnapshot snapshot{SdkInstanceId{5}, 42};
        const GetTrafficStats today{QueryId{1}, snapshot.sdkInstanceId, TrafficRange::today};
        const GetTrafficStats week{QueryId{2}, snapshot.sdkInstanceId, TrafficRange::lastSevenDays};
        QVERIFY(today.validEnvelope() && week.validEnvelope());
        TrafficStats hours{today.range, true, 2392, 8, 7, 11};
        hours.buckets.resize(24);
        hours.buckets[0].gap = true;
        hours.buckets[23] = {7, 11, true, false};
        TrafficStats days{week.range, true, hours.startUtcHour - 6 * 24, 8, 107, 13};
        days.buckets.resize(7);
        days.buckets[5] = {100, 2, true, false};
        days.buckets[6] = {hours.uploadBytes, hours.downloadBytes, true, true};
        const TrafficStatsReply recent{week.queryId, week.sdkInstanceId, days};
        const TrafficStatsReply earlier{today.queryId, today.sdkInstanceId, hours};
        days.buckets.clear();
        hours.buckets.clear();
        const auto& seven = std::get<TrafficStats>(recent.result);
        const auto& one = std::get<TrafficStats>(earlier.result);
        QVERIFY(seven.valid() && one.valid() && recent.queryId != earlier.queryId &&
                recent.sdkInstanceId == earlier.sdkInstanceId);
        QVERIFY(seven.range == week.range && one.range == today.range &&
                seven.startUtcHour + 6 * 24 == one.startUtcHour);
        QVERIFY(seven.buckets.back().measured && seven.buckets.back().gap &&
                seven.buckets.back().uploadBytes == one.uploadBytes &&
                seven.buckets.back().downloadBytes == one.downloadBytes);
        const TrafficStatsReply failed{
            week.queryId, week.sdkInstanceId,
            PublicError{"SERVICE.UNAVAILABLE", "traffic", false, "reload", OperationId{3}}};
        QVERIFY(!std::holds_alternative<TrafficStats>(failed.result) &&
                std::get<PublicError>(failed.result).valid());
    }

    void activityGrantTravelsOnlyFromTheReadPageToTheClearCommand() {
        const SdkInstanceId sdk{4};
        const ActivityLogPage page{LogCategory::dns,
                                   true,
                                   {{1700000000000, ActivityResult::resolved, 8}},
                                   0,
                                   ClearToken{7}};
        QVERIFY(page.valid() && page.clearToken);
        const ActivityLogReply reply{QueryId{1}, sdk, page};
        const auto& received = std::get<ActivityLogPage>(reply.result);
        const DesktopCommand command{reply.sdkInstanceId, RequestId{9},
                                     ClearActivityLogs{received.category, *received.clearToken}};
        QVERIFY(command.validEnvelope() && command.validPayload() && !command.isStop());
        const CommandReceipt receipt{sdk, command.requestId};
        QVERIFY(receipt.accepted());
        const GetRequestResult query{QueryId{2}, sdk, command.requestId};
        RequestResult terminal{command.requestId, RequestStatus::succeeded,
                               OperationKind::clearActivityLogs};
        terminal.eventSequence = 12;
        QVERIFY(!validRequestResultReply(query, {query.queryId, sdk, terminal}));
        terminal.clearedLogCount = 41;
        const DesktopEvent event{sdk, 12, terminal};
        const auto& result = std::get<RequestResult>(event.payload);
        QVERIFY(validRequestResultReply(query, {query.queryId, sdk, result}));
        QVERIFY(result.clearedLogCount == 41 && !event.catalogSnapshot);
        terminal.status = RequestStatus::cancelled;
        QVERIFY(!validRequestResultReply(query, {query.queryId, sdk, terminal}));
        terminal.clearedLogCount.reset();
        QVERIFY(validRequestResultReply(query, {query.queryId, sdk, terminal}));
    }

    void rebuiltWindowUsesTheSnapshotPauseIdAndQueriesItsOwnRecoveryRequest() {
        DesktopSnapshot paused{SdkInstanceId{5}, 21};
        paused.connectionEnabled = true;
        paused.connectionState = ConnectionState::paused;
        paused.selectedNodeId = NodeId{6};
        paused.pauseId = 33;
        paused.resumeAtUtc = 1800000300000;
        const SnapshotReply snapshot{QueryId{2}, paused.sdkInstanceId, paused};
        const auto& restored = std::get<DesktopSnapshot>(snapshot.result);
        QVERIFY(restored.validPause());
        const DesktopCommand resume{restored.sdkInstanceId, RequestId{11},
                                    ResumeConnection{restored.pauseId}};
        QVERIFY(resume.validEnvelope() && resume.validPayload() && !resume.isStop());
        const GetRequestResult query{QueryId{4}, resume.sdkInstanceId, resume.requestId};
        RequestResult reply{resume.requestId, RequestStatus::pending,
                            OperationKind::resumeConnection};
        QVERIFY(validRequestResultReply(query, {query.queryId, resume.sdkInstanceId, reply}));
        reply.status = RequestStatus::succeeded;
        reply.eventSequence = restored.eventSequence + 1;
        QVERIFY(validRequestResultReply(query, {query.queryId, resume.sdkInstanceId, reply}));
        QVERIFY(!validRequestResultReply(query, {query.queryId, SdkInstanceId{7}, reply}));
        reply.requestId = RequestId{10};
        QVERIFY(!validRequestResultReply(query, {query.queryId, resume.sdkInstanceId, reply}));
    }

    void pauseHasOneTerminalResultAndAnIndependentRuntimeRecovery() {
        DesktopSnapshot online{SdkInstanceId{3}, 11};
        online.runtimeGeneration = RuntimeGeneration{9};
        online.connectionEnabled = true;
        online.connectionState = ConnectionState::on;
        online.proxyLeaseState = ProxyLeaseState::held;
        online.selectedNodeId = NodeId{4};
        online.activeNodeId = NodeId{8};
        DesktopCommand pause{online.sdkInstanceId, RequestId{5},
                             PauseConnection{*online.runtimeGeneration}};
        QVERIFY(pause.validPayload() && !pause.isStop());
        RequestResult result{pause.requestId, RequestStatus::pending,
                             OperationKind::pauseConnection};
        const GetRequestResult lookup{QueryId{7}, online.sdkInstanceId, pause.requestId};
        QVERIFY(validRequestResultReply(lookup, {lookup.queryId, online.sdkInstanceId, result}));
        auto paused = online;
        paused.connectionState = ConnectionState::paused;
        paused.proxyLeaseState = ProxyLeaseState::none;
        paused.runtimeGeneration.reset();
        paused.activeNodeId.reset();
        paused.pauseId = 42;
        paused.resumeAtUtc = 1800000300000;
        result.eventSequence = ++paused.eventSequence;
        result.status = RequestStatus::succeeded;
        paused.recentRequestResults.push_back(result);
        const SnapshotReply reply{QueryId{8}, online.sdkInstanceId, paused};
        const auto& restored = std::get<DesktopSnapshot>(reply.result);
        QVERIFY(restored.validPause() && restored.pauseId == 42 &&
                restored.resumeAtUtc == paused.resumeAtUtc && restored.selectedNodeId == NodeId{4});
        const DesktopCommand cancel{restored.sdkInstanceId, RequestId{6},
                                    SetConnectionEnabled{false}};
        QVERIFY(cancel.validPayload() && cancel.isStop());
        DesktopEvent resumed{restored.sdkInstanceId, restored.eventSequence + 1,
                             RuntimeStateReconciled{OperationId{17}}};
        resumed.runtimeGeneration = RuntimeGeneration{10};
        resumed.connectionState = ConnectionState::on;
        resumed.proxyLeaseState = ProxyLeaseState::held;
        QVERIFY(!std::holds_alternative<RequestResult>(resumed.payload) &&
                resumed.runtimeGeneration != online.runtimeGeneration);
        QVERIFY(validRequestResultReply(lookup, {lookup.queryId, restored.sdkInstanceId,
                                                 restored.recentRequestResults.front()}));
        QVERIFY(restored.recentRequestResults.front().eventSequence == restored.eventSequence);
    }

    void fallbackScopeIsBoundToItsOperation() {
        DesktopCommand change{
            SdkInstanceId{2}, RequestId{4},
            SetFallbackPolicy{true, GroupId{7}, CatalogRevision{1}, RuntimeRevision{1}}};
        QVERIFY(change.validPayload());
        RequestResult result{change.requestId, RequestStatus::pending,
                             OperationKind::setFallbackPolicy};
        result.targetFallbackEnabled = true;
        result.targetFallbackGroupId = GroupId{7};
        QVERIFY(result.validPending());
        result.operationKind = OperationKind::setRouteMode;
        QVERIFY(!result.validPending());
    }

    void selectingAnExistingMappingAndEditingItHaveSeparateIdentities() {
        DesktopCommand choose{
            SdkInstanceId{2}, RequestId{4},
            SetRouteMode{RouteMode::scene, CatalogRevision{5}, RuntimeRevision{1}, SceneId::home}};
        QVERIFY(choose.validPayload());
        RequestResult result{choose.requestId, RequestStatus::pending, OperationKind::setRouteMode};
        result.targetSceneId = SceneId::home;
        result.targetRouteMode = RouteMode::scene;
        QVERIFY(result.validPending());
        result.operationKind = OperationKind::setSceneRouteMode;
        QVERIFY(!result.validPending());
        result.targetRouteMode = RouteMode::direct;
        QVERIFY(result.validPending());
    }

    void confirmationCannotChangeScopeOrRevisionBetweenSnapshotAndCommand() {
        DesktopSnapshot state{SdkInstanceId{8}, 17};
        state.catalogRevision = CatalogRevision{10};
        state.runtimeRevision = RuntimeRevision{4};
        state.runtimeGeneration = RuntimeGeneration{2};
        state.selectedNodeId = NodeId{7};
        state.activeNodeId = NodeId{9};
        NodeRemovalConfirmation group{SubscriptionId{5},     state.catalogRevision,
                                      state.runtimeRevision, state.runtimeGeneration,
                                      state.selectedNodeId,  state.activeNodeId};
        DesktopCommand action{state.sdkInstanceId, RequestId{6},
                              DeleteNodeSubscription{SubscriptionId{5}, state.catalogRevision,
                                                     state.runtimeRevision, group}};
        QVERIFY(action.validPayload());
        action.payload = ClearAllNodes{state.catalogRevision, state.runtimeRevision, group};
        QVERIFY(!action.validPayload());
        group.subscriptionId.reset();
        ++state.runtimeRevision.value;
        action.payload = ClearAllNodes{state.catalogRevision, state.runtimeRevision, group};
        QVERIFY(!action.validPayload());
    }

    void snapshotCursorMovesOnlyTheSubscription() {
        const GetDesktopSnapshot query{QueryId{12}, {1, 7}};
        const SdkInstanceId instance{2};
        const SnapshotReply reply{query.queryId, instance, DesktopSnapshot{instance, 18}};
        const auto& value = std::get<DesktopSnapshot>(reply.result);
        const SubscribeToDesktopEvents cursor{value.sdkInstanceId, value.eventSequence,
                                              query.protocolVersion};
        int released = 0;
        {
            Subscription initial([&] { ++released; });
            Subscription next(std::move(initial));
            initial.release();
            QCOMPARE(released, 0);
            const DesktopEvent reset{cursor.sdkInstanceId, cursor.afterEventSequence,
                                     ResyncRequired{}};
            QVERIFY(reset.sdkInstanceId == instance && reset.eventSequence == 18);
            QVERIFY(std::holds_alternative<ResyncRequired>(reset.payload));
            next.release();
        }
        QCOMPARE(released, 1);
    }

    void cancelAndOriginalCanBeLookedUpIndependently() {
        const SdkInstanceId instance{2};
        const DesktopCommand original{instance,
                                      RequestId{4},
                                      TestNodeLatency{{NodeId{7}}, BatchId{2}, CatalogRevision{1}},
                                      {1, 9}};
        const DesktopCommand cancel{instance, RequestId{6}, CancelRequest{original.requestId}};
        QVERIFY(original.validEnvelope() && original.validPayload() && cancel.validPayload());
        DesktopSnapshot snapshot{instance, 11};
        for (const auto& command : {original, cancel}) {
            const bool cancelling = command.requestId == cancel.requestId;
            const CommandReceipt receipt{instance, command.requestId};
            QVERIFY(receipt.accepted());
            RequestResult terminal{
                command.requestId, cancelling ? RequestStatus::succeeded : RequestStatus::cancelled,
                cancelling ? OperationKind::cancelRequest : OperationKind::testNodeLatency};
            terminal.eventSequence = ++snapshot.eventSequence;
            if (!cancelling) {
                terminal.batchId = BatchId{2};
                terminal.targetNodeIds = {NodeId{7}};
            }
            const DesktopEvent event{instance, snapshot.eventSequence, terminal};
            snapshot.recentRequestResults.push_back(std::get<RequestResult>(event.payload));
            const GetRequestResult query{QueryId{snapshot.eventSequence}, instance,
                                         receipt.requestId};
            const RequestResultReply reply{query.queryId, instance,
                                           snapshot.recentRequestResults.back()};
            QVERIFY(validRequestResultReply(query, reply));
            const auto& result = std::get<RequestResult>(reply.result);
            QVERIFY(result.status == terminal.status && result.requestId == receipt.requestId);
            QVERIFY(result.eventSequence == event.eventSequence);
        }
        QCOMPARE(snapshot.recentRequestResults.size(), 2u);
        QVERIFY(snapshot.recentRequestResults[0].requestId !=
                snapshot.recentRequestResults[1].requestId);
    }

    void grantsAreNotInterchangeable() {
        static_assert(
            !std::is_constructible_v<CommitImport, FileToken, CatalogRevision, RuntimeRevision>);
        static_assert(!std::is_constructible_v<ExportNodeList, PreviewToken, CatalogRevision>);
        static_assert(!std::is_constructible_v<ClearActivityLogs, LogCategory, WriteToken>);
        static_assert(!std::is_constructible_v<NodeListFile, ClearToken>);
        static_assert(!std::is_constructible_v<CancelRequest, QueryId>);
        const SdkInstanceId instance{3};
        PreviewImport preview{QueryId{1}, instance};
        preview.source = NodeListFile{FileToken{4}};
        QVERIFY(preview.validPayload());
        const ImportPreview result{PreviewToken{5}, "A"};
        const DesktopCommand commit{
            instance, RequestId{4},
            CommitImport{result.token, CatalogRevision{6}, RuntimeRevision{2}}};
        const DesktopCommand exportList{instance, RequestId{7},
                                        ExportNodeList{WriteToken{3}, CatalogRevision{6}}};
        QVERIFY(commit.validPayload() && exportList.validPayload());
        preview.source = SubscriptionReplacement{SubscriptionId{5}, "https://example.invalid/test"};
        const auto source = std::get<SubscriptionReplacement>(*preview.source).subscriptionId;
        const DesktopCommand replace{
            instance, RequestId{8},
            ReplaceNodeSubscriptionSource{source, PreviewToken{(7ull << 61) | 6},
                                          CatalogRevision{6}, RuntimeRevision{2}}};
        QVERIFY(preview.validPayload() && replace.validPayload());
    }

    void oneBatchPreservesIndependentRecoveryAfterHistoryExpires() {
        const SdkInstanceId instance{4};
        const BatchId batch{6};
        const DesktopCommand refresh{
            instance, RequestId{5},
            RefreshAllNodeSubscriptions{batch, CatalogRevision{7}, RuntimeRevision{3}}};
        const CommandReceipt receipt{instance, refresh.requestId};
        QVERIFY(refresh.validPayload() && receipt.accepted());
        DesktopSnapshot snapshot{instance, 11};
        snapshot.nodeGroups = {{GroupId{1}, "A", {}, SubscriptionId{1}},
                               {GroupId{2}, "B", {}, SubscriptionId{2}},
                               {GroupId{3}, "local", {}}};
        RequestResult terminal{receipt.requestId, RequestStatus::failed,
                               OperationKind::refreshAllNodeSubscriptions};
        terminal.error = PublicError{"SERVICE.UNAVAILABLE", "readback",       true, "retry",
                                     OperationId{10},       receipt.requestId};
        terminal.batchId = batch;
        for (const auto& source :
             {SubscriptionRefreshResult{SubscriptionId{1}, RefreshStatus::failed,
                                        RecoveryAction::retry},
              SubscriptionRefreshResult{SubscriptionId{2}, RefreshStatus::succeeded}}) {
            const DesktopEvent event{instance, ++snapshot.eventSequence,
                                     SubscriptionRefreshFact{receipt.requestId, batch, source}};
            const auto& fact = std::get<SubscriptionRefreshFact>(event.payload);
            QVERIFY(fact.requestId == receipt.requestId && fact.batchId == terminal.batchId);
            QVERIFY(!std::holds_alternative<RequestResult>(event.payload));
            for (auto& group : snapshot.nodeGroups) {
                if (group.subscriptionId == source.subscriptionId)
                    group.lastRefresh = fact.source;
            }
            terminal.refreshResults.push_back(fact.source);
        }
        terminal.eventSequence = ++snapshot.eventSequence;
        const DesktopEvent event{instance, snapshot.eventSequence, terminal};
        snapshot.recentRequestResults.push_back(std::get<RequestResult>(event.payload));
        const GetRequestResult query{QueryId{1}, instance, receipt.requestId};
        QVERIFY(validRequestResultReply(
            query, {query.queryId, instance, snapshot.recentRequestResults.front()}));
        snapshot.recentRequestResults.clear();
        QVERIFY(snapshot.nodeGroups[0].recoveryAction() == RecoveryAction::retry);
        QVERIFY(snapshot.nodeGroups[1].recoveryAction() == RecoveryAction::none);
        QVERIFY(snapshot.nodeGroups[2].recoveryAction() == RecoveryAction::none);
        terminal.refreshResults.push_back(terminal.refreshResults.front());
        QVERIFY(!terminal.validTerminal());
        terminal.refreshResults.pop_back();
        terminal.status = RequestStatus::succeeded;
        terminal.error.reset();
        QVERIFY(!terminal.validTerminal());
    }

    void manualPreviewOnlyGrantsCommitOrRelease() {
        static_assert(!std::is_constructible_v<CommandPayload, PreviewImport>);
        static_assert(!std::is_convertible_v<PreviewToken, QueryId>);
        const PreviewReply reply{QueryId{4}, SdkInstanceId{2},
                                 ImportPreview{PreviewToken{88}, "A"}};
        const auto token = std::get<ImportPreview>(reply.result).token;
        DesktopCommand save{reply.sdkInstanceId, RequestId{7},
                            CommitImport{token, CatalogRevision{3}, RuntimeRevision{2}}};
        DesktopCommand release{reply.sdkInstanceId, RequestId{8}, ReleaseImportPreview{token}};
        QVERIFY(save.validPayload() && release.validPayload());
        QVERIFY(save.payload != release.payload);
        RequestResult terminal{save.requestId, RequestStatus::succeeded,
                               OperationKind::commitImport};
        RequestResultReply lookup{QueryId{5}, reply.sdkInstanceId, terminal};
        QVERIFY(std::get<RequestResult>(lookup.result).requestId == save.requestId);
        QVERIFY(std::get<RequestResult>(lookup.result).requestId != release.requestId);
    }

    void pairTerminalBeforeReceipt() {
        const DesktopCommand stop{SdkInstanceId{1}, RequestId{2}, SetConnectionEnabled{false}};
        DesktopSnapshot snapshot{stop.sdkInstanceId, 8};
        SubscribeToDesktopEvents subscription{snapshot.sdkInstanceId, snapshot.eventSequence};
        const PublicError error{"RUNTIME.UNCONFIRMED", "stop",        true, "retry",
                                OperationId{3},        stop.requestId};
        RequestResult result{stop.requestId,
                             RequestStatus::failed,
                             OperationKind::setConnectionEnabled,
                             false,
                             error,
                             9,
                             OperationId{3}};
        DesktopEvent event{stop.sdkInstanceId, 9, result};
        const CommandReceipt receipt{stop.sdkInstanceId, stop.requestId};
        QVERIFY(receipt.accepted());
        QCOMPARE(subscription.afterEventSequence + 1, event.eventSequence);
        QVERIFY(event.sdkInstanceId == receipt.sdkInstanceId);
        auto terminal = std::get<RequestResult>(event.payload);
        QVERIFY(terminal.requestId == receipt.requestId &&
                terminal.status == RequestStatus::failed);
        RequestResultReply reply{QueryId{4}, event.sdkInstanceId, terminal};
        QVERIFY(std::get<RequestResult>(reply.result).error->valid());
        static_assert(!std::is_constructible_v<decltype(reply.result), CommandReceipt>);
    }

    // I5-2、U30-1 · 回执和查得的结果都不能代替首次快照回复。
    void incompatibleVersionProducesOnlyPublicFailure() {
        static_assert(!std::is_constructible_v<decltype(SnapshotReply::result), CommandReceipt>);
        static_assert(!std::is_constructible_v<decltype(SnapshotReply::result), RequestResult>);
        const DesktopCommand invalid{
            SdkInstanceId{1}, RequestId{2}, SetConnectionEnabled{false}, {2, 0}};
        QVERIFY(!invalid.validEnvelope());
        const GetDesktopSnapshot read{QueryId{5}, invalid.protocolVersion};
        QVERIFY(!read.protocolVersion.supported());
        PublicError error{"INPUT.INVALID", "validate", false, "reload", OperationId{3}};
        const SnapshotReply query{read.queryId, invalid.sdkInstanceId, error};
        error.requestId = invalid.requestId;
        const CommandReceipt refusal{invalid.sdkInstanceId, invalid.requestId, error};
        QVERIFY(!refusal.accepted() && refusal.error && refusal.error->valid());
        QVERIFY(refusal.error->requestId == invalid.requestId);
        QVERIFY(refusal.error->operationId == OperationId{3});
        const auto* failure = std::get_if<PublicError>(&query.result);
        QVERIFY(failure && failure->valid() && !failure->requestId);
        QVERIFY(failure->operationId == OperationId{3});
    }

    // I5-2 · 异步失败只绑定已受理请求，不能沿用被拒绝命令的标识。
    void failureNeedsPublicErrorBoundToTheAcceptedRequest() {
        const CommandReceipt receipt{SdkInstanceId{1}, RequestId{9}};
        QVERIFY(receipt.accepted() && !receipt.error);
        RequestResult result{receipt.requestId, RequestStatus::failed, OperationKind::selectNode};
        QVERIFY(!result.validTerminal());
        result.error = PublicError{"RUNTIME.UNCONFIRMED", "apply", true, "retry", OperationId{6}};
        QVERIFY(!result.validTerminal());
        result.error->requestId = RequestId{2};
        QVERIFY(!result.validTerminal());
        result.error->requestId = receipt.requestId;
        QVERIFY(result.validTerminal());
        result.operationId = OperationId{7};
        QVERIFY(!result.validTerminal());
        result.operationId = result.error->operationId;
        QVERIFY(result.validTerminal());
        const DesktopEvent event{receipt.sdkInstanceId, 21, result};
        const auto* terminal = std::get_if<RequestResult>(&event.payload);
        QVERIFY(terminal && terminal->validTerminal() && terminal->error);
        QVERIFY(terminal->error->operationId == OperationId{6});
        result.operationId.reset();
        result.error->operationId = {};
        QVERIFY(!result.validTerminal());
    }

    void nonFailureTerminalsExcludeErrorsAndLookupStatesAreNeverFinal() {
        for (auto status : {RequestStatus::succeeded, RequestStatus::cancelled}) {
            RequestResult result{RequestId{4}, status};
            QVERIFY(result.validTerminal());
            result.cancellable = true;
            QVERIFY(!result.validTerminal());
            result.cancellable = false;
            result.operationId = OperationId{};
            QVERIFY(!result.validTerminal());
            result.operationId = OperationId{9};
            QVERIFY(result.validTerminal());
            result.error = PublicError{"INPUT.INVALID", "validate",     false,
                                       "reload",        OperationId{9}, result.requestId};
            QVERIFY(!result.validTerminal());
            result.error.reset();
            result.requestId = {};
            QVERIFY(!result.validTerminal());
        }
        for (auto status : {RequestStatus::pending, RequestStatus::expired, RequestStatus::unknown,
                            RequestStatus::instanceChanged}) {
            const RequestResult lookup{RequestId{4}, status};
            QVERIFY(!lookup.validTerminal());
        }
    }
};

QTEST_APPLESS_MAIN(ContractIntegrationTest)
#include "contract.integration-tests.moc"
