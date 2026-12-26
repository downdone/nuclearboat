// U27 · 用独立快照和同步信号验证登记、偏好发布与补发。
#include "desktop-state-stream.hpp"

#include <QtTest/QTest>

#include <chrono>
#include <future>
#include <variant>

using namespace nuclearboat::contract;
using nuclearboat::sdk::application::DesktopStateStream;
using namespace std::chrono_literals;

class DesktopStateStreamTest : public QObject {
    Q_OBJECT

    static bool publish(DesktopStateStream& stream, RequestId id, bool stopped = true) {
        DesktopCommand command{stream.instance(), id, SetConnectionEnabled{false}};
        DesktopStateStream::ReceiptReceiver receive;
        auto registration = stream.reserve(command, true, receive);
        return stream.decide(command, registration).execute &&
               stream.finishStop(stream.instance(), id, stopped);
    }

    static DesktopStateStream::CatalogProjection subscriptions() {
        return {
            CatalogRevision{6},
            RuntimeRevision{2},
            NodeId{3},
            {{GroupId{1}, "Local", {{NodeId{2}, "L", "HTTP", false, 9}}},
             {GroupId{3}, "First", {{NodeId{3}, "A", "HTTP", true, 17}}, SubscriptionId{3}, {}, 91},
             {GroupId{4},
              "Second",
              {{NodeId{4}, "B", "SOCKS5", false, 25}},
              SubscriptionId{4},
              {},
              92},
             {GroupId{5},
              "Third",
              {{NodeId{5}, "C", "HTTP", false, 42}},
              SubscriptionId{5},
              {},
              93}}};
    }

    static bool requestPause(DesktopStateStream& stream, bool direct = false) {
        auto data = subscriptions();
        data.routeMode = direct ? RouteMode::direct : RouteMode::profile;
        data.fallbackEnabled = true;
        data.fallbackGroupId = GroupId{4};
        stream.initializeCatalog(data, {}, false, true, true);
        const auto sdk = stream.instance();
        const RuntimeGeneration generation{7};
        const auto submit = [&](RequestId id, CommandPayload payload) {
            DesktopCommand command{sdk, id, std::move(payload)};
            DesktopStateStream::ReceiptReceiver receive;
            const auto ticket = stream.reserve(command, true, receive);
            return stream.decide(command, ticket).execute;
        };
        return submit(RequestId{1},
                      SetConnectionEnabled{true, data.selectedNodeId, data.catalogRevision,
                                           data.runtimeRevision}) &&
               stream.finishStart(sdk, RequestId{1}, generation) &&
               (direct || stream.finishFallback(generation, NodeId{3}, NodeId{4})) &&
               !submit(RequestId{2}, PauseConnection{RuntimeGeneration{6}}) &&
               submit(RequestId{3}, PauseConnection{generation});
    }

    static bool startBatch(DesktopStateStream& stream, RequestId id, BatchId batch = BatchId{7}) {
        DesktopCommand command{
            stream.instance(), id,
            RefreshAllNodeSubscriptions{batch, stream.catalogRevision(), stream.runtimeRevision()}};
        DesktopStateStream::ReceiptReceiver receive;
        const auto ticket = stream.reserve(command, true, receive);
        return stream.decide(command, ticket).execute;
    }

private slots:
    void networkRecoveryRequiresAReleasedSessionAndAnExplicitOnlineObservation() {
        enum class Outcome {
            success,
            unavailable,
            unconfirmed,
            cancelled,
            stop,
            shutdown,
            releaseFailed
        };
        for (const bool direct : {false, true}) {
            for (const auto outcome :
                 {Outcome::success, Outcome::unavailable, Outcome::unconfirmed, Outcome::cancelled,
                  Outcome::stop, Outcome::shutdown, Outcome::releaseFailed}) {
                DesktopStateStream stream;
                auto data = subscriptions();
                data.routeMode = direct ? RouteMode::direct : RouteMode::profile;
                data.fallbackEnabled = true;
                data.fallbackGroupId = GroupId{4};
                stream.initializeCatalog(data, {}, false, true, true);
                const auto sdk = stream.instance();
                const RuntimeGeneration original{7}, resumed{8};
                DesktopCommand command{sdk, RequestId{1},
                                       SetConnectionEnabled{true, data.selectedNodeId,
                                                            data.catalogRevision,
                                                            data.runtimeRevision}};
                DesktopStateStream::ReceiptReceiver receive;
                const auto ticket = stream.reserve(command, true, receive);
                QVERIFY(!stream.finishNetworkRelease(true));
                QVERIFY(stream.decide(command, ticket).execute);
                QVERIFY(stream.finishStart(sdk, command.requestId, original));
                if (!direct)
                    QVERIFY(stream.finishFallback(original, NodeId{3}, NodeId{4}));
                stream.setNetworkStatus(NetworkAvailability::offline);
                const auto before = stream.snapshot();
                QVERIFY(stream.finishNetworkRelease(outcome != Outcome::releaseFailed));
                const auto waiting = stream.snapshot();
                QVERIFY(!stream.finishNetworkRelease(true));
                QVERIFY(!stream.finishNetworkResume(resumed));
                QVERIFY(!waiting.activeNodeId && !waiting.connectedAtUnixMs &&
                        waiting.eventSequence == before.eventSequence + 1 &&
                        waiting.selectedNodeId == before.selectedNodeId &&
                        waiting.recentRequestResults.size() == 1 && !stream.activeGeneration());
                if (outcome == Outcome::releaseFailed) {
                    QVERIFY(stream.releaseUnconfirmed() && !waiting.connectionEnabled);
                    stream.setNetworkStatus(NetworkAvailability::online);
                    QVERIFY(!stream.finishNetworkResume(resumed));
                    continue;
                }
                QVERIFY(waiting.connectionEnabled && !waiting.runtimeGeneration &&
                        waiting.connectionState == ConnectionState::waitingNetwork &&
                        waiting.proxyLeaseState == ProxyLeaseState::none &&
                        !waiting.interruptedNodeId && !stream.confirmedOffline());
                stream.setNetworkStatus(NetworkAvailability::unknown);
                QVERIFY(!stream.finishNetworkResume(resumed));
                stream.setNetworkStatus(NetworkAvailability::online);
                stream.setNetworkStatus(NetworkAvailability::online);
                const auto online = stream.snapshot();
                QVERIFY(!stream.finishNetworkResume({}));
                QVERIFY(!stream.finishNetworkResume(RuntimeGeneration{}));
                QVERIFY(!stream.finishNetworkResume(resumed, "SERVICE.UNAVAILABLE"));
                QVERIFY(!stream.finishNetworkResume({}, "private exception"));
                if (outcome == Outcome::success)
                    QVERIFY(stream.finishNetworkResume(resumed));
                else if (outcome == Outcome::stop)
                    QVERIFY(publish(stream, RequestId{2}));
                else if (outcome == Outcome::shutdown)
                    stream.reconcileShutdown(true);
                else {
                    const auto error = outcome == Outcome::cancelled     ? "REQUEST.CANCELLED"
                                       : outcome == Outcome::unconfirmed ? "RUNTIME.UNCONFIRMED"
                                                                         : "SERVICE.UNAVAILABLE";
                    QVERIFY(stream.finishNetworkResume({}, error));
                }
                const auto after = stream.snapshot();
                QVERIFY(after.eventSequence == online.eventSequence + 1 &&
                        after.catalogRevision == before.catalogRevision &&
                        after.runtimeRevision == before.runtimeRevision &&
                        after.selectedNodeId == before.selectedNodeId &&
                        after.recentRequestResults.size() == (outcome == Outcome::stop ? 2u : 1u));
                if (outcome == Outcome::success) {
                    QVERIFY(stream.activeGeneration() == resumed && after.connectedAtUnixMs &&
                            after.activeNodeId == (direct ? std::nullopt : data.selectedNodeId));
                } else if (outcome == Outcome::unconfirmed) {
                    QVERIFY(stream.releaseUnconfirmed() && !after.interruptedNodeId);
                } else {
                    const bool retry = !direct && outcome == Outcome::unavailable;
                    QVERIFY(stream.confirmedOffline() &&
                            after.interruptedNodeId ==
                                (retry ? data.selectedNodeId : std::nullopt));
                }
                stream.setNetworkStatus(NetworkAvailability::online);
                QVERIFY(!stream.finishNetworkResume(RuntimeGeneration{9}));
                QCOMPARE(stream.snapshot().eventSequence, after.eventSequence);

                std::promise<DesktopEvent> delivered;
                auto subscription =
                    stream.subscribe({sdk, online.eventSequence}, [&](DesktopEvent event) {
                        delivered.set_value(std::move(event));
                    });
                auto reply = delivered.get_future();
                QVERIFY(reply.wait_for(3s) == std::future_status::ready);
                const auto event = reply.get();
                QVERIFY(event.catalogSnapshot &&
                        event.catalogSnapshot->connectionState == after.connectionState &&
                        event.catalogSnapshot->connectionEnabled == after.connectionEnabled);
                if (outcome == Outcome::stop) {
                    QVERIFY(std::holds_alternative<RequestResult>(event.payload));
                } else {
                    const auto& fact = std::get<RuntimeStateReconciled>(event.payload);
                    const bool failed =
                        outcome == Outcome::unavailable || outcome == Outcome::unconfirmed;
                    QVERIFY(fact.error.has_value() == failed);
                    if (failed)
                        QVERIFY(fact.error->stage == "resume" && !fact.error->requestId);
                }
            }
        }
    }

    void networkChangesPreserveThePublishedMeasurementAndPause() {
        DesktopStateStream stream;
        QVERIFY(requestPause(stream));
        QVERIFY(stream.finishPause(RequestId{3}, true, 42, 1800000300000));
        const auto before = stream.snapshot();
        QVERIFY(!before.networkStatus &&
                before.nodeGroups.front().nodes.front().latencyMilliseconds == 9);
        stream.setNetworkStatus(static_cast<NetworkAvailability>(99));
        QCOMPARE(stream.snapshot().eventSequence, before.eventSequence);
        stream.setNetworkStatus(NetworkAvailability::unknown);
        stream.setNetworkStatus(NetworkAvailability::unknown);
        const auto unknown = stream.snapshot();
        QVERIFY(unknown.networkStatus == NetworkAvailability::unknown &&
                unknown.eventSequence == before.eventSequence + 1);
        stream.setNetworkStatus(NetworkAvailability::offline);
        stream.setNetworkStatus(NetworkAvailability::offline);
        stream.setNetworkStatus(NetworkAvailability::online);
        QVERIFY(!stream.finishNetworkRelease(true));
        QVERIFY(!stream.finishNetworkResume(RuntimeGeneration{8}));
        const auto after = stream.snapshot();
        QVERIFY(after.eventSequence == unknown.eventSequence + 2 &&
                after.networkStatus == NetworkAvailability::online &&
                after.recentRequestResults.size() == before.recentRequestResults.size() &&
                after.pauseId == before.pauseId && after.resumeAtUtc == before.resumeAtUtc);

        // 补发离线发布点时，历史快照仍须保留当时的观测和已完成的延迟。
        std::promise<DesktopEvent> delivered;
        auto subscription =
            stream.subscribe({stream.instance(), unknown.eventSequence}, [&](DesktopEvent event) {
                if (event.eventSequence == unknown.eventSequence + 1)
                    delivered.set_value(std::move(event));
            });
        auto reply = delivered.get_future();
        QVERIFY(reply.wait_for(3s) == std::future_status::ready);
        const auto event = reply.get();
        const auto& fact = std::get<RuntimeStateReconciled>(event.payload);
        const auto& offline = event.catalogSnapshot;
        QVERIFY(fact.operationId.valid() && !fact.error && offline && offline->validPause() &&
                offline->networkStatus == NetworkAvailability::offline &&
                offline->catalogRevision == before.catalogRevision &&
                offline->runtimeRevision == before.runtimeRevision &&
                offline->selectedNodeId == before.selectedNodeId &&
                offline->nodeGroups.front().nodes.front().latencyMilliseconds == 9);
    }

    void earlyResumeConsumesOnlyTheCurrentPauseAndOwnsItsTerminalResult() {
        enum class Outcome { success, cancelled, unavailable, unconfirmed };
        for (const auto outcome :
             {Outcome::success, Outcome::cancelled, Outcome::unavailable, Outcome::unconfirmed}) {
            DesktopStateStream stream;
            const auto sdk = stream.instance();
            QVERIFY(requestPause(stream));
            QVERIFY(stream.finishPause(RequestId{3}, true, 42, 1800000300000));
            const auto paused = stream.snapshot();
            const RequestId request{7};
            const auto submit = [&](SdkInstanceId instance, RequestId id, std::uint64_t pauseId) {
                DesktopCommand command{instance, id, ResumeConnection{pauseId}};
                DesktopStateStream::ReceiptReceiver receive;
                const auto ticket = stream.reserve(command, true, receive);
                return stream.decide(command, ticket);
            };
            const SdkInstanceId other{sdk.value == 1 ? 2u : 1u};
            QVERIFY(!submit(other, RequestId{4}, paused.pauseId).execute);
            QVERIFY(!submit(sdk, RequestId{5}, 0).execute);
            QVERIFY(!submit(sdk, RequestId{6}, 41).execute);
            QVERIFY(submit(sdk, request, paused.pauseId).execute);
            QVERIFY(!submit(sdk, RequestId{8}, paused.pauseId).execute);
            const auto pending = stream.find(sdk, request);
            QVERIFY(pending.validPending() &&
                    pending.operationKind == OperationKind::resumeConnection &&
                    !pending.targetNodeId && !pending.cancellable);
            QVERIFY(!stream.finishStop(sdk, request, true));
            QVERIFY(!stream.finishCatalog(sdk, request, {}, "SERVICE.UNAVAILABLE"));
            QVERIFY(!stream.finishAutoResume(42, RuntimeGeneration{8}));
            QVERIFY(!stream.finishAutoResume(42, RuntimeGeneration{8}, {}, RequestId{3}));
            QVERIFY(!stream.finishAutoResume(41, RuntimeGeneration{8}, {}, request));
            QVERIFY(!stream.finishAutoResume(42, {}, "private exception", request));
            if (outcome == Outcome::success)
                QVERIFY(stream.finishAutoResume(42, RuntimeGeneration{8}, {}, request));
            else if (outcome == Outcome::cancelled)
                QVERIFY(stream.finishAutoResume(42, {}, "REQUEST.CANCELLED", request));
            else
                QVERIFY(stream.finishAutoResume(
                    42, {},
                    outcome == Outcome::unconfirmed ? "RUNTIME.UNCONFIRMED" : "SERVICE.UNAVAILABLE",
                    request));

            const auto result = stream.find(sdk, request);
            const auto after = stream.snapshot();
            QVERIFY(result.validTerminal() && result.operationId == pending.operationId &&
                    result.operationKind == OperationKind::resumeConnection &&
                    result.eventSequence == paused.eventSequence + 1 &&
                    stream.find(sdk, RequestId{3}).eventSequence == paused.eventSequence &&
                    after.eventSequence == result.eventSequence && after.validPause() &&
                    !after.pauseId && !after.resumeAtUtc && after.selectedNodeId == NodeId{3});
            if (outcome == Outcome::success) {
                QVERIFY(result.status == RequestStatus::succeeded &&
                        after.activeNodeId == NodeId{3} &&
                        stream.activeGeneration() == RuntimeGeneration{8});
            } else if (outcome == Outcome::cancelled) {
                QVERIFY(result.status == RequestStatus::cancelled && stream.confirmedOffline());
            } else {
                QVERIFY(result.status == RequestStatus::failed && result.error &&
                        result.error->stage == "resume" && result.error->requestId == request &&
                        (outcome == Outcome::unconfirmed ? stream.releaseUnconfirmed()
                                                         : stream.confirmedOffline()));
            }
            const auto replay = submit(sdk, request, paused.pauseId);
            QVERIFY(!replay.execute && replay.receipt.accepted());
            QVERIFY(!submit(sdk, RequestId{9}, paused.pauseId).execute);
            QVERIFY(!stream.finishAutoResume(42, RuntimeGeneration{9}, {}, request));
            QVERIFY(!stream.finishAutoResume(42, RuntimeGeneration{9}));
            QCOMPARE(stream.snapshot().eventSequence, after.eventSequence);
        }
    }

    void pauseReleasesTheGenerationAndRecoveryPublishesOneIndependentFact() {
        for (const bool direct : {false, true}) {
            std::vector<RuntimeGeneration> generations;
            DesktopStateStream stream([&](RuntimeGeneration id) { generations.push_back(id); });
            const RequestId id{3};
            const auto sdk = stream.instance();
            QVERIFY(requestPause(stream, direct));
            const auto pending = stream.find(sdk, id);
            const auto before = stream.snapshot();
            QVERIFY(pending.validPending() &&
                    pending.operationKind == OperationKind::pauseConnection &&
                    !pending.targetNodeId && !before.pauseId && !before.resumeAtUtc);
            QVERIFY(!stream.finishStop(sdk, id, true));
            QVERIFY(!stream.finishCatalog(sdk, id, {}, "SERVICE.UNAVAILABLE"));
            QVERIFY(!stream.finishPause(id, true, 0, 1800000300000));
            QVERIFY(!stream.finishPause(id, true, 17, 0));
            QVERIFY(stream.finishPause(id, true, 17, 1800000300000));
            const auto paused = stream.snapshot();
            QVERIFY(paused.validPause() && paused.connectionState == ConnectionState::paused &&
                    paused.pauseId == 17 && paused.resumeAtUtc == 1800000300000 &&
                    paused.selectedNodeId == NodeId{3} &&
                    paused.catalogRevision == before.catalogRevision &&
                    paused.runtimeRevision == before.runtimeRevision && !stream.elapsedSeconds() &&
                    !stream.activeGeneration() && !stream.confirmedOffline() && stream.settled() &&
                    paused.eventSequence == before.eventSequence + 1);
            QVERIFY(!stream.finishPause(id, true, 18, 1800000300000));
            QVERIFY(!stream.finishAutoResume(16, RuntimeGeneration{8}));
            QVERIFY(!stream.finishAutoResume(17, {}));
            QVERIFY(!stream.finishAutoResume(17, RuntimeGeneration{}));
            QVERIFY(!stream.finishAutoResume(17, RuntimeGeneration{8}, "SERVICE.UNAVAILABLE"));
            QVERIFY(!stream.finishAutoResume(17, {}, "private exception"));
            QVERIFY(stream.finishAutoResume(17, RuntimeGeneration{8}));
            QVERIFY(!stream.finishAutoResume(17, RuntimeGeneration{9}));
            const auto after = stream.snapshot();
            const auto result = stream.find(sdk, id);
            QVERIFY(after.validPause() && after.connectionState == ConnectionState::on &&
                    after.eventSequence == paused.eventSequence + 1 &&
                    after.runtimeGeneration == RuntimeGeneration{8} && after.connectedAtUnixMs &&
                    after.selectedNodeId == paused.selectedNodeId &&
                    after.activeNodeId == (direct ? std::nullopt : paused.selectedNodeId) &&
                    after.recentRequestResults.size() == paused.recentRequestResults.size());
            QVERIFY(result.status == RequestStatus::succeeded &&
                    result.eventSequence == paused.eventSequence && result.validTerminal());
            QVERIFY(generations.size() == 3 && generations.front() == RuntimeGeneration{7} &&
                    !generations[1].valid() && generations.back() == RuntimeGeneration{8});
            std::promise<DesktopEvent> delivered;
            auto subscription =
                stream.subscribe({sdk, paused.eventSequence}, [&](DesktopEvent event) {
                    delivered.set_value(std::move(event));
                });
            auto reply = delivered.get_future();
            QVERIFY(reply.wait_for(3s) == std::future_status::ready);
            const auto event = reply.get();
            const auto& fact = std::get<RuntimeStateReconciled>(event.payload);
            QVERIFY(fact.operationId.valid() && fact.operationId != result.operationId &&
                    !fact.error && event.catalogSnapshot && event.catalogSnapshot->validPause() &&
                    event.catalogSnapshot->runtimeGeneration == after.runtimeGeneration);
        }
    }

    void pauseFailureShutdownAndStopLeaveNoPlanForLateRecovery() {
        enum class Outcome { releaseFailed, shutdown, stop, unavailable, unconfirmed };
        for (const auto outcome : {Outcome::releaseFailed, Outcome::shutdown, Outcome::stop,
                                   Outcome::unavailable, Outcome::unconfirmed}) {
            DesktopStateStream stream;
            QVERIFY(requestPause(stream));
            const bool released = outcome != Outcome::releaseFailed;
            QVERIFY(stream.finishPause(RequestId{3}, released, 12, 1800000300000));
            const auto result = stream.find(stream.instance(), RequestId{3});
            if (!released) {
                QVERIFY(result.status == RequestStatus::failed && result.error &&
                        result.error->stage == "pause" &&
                        result.error->code == "RUNTIME.UNCONFIRMED");
            } else if (outcome == Outcome::shutdown) {
                stream.reconcileShutdown(true);
            } else if (outcome == Outcome::stop) {
                QVERIFY(publish(stream, RequestId{4}));
            } else {
                const bool unknown = outcome == Outcome::unconfirmed;
                const auto error = unknown ? "RUNTIME.UNCONFIRMED" : "SERVICE.UNAVAILABLE";
                QVERIFY(stream.finishAutoResume(12, {}, error));
                std::promise<DesktopEvent> delivered;
                auto subscription = stream.subscribe(
                    {stream.instance(), *result.eventSequence},
                    [&](DesktopEvent event) { delivered.set_value(std::move(event)); });
                auto reply = delivered.get_future();
                QVERIFY(reply.wait_for(3s) == std::future_status::ready);
                const auto fact = std::get<RuntimeStateReconciled>(reply.get().payload);
                QVERIFY(fact.error && fact.error->valid() && !fact.error->requestId &&
                        fact.error->stage == "resume" && fact.error->code == error);
            }
            const auto after = stream.snapshot();
            QVERIFY(after.validPause() && !after.pauseId && !after.resumeAtUtc &&
                    !after.connectionEnabled && !after.activeNodeId &&
                    after.selectedNodeId == NodeId{3});
            if (!released || outcome == Outcome::unconfirmed)
                QVERIFY(stream.releaseUnconfirmed());
            else
                QVERIFY(stream.confirmedOffline());
            QVERIFY(!stream.finishAutoResume(12, RuntimeGeneration{9}));
            QCOMPARE(stream.snapshot().eventSequence, after.eventSequence);
        }
    }

    void verifiedFallbackChangesOnlyTheExitAndKeepsTheSelection() {
        DesktopStateStream stream;
        auto data = subscriptions();
        data.fallbackEnabled = true;
        data.fallbackGroupId = GroupId{4};
        stream.initializeCatalog(data, {}, false, true, true);
        auto sdk = stream.instance();
        DesktopCommand start{sdk, RequestId{1},
                             SetConnectionEnabled{true, data.selectedNodeId, data.catalogRevision,
                                                  data.runtimeRevision}};
        DesktopStateStream::ReceiptReceiver receive;
        auto ticket = stream.reserve(start, true, receive);
        QVERIFY(stream.decide(start, ticket).execute);
        RuntimeGeneration gen{7};
        QVERIFY(stream.finishStart(sdk, start.requestId, gen));
        auto before = stream.snapshot();
        QVERIFY(!stream.finishFallback(gen, NodeId{3}, NodeId{5}));
        QVERIFY(!stream.finishFallback(RuntimeGeneration{8}, NodeId{3}, NodeId{4}));
        QVERIFY(stream.finishFallback(gen, NodeId{3}, NodeId{4}));
        QVERIFY(!stream.finishFallback(gen, NodeId{3}, NodeId{4}));
        auto after = stream.snapshot();
        QVERIFY(after.activeNodeId == NodeId{4} && after.selectedNodeId == NodeId{3} &&
                after.runtimeRevision == before.runtimeRevision && !stream.previousNode() &&
                after.eventSequence == before.eventSequence + 1 && after.runtimeGeneration == gen &&
                after.connectionEnabled);
    }

    void fallbackPublicationRejectsSilentWidening() {
        DesktopStateStream stream;
        auto data = subscriptions();
        data.routingProfiles = {{1, "default.conf", 0, 12}};
        data.activeRoutingProfileId = data.defaultRoutingProfileId = 1;
        stream.initializeCatalog(data);
        DesktopCommand command{
            stream.instance(), RequestId{51},
            SetFallbackPolicy{true, GroupId{2}, data.catalogRevision, data.runtimeRevision}};
        DesktopStateStream::ReceiptReceiver receive;
        auto ticket = stream.reserve(command, true, receive);
        QVERIFY(stream.decide(command, ticket).execute);
        ++data.runtimeRevision.value;
        data.fallbackEnabled = true;
        QVERIFY(!stream.finishCatalog(stream.instance(), command.requestId, data));
        data.fallbackGroupId = GroupId{2};
        QVERIFY(stream.finishCatalog(stream.instance(), command.requestId, data));
        QCOMPARE(stream.snapshot().fallbackGroupId, GroupId{2});
    }

    void onlyConfirmedRestorationPublishesTheInterruptedSelection() {
        for (bool released : {false, true}) {
            DesktopStateStream stream;
            auto data = subscriptions();
            auto sdk = stream.instance();
            stream.initializeCatalog(data, {}, false, true);
            auto start = [&](RequestId id, RuntimeGeneration gen) {
                DesktopCommand cmd{sdk, id,
                                   SetConnectionEnabled{true, data.selectedNodeId,
                                                        data.catalogRevision,
                                                        data.runtimeRevision}};
                DesktopStateStream::ReceiptReceiver receive;
                auto ticket = stream.reserve(cmd, true, receive);
                QVERIFY(stream.decide(cmd, ticket).execute);
                QVERIFY(stream.finishStart(sdk, id, gen));
            };
            start(RequestId{1}, RuntimeGeneration{7});
            const auto node = *data.selectedNodeId;
            QVERIFY(!stream.finishInterruption(RuntimeGeneration{8}, node, true));
            QVERIFY(!stream.finishInterruption(RuntimeGeneration{7}, NodeId{999}, true));
            QVERIFY(stream.finishInterruption(RuntimeGeneration{7}, node, released));
            auto after = stream.snapshot();
            QVERIFY(after.selectedNodeId == node && !after.activeNodeId &&
                    !after.connectionEnabled);
            QVERIFY(!stream.finishInterruption(RuntimeGeneration{7}, node, true));
            if (released) {
                QVERIFY(stream.confirmedOffline() && after.interruptedNodeId == node);
                start(RequestId{2}, RuntimeGeneration{8});
                QVERIFY(!stream.snapshot().interruptedNodeId);
            } else {
                QVERIFY(!stream.confirmedOffline() && !after.interruptedNodeId &&
                        after.proxyLeaseState == ProxyLeaseState::unknown);
            }
        }
    }

    void sceneReconciliationRequiresTheExactMappingEvenWhenNotEffective() {
        DesktopStateStream stream;
        auto data = subscriptions();
        data.routingProfiles = {{1, "default.conf", 0, 12}};
        data.activeRoutingProfileId = data.defaultRoutingProfileId = 1;
        data.selectedScene = SceneId::home;
        stream.initializeCatalog(data);
        DesktopCommand command{stream.instance(), RequestId{41},
                               SetSceneRouteMode{SceneId::office, RouteMode::direct,
                                                 data.catalogRevision, data.runtimeRevision}};
        DesktopStateStream::ReceiptReceiver receive;
        const auto ticket = stream.reserve(command, true, receive);
        QVERIFY(stream.decide(command, ticket).execute);
        ++data.runtimeRevision.value;
        data.sceneModes[1] = RouteMode::direct;
        data.routeMode = RouteMode::direct;
        QVERIFY(!stream.finishCatalog(stream.instance(), command.requestId, data));
        data.routeMode = RouteMode::profile;
        QVERIFY(
            stream.finishCatalog(stream.instance(), command.requestId, {}, "RUNTIME.UNCONFIRMED"));
        data.sceneModes[2] = RouteMode::proxy;
        stream.reconcileCatalog(data, CatalogCommitStatus::committed);
        QVERIFY(!stream.snapshot().catalogAvailable);
        data.sceneModes[2] = RouteMode::profile;
        stream.reconcileCatalog(data, CatalogCommitStatus::committed);
        QVERIFY(stream.snapshot().catalogAvailable && stream.selectedScene() == SceneId::home &&
                stream.sceneMode(SceneId::office) == RouteMode::direct &&
                stream.routeMode() == RouteMode::profile);
    }

    void deletionRejectsOtherGroupAndImplicitSelectionEvenOnReconciliation() {
        for (bool lost : {false, true}) {
            DesktopStateStream stream;
            DesktopStateStream::CatalogProjection state{CatalogRevision{4},
                                                        RuntimeRevision{3},
                                                        NodeId{2},
                                                        {{GroupId{2},
                                                          "Pacific",
                                                          {{NodeId{2}, "A", "HTTP", true, 37}},
                                                          SubscriptionId{2},
                                                          {},
                                                          1700000000},
                                                         {GroupId{3},
                                                          "Work",
                                                          {{NodeId{3}, "B", "HTTP", false, 34}},
                                                          SubscriptionId{3},
                                                          {},
                                                          1700000000}}};
            stream.initializeCatalog(state);
            const auto instance = stream.instance();
            DesktopCommand command{instance, RequestId{1},
                                   DeleteNodeSubscription{SubscriptionId{2},
                                                          state.catalogRevision,
                                                          state.runtimeRevision,
                                                          {SubscriptionId{2},
                                                           state.catalogRevision,
                                                           state.runtimeRevision,
                                                           {},
                                                           state.selectedNodeId}}};
            DesktopStateStream::ReceiptReceiver receiver;
            const auto ticket = stream.reserve(command, true, receiver);
            QVERIFY(stream.decide(command, ticket).execute);
            const auto pending = stream.find(instance, command.requestId);
            QVERIFY(pending.targetSubscriptionId == SubscriptionId{2} &&
                    pending.operationKind == OperationKind::deleteNodeSubscription);
            if (lost)
                QVERIFY(
                    stream.finishCatalog(instance, command.requestId, {}, "RUNTIME.UNCONFIRMED"));
            auto publish = [&] {
                if (lost)
                    stream.reconcileCatalog(state, CatalogCommitStatus::committed);
                else
                    (void)stream.finishCatalog(instance, command.requestId, state);
            };
            state.catalogRevision = CatalogRevision{5};
            state.runtimeRevision = RuntimeRevision{4};
            auto kept = state.nodeGroups.back();
            state.nodeGroups.pop_back();
            state.selectedNodeId.reset();
            publish();
            QCOMPARE(stream.snapshot().nodeGroups.size(), 2u);
            kept.nodes[0].latencyMilliseconds.reset();
            state.nodeGroups[0] = kept;
            state.selectedNodeId = NodeId{3};
            publish();
            QCOMPARE(stream.snapshot().nodeGroups.size(), 2u);
            state.selectedNodeId.reset();
            publish();
            auto after = stream.snapshot();
            QVERIFY(after.catalogAvailable && !after.selectedNodeId &&
                    after.nodeGroups.size() == 1 &&
                    after.nodeGroups.front().nodes.front().latencyMilliseconds == 34);
        }
    }

    void failedReturnBeforeRemovalKeepsCatalogAvailableWithoutCommitCheck() {
        DesktopStateStream stream;
        auto data = subscriptions();
        const auto sdk = stream.instance();
        stream.initializeCatalog(data, {}, false, true);
        const auto admit = [&](RequestId id, CommandPayload payload) {
            DesktopStateStream::ReceiptReceiver receive;
            DesktopCommand cmd{sdk, id, std::move(payload)};
            const auto ticket = stream.reserve(cmd, true, receive);
            return stream.decide(cmd, ticket).execute;
        };
        QVERIFY(
            admit(RequestId{1}, SetConnectionEnabled{true, data.selectedNodeId,
                                                     data.catalogRevision, data.runtimeRevision}));
        QVERIFY(stream.finishStart(sdk, RequestId{1}, RuntimeGeneration{8}));
        const auto before = stream.snapshot();
        QVERIFY(admit(RequestId{2}, ClearAllNodes{data.catalogRevision,
                                                  data.runtimeRevision,
                                                  {{},
                                                   data.catalogRevision,
                                                   data.runtimeRevision,
                                                   before.runtimeGeneration,
                                                   before.selectedNodeId,
                                                   before.activeNodeId}}));
        QVERIFY(stream.releaseForRemoval(RequestId{2}, false));
        QVERIFY(!stream.releaseForRemoval(RequestId{2}, true));
        const auto after = stream.snapshot();
        QVERIFY(after.catalogAvailable && !after.catalogVerification &&
                after.proxyLeaseState == ProxyLeaseState::unknown &&
                after.runtimeGeneration == before.runtimeGeneration);
        auto result = stream.find(sdk, RequestId{2});
        QVERIFY(result.validTerminal() && result.error && result.error->stage == "stop");
    }

    void directSelectionMovesOnlyTheTargetUntilProxyIsConfirmed() {
        DesktopStateStream stream;
        const auto sdk = stream.instance();
        auto data = subscriptions();
        data.routeMode = RouteMode::direct;
        data.routingProfiles = {{1, "default.conf", 0, 12}};
        data.defaultRoutingProfileId = data.activeRoutingProfileId = 1;
        stream.initializeCatalog(data, {}, false, true, true, true);
        const auto admit = [&](RequestId id, CommandPayload payload) {
            DesktopStateStream::ReceiptReceiver receive;
            DesktopCommand cmd{sdk, id, std::move(payload)};
            const auto ticket = stream.reserve(cmd, true, receive);
            return stream.decide(cmd, ticket).execute;
        };
        QVERIFY(admit(RequestId{1}, SetConnectionEnabled{true, NodeId{3}, data.catalogRevision,
                                                         data.runtimeRevision}));
        QVERIFY(stream.finishStart(sdk, RequestId{1}, RuntimeGeneration{8}));
        QVERIFY(!stream.snapshot().activeNodeId &&
                stream.onlineSelectionGeneration() == RuntimeGeneration{8});
        QVERIFY(
            admit(RequestId{2}, SelectNode{NodeId{4}, data.catalogRevision, data.runtimeRevision}));
        data.selectedNodeId = NodeId{4};
        ++data.runtimeRevision.value;
        QVERIFY(stream.finishCatalog(sdk, RequestId{2}, data));
        QVERIFY(!stream.previousNode() && !stream.snapshot().activeNodeId &&
                stream.snapshot().connectionEnabled);
        QVERIFY(admit(RequestId{3},
                      SetRouteMode{RouteMode::proxy, data.catalogRevision, data.runtimeRevision}));
        data.routeMode = RouteMode::proxy;
        ++data.runtimeRevision.value;
        QVERIFY(stream.finishCatalog(sdk, RequestId{3}, data));
        QVERIFY(stream.snapshot().activeNodeId == NodeId{4} &&
                stream.activeGeneration() == RuntimeGeneration{8});
    }

    void modeReadbackMustPreserveBothProfileReferences() {
        DesktopStateStream stream;
        auto data = subscriptions();
        data.routingProfiles = {{1, "default.conf", 0, 12}, {6, "Work.conf", 20, 13}};
        data.activeRoutingProfileId = data.defaultRoutingProfileId = 1;
        stream.initializeCatalog(data);
        DesktopCommand command{
            stream.instance(), RequestId{40},
            SetRouteMode{RouteMode::proxy, data.catalogRevision, data.runtimeRevision}};
        DesktopStateStream::ReceiptReceiver receive;
        const auto ticket = stream.reserve(command, true, receive);
        QVERIFY(stream.decide(command, ticket).execute);
        ++data.runtimeRevision.value;
        QVERIFY(!stream.finishCatalog(stream.instance(), command.requestId, data));
        data.routeMode = RouteMode::proxy;
        data.activeRoutingProfileId = 6;
        QVERIFY(!stream.finishCatalog(stream.instance(), command.requestId, data));
        QVERIFY(
            stream.finishCatalog(stream.instance(), command.requestId, {}, "RUNTIME.UNCONFIRMED"));
        stream.reconcileCatalog(data, CatalogCommitStatus::committed);
        QCOMPARE(stream.snapshot().routeMode, RouteMode::profile);
        data.activeRoutingProfileId = 1;
        stream.reconcileCatalog(data, CatalogCommitStatus::committed);
        QCOMPARE(stream.snapshot().routeMode, RouteMode::proxy);
    }

    void defaultOnlyAdvancesTheCatalogAfterReconciliation() {
        DesktopStateStream stream;
        auto data = subscriptions();
        data.routingProfiles = {{1, "default.conf", 0, 12}, {6, "Work.conf", 20, 13}};
        data.activeRoutingProfileId = data.defaultRoutingProfileId = 1;
        stream.initializeCatalog(data);
        DesktopCommand command{
            stream.instance(), RequestId{42},
            SetDefaultRoutingProfile{6, data.catalogRevision, data.runtimeRevision}};
        DesktopStateStream::ReceiptReceiver receive;
        const auto ticket = stream.reserve(command, true, receive);
        QVERIFY(stream.decide(command, ticket).execute);
        data.defaultRoutingProfileId = 6;
        ++data.catalogRevision.value;
        data.activeRoutingProfileId = 6;
        QVERIFY(!stream.finishCatalog(stream.instance(), command.requestId, data));
        QVERIFY(
            stream.finishCatalog(stream.instance(), command.requestId, {}, "RUNTIME.UNCONFIRMED"));
        stream.reconcileCatalog(data, CatalogCommitStatus::committed);
        QCOMPARE(stream.snapshot().defaultRoutingProfileId, 1u);
        data.activeRoutingProfileId = 1;
        stream.reconcileCatalog(data, CatalogCommitStatus::committed);
        QCOMPARE(stream.snapshot().defaultRoutingProfileId, 6u);
        QCOMPARE(stream.snapshot().activeRoutingProfileId, 1u);
    }

    void activationRejectsAMovedDefaultOrWrongRuntimeVersion() {
        DesktopStateStream stream;
        auto data = subscriptions();
        data.routingProfiles = {{1, "default.conf", 0, 12}, {6, "Work.conf", 20, 13}};
        data.activeRoutingProfileId = data.defaultRoutingProfileId = 1;
        stream.initializeCatalog(data);
        DesktopCommand command{
            stream.instance(), RequestId{1},
            ActivateRoutingProfile{6, data.catalogRevision, data.runtimeRevision}};
        DesktopStateStream::ReceiptReceiver receive;
        const auto ticket = stream.reserve(command, true, receive);
        QVERIFY(stream.decide(command, ticket).execute);
        const auto finish = [&] {
            return stream.finishCatalog(stream.instance(), command.requestId, data);
        };
        data.activeRoutingProfileId = 6;
        QVERIFY(!finish());
        ++data.runtimeRevision.value;
        data.defaultRoutingProfileId = 6;
        QVERIFY(!finish());
        data.defaultRoutingProfileId = 1;
        QVERIFY(finish());
        QCOMPARE(stream.snapshot().activeRoutingProfileId, 6u);
        QCOMPARE(stream.find(stream.instance(), command.requestId).targetProfileId, 6u);
    }

    void replacementMustOnlyAdvanceTheFailedSource() {
        DesktopStateStream stream;
        auto data = subscriptions();
        const auto primary = SubscriptionId{3};
        const SubscriptionRefreshResult failed{primary, RefreshStatus::failed,
                                               RecoveryAction::retry};
        data.nodeGroups[1].lastRefresh = failed;
        data.nodeGroups[2].lastRefresh = SubscriptionRefreshResult{
            SubscriptionId{4}, RefreshStatus::failed, RecoveryAction::retry};
        stream.initializeCatalog(data);
        const auto instance = stream.instance();
        const auto begin = [&](RequestId request) {
            DesktopCommand command{
                instance, request,
                ReplaceNodeSubscriptionSource{primary, PreviewToken{(7ull << 61) | request.value},
                                              data.catalogRevision, data.runtimeRevision}};
            DesktopStateStream::ReceiptReceiver receive;
            const auto ticket = stream.reserve(command, true, receive);
            return stream.decide(command, ticket).execute;
        };
        QVERIFY(begin(RequestId{1}));
        QVERIFY(stream.finishCatalog(instance, RequestId{1}, {}, "SERVICE.UNAVAILABLE"));
        QCOMPARE(stream.snapshot().nodeGroups[1].lastRefresh, failed);
        const RequestId current{2};
        QVERIFY(begin(current));
        auto pending = stream.find(instance, current);
        QVERIFY(pending.validPending() &&
                pending.operationKind == OperationKind::replaceNodeSubscriptionSource &&
                pending.targetSubscriptionId == primary);
        ++data.catalogRevision.value;
        ++data.nodeGroups[2].updatedAtUtc;
        QVERIFY(!stream.finishCatalog(instance, current, data));
        --data.nodeGroups[2].updatedAtUtc;
        ++data.nodeGroups[1].updatedAtUtc;
        data.nodeGroups[1].nodes[0].favorite = false;
        QVERIFY(!stream.finishCatalog(instance, current, data));
        data.nodeGroups[1].nodes[0].favorite = true;
        QVERIFY(stream.finishCatalog(instance, current, data));
        const auto saved = stream.snapshot();
        QVERIFY(stream.find(instance, current).validTerminal());
        QCOMPARE(saved.nodeGroups[1].recoveryAction(), RecoveryAction::none);
        QCOMPARE(saved.nodeGroups[2].recoveryAction(), RecoveryAction::retry);
        QCOMPARE(saved.selectedNodeId, NodeId{3});
    }

    void batchPublishesFrozenSourcesInOrderAndOnlyOneTerminal() {
        std::promise<std::vector<DesktopEvent>> events;
        DesktopStateStream stream;
        auto state = subscriptions();
        const SubscriptionRefreshResult priorError{SubscriptionId{5}, RefreshStatus::failed,
                                                   RecoveryAction::replaceSource};
        state.nodeGroups.back().lastRefresh = priorError;
        stream.initializeCatalog(state);
        const auto instance = stream.instance();
        const RequestId id{31};
        QVERIFY(startBatch(stream, id));
        stream.markCancellable(id, true);
        const auto pending = stream.find(instance, id);
        QVERIFY(pending.validPending() && pending.batchId == BatchId{7} && pending.cancellable &&
                pending.operationKind == OperationKind::refreshAllNodeSubscriptions);
        const SubscriptionRefreshResult success{SubscriptionId{3}, RefreshStatus::succeeded};
        const SubscriptionRefreshResult failure{SubscriptionId{4}, RefreshStatus::failed,
                                                RecoveryAction::retry};
        const SubscriptionRefreshResult skipped{SubscriptionId{5}, RefreshStatus::skipped};
        QVERIFY(!stream.finishCatalog(instance, id, {}, "SERVICE.UNAVAILABLE"));
        QVERIFY(!stream.publishSource(id, {SubscriptionId{1}, RefreshStatus::skipped}));
        QVERIFY(!stream.publishSource(id, failure));
        QVERIFY(!stream.publishSource(id, success));
        QVERIFY(!stream.publishSource(id, {SubscriptionId{3}, RefreshStatus::failed}));
        QVERIFY(!stream.finishRefreshBatch(id));
        state.catalogRevision = CatalogRevision{7};
        auto& target = state.nodeGroups[1];
        target.nodes.front().displayName = "A2";
        target.nodes.front().latencyMilliseconds.reset();
        target.nodes.push_back({NodeId{7}, "New", "HTTP", false, 77});
        state.nodeGroups.front().nodes.front().latencyMilliseconds.reset();
        state.nodeGroups.back().lastRefresh.reset();
        QVERIFY(!stream.publishSource(id, success, state));
        ++target.updatedAtUtc;
        auto wrong = state;
        wrong.runtimeRevision = RuntimeRevision{3};
        QVERIFY(!stream.publishSource(id, success, wrong));
        wrong = state;
        wrong.nodeGroups[2].nodes.front().displayName = "Cross-group";
        QVERIFY(!stream.publishSource(id, success, wrong));
        wrong = state;
        wrong.nodeGroups[1].nodes.front().protocolSummary = "VLESS";
        QVERIFY(!stream.publishSource(id, success, wrong));
        wrong = state;
        wrong.nodeGroups[1].nodes.front().favorite = false;
        QVERIFY(!stream.publishSource(id, success, wrong));
        QCOMPARE(stream.snapshot().eventSequence, 0u);
        QVERIFY(stream.publishSource(id, success, state));
        QVERIFY(!stream.publishSource(id, success, state));
        QVERIFY(!stream.publishSource(id, failure, state));
        QVERIFY(stream.publishSource(id, failure));
        QVERIFY(!stream.finishRefreshBatch(id));
        QVERIFY(stream.publishSource(id, skipped));
        QVERIFY(stream.find(instance, id).validPending());
        QVERIFY(stream.finishRefreshBatch(id));
        QVERIFY(!stream.finishRefreshBatch(id) && !stream.publishSource(id, skipped));
        const auto result = stream.find(instance, id);
        QVERIFY(result.validTerminal() && result.status == RequestStatus::failed &&
                result.error->code == "SERVICE.UNAVAILABLE" && result.batchId == pending.batchId &&
                result.operationId == pending.operationId && result.eventSequence == 4);
        const std::vector<SubscriptionRefreshResult> expected{success, failure, skipped};
        QVERIFY(result.refreshResults == expected);
        const auto after = stream.snapshot();
        QVERIFY(after.catalogAvailable && after.pendingRequestIds.empty() &&
                after.recentRequestResults.size() == 1 &&
                after.catalogRevision == CatalogRevision{7});
        QVERIFY(!after.nodeGroups[0].lastRefresh &&
                after.nodeGroups[0].nodes.front().latencyMilliseconds == 9 &&
                after.nodeGroups[1].nodes.front().latencyMilliseconds == 17 &&
                !after.nodeGroups[1].nodes.back().latencyMilliseconds &&
                after.nodeGroups[2].lastRefresh == failure &&
                after.nodeGroups[3].lastRefresh == priorError);
        auto subscription = stream.subscribe(
            {instance, 0},
            [&events, log = std::vector<DesktopEvent>{}](DesktopEvent event) mutable {
                log.push_back(std::move(event));
                if (log.size() == 4)
                    events.set_value(std::move(log));
            });
        auto replay = events.get_future();
        QVERIFY(replay.wait_for(3s) == std::future_status::ready);
        const auto history = replay.get();
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const auto& event = history[i];
            const auto* fact = std::get_if<SubscriptionRefreshFact>(&event.payload);
            QVERIFY(fact && fact->source == expected[i] && fact->batchId == BatchId{7} &&
                    fact->requestId == id && event.eventSequence == i + 1 &&
                    event.catalogSnapshot && event.catalogSnapshot->eventSequence == i + 1 &&
                    event.catalogSnapshot->pendingRequestIds.size() == 1);
        }
        QVERIFY(!history.front().catalogSnapshot->nodeGroups[2].lastRefresh &&
                history.back().catalogSnapshot->pendingRequestIds.empty() &&
                std::get<RequestResult>(history.back().payload).refreshResults == expected);
    }

    void batchFailureSurvivesExpiryAndRenameUntilThatSourceSucceeds() {
        DesktopStateStream stream;
        auto state = subscriptions();
        stream.initializeCatalog(state);
        const auto instance = stream.instance();
        const RequestId id{1};
        QVERIFY(startBatch(stream, id));
        const SubscriptionRefreshResult failed{SubscriptionId{3}, RefreshStatus::failed,
                                               RecoveryAction::retry};
        QVERIFY(stream.publishSource(id, failed));
        QVERIFY(stream.publishSource(id, {SubscriptionId{4}, RefreshStatus::skipped}));
        QVERIFY(stream.publishSource(id, {SubscriptionId{5}, RefreshStatus::skipped}));
        QVERIFY(stream.finishRefreshBatch(id));
        for (std::uint64_t index = 0; index < DesktopStateStream::resultLimit; ++index)
            QVERIFY(publish(stream, RequestId{index + 10}));
        QVERIFY(stream.find(instance, id).status == RequestStatus::expired);
        DesktopStateStream::ReceiptReceiver receive;
        DesktopCommand rename{instance, RequestId{30},
                              RenameNodeSubscription{SubscriptionId{3}, "Renamed",
                                                     state.catalogRevision, state.runtimeRevision}};
        auto ticket = stream.reserve(rename, true, receive);
        QVERIFY(stream.decide(rename, ticket).execute);
        ++state.catalogRevision.value;
        state.nodeGroups[1].displayName = "Renamed";
        QVERIFY(stream.finishCatalog(instance, rename.requestId, state));
        DesktopCommand retry{instance, RequestId{31},
                             RefreshNodeSubscription{SubscriptionId{3}, state.catalogRevision,
                                                     state.runtimeRevision}};
        ticket = stream.reserve(retry, true, receive);
        QVERIFY(stream.decide(retry, ticket).execute);
        QVERIFY(stream.snapshot().nodeGroups[1].lastRefresh == failed);
        ++state.catalogRevision.value;
        ++state.nodeGroups[1].updatedAtUtc;
        QVERIFY(stream.finishCatalog(instance, retry.requestId, state));
        QVERIFY(!stream.publishSource(id, failed));
        const auto after = stream.snapshot();
        QVERIFY(after.nodeGroups[1].recoveryAction() == RecoveryAction::none &&
                after.nodeGroups[1].displayName == "Renamed" &&
                after.nodeGroups[1].lastRefresh->refreshStatus == RefreshStatus::succeeded &&
                after.nodeGroups[2].lastRefresh->refreshStatus == RefreshStatus::skipped);
    }

    void batchVerificationCanOnlyRepairTheCheckingSource() {
        for (bool committed : {false, true}) {
            DesktopStateStream stream;
            auto state = subscriptions();
            stream.initializeCatalog(state);
            const RequestId id{2};
            QVERIFY(startBatch(stream, id));
            ++state.catalogRevision.value;
            ++state.nodeGroups[1].updatedAtUtc;
            QVERIFY(stream.publishSource(id, {SubscriptionId{3}, RefreshStatus::succeeded}, state));
            QVERIFY(stream.publishSource(
                id, {SubscriptionId{4}, RefreshStatus::checking, RecoveryAction::verify}));
            QVERIFY(!stream.catalogAvailable());
            QVERIFY(!stream.publishSource(
                id, {SubscriptionId{5}, RefreshStatus::failed, RecoveryAction::retry}));
            QVERIFY(stream.publishSource(id, {SubscriptionId{5}, RefreshStatus::skipped}));
            QVERIFY(stream.finishRefreshBatch(id));
            const auto result = stream.find(stream.instance(), id);
            QVERIFY(result.validTerminal() && result.status == RequestStatus::failed &&
                    result.error->code == "RUNTIME.UNCONFIRMED" &&
                    result.refreshResults[1].refreshStatus == RefreshStatus::checking);
            const auto blocked = stream.snapshot();
            QVERIFY(blocked.catalogVerification && blocked.catalogVerification->requestId == id &&
                    blocked.nodeGroups[2].recoveryAction() == RecoveryAction::verify &&
                    blocked.nodeGroups[3].lastRefresh->refreshStatus == RefreshStatus::skipped);
            auto wrong = state;
            ++wrong.catalogRevision.value;
            ++wrong.nodeGroups[3].updatedAtUtc;
            stream.reconcileCatalog(wrong, CatalogCommitStatus::committed);
            QVERIFY(!stream.catalogAvailable() && stream.snapshot().eventSequence == 4);
            if (committed) {
                ++state.catalogRevision.value;
                ++state.nodeGroups[2].updatedAtUtc;
                state.nodeGroups[2].nodes.front().displayName = "B2";
            }
            state.nodeGroups[2].nodes.front().latencyMilliseconds.reset();
            const auto outcome =
                committed ? CatalogCommitStatus::committed : CatalogCommitStatus::notCommitted;
            stream.reconcileCatalog(state, outcome);
            const auto after = stream.snapshot();
            QVERIFY(after.catalogAvailable && after.catalogVerification->status == outcome &&
                    after.eventSequence == 5 &&
                    after.nodeGroups[2].nodes.front().latencyMilliseconds == 25);
            QVERIFY(after.nodeGroups[1].lastRefresh->refreshStatus == RefreshStatus::succeeded &&
                    after.nodeGroups[2].lastRefresh->refreshStatus ==
                        (committed ? RefreshStatus::succeeded : RefreshStatus::failed) &&
                    after.nodeGroups[3].lastRefresh->refreshStatus == RefreshStatus::skipped);
            const auto original = stream.find(stream.instance(), id);
            QVERIFY(original.eventSequence == result.eventSequence &&
                    original.refreshResults == result.refreshResults);
        }
    }

    void batchCompletesOrCancelsWithoutOverwritingPreviousFailures() {
        for (bool cancel : {false, true}) {
            DesktopStateStream stream;
            auto state = subscriptions();
            const SubscriptionRefreshResult old{SubscriptionId{4}, RefreshStatus::failed,
                                                RecoveryAction::retry};
            state.nodeGroups[2].lastRefresh = old;
            stream.initializeCatalog(state);
            const RequestId id{1};
            QVERIFY(startBatch(stream, id));
            for (std::size_t i = 1; i < state.nodeGroups.size(); ++i) {
                auto& group = state.nodeGroups[i];
                const auto source = *group.subscriptionId;
                if (!cancel || i == 1) {
                    ++state.catalogRevision.value;
                    ++group.updatedAtUtc;
                    QVERIFY(stream.publishSource(id, {source, RefreshStatus::succeeded}, state));
                } else {
                    if (i == 3)
                        QVERIFY(!stream.publishSource(id, {source, RefreshStatus::cancelled}));
                    QVERIFY(stream.publishSource(
                        id, {source, i == 2 ? RefreshStatus::cancelled : RefreshStatus::skipped}));
                }
            }
            QVERIFY(stream.finishRefreshBatch(id));
            const auto result = stream.find(stream.instance(), id);
            QVERIFY(result.validTerminal() && !result.error &&
                    result.status ==
                        (cancel ? RequestStatus::cancelled : RequestStatus::succeeded));
            const auto after = stream.snapshot();
            QCOMPARE(after.catalogRevision.value, cancel ? 7u : 9u);
            QVERIFY(after.nodeGroups[2].recoveryAction() ==
                    (cancel ? RecoveryAction::retry : RecoveryAction::none));
        }
    }

    void renameVerificationPreservesMeasurementsForBothOutcomes() {
        for (bool committed : {true, false}) {
            DesktopStateStream stream;
            DesktopStateStream::CatalogProjection state{CatalogRevision{4},
                                                        RuntimeRevision{3},
                                                        NodeId{2},
                                                        {{GroupId{2},
                                                          "Pacific",
                                                          {{NodeId{2}, "Manual", "HTTP", true, 37}},
                                                          SubscriptionId{2},
                                                          {},
                                                          1700000000}}};
            stream.initializeCatalog(state);
            const auto instance = stream.instance();
            DesktopCommand command{instance, RequestId{1},
                                   RenameNodeSubscription{SubscriptionId{2}, "　Work ",
                                                          state.catalogRevision,
                                                          state.runtimeRevision}};
            DesktopStateStream::ReceiptReceiver receiver;
            const auto ticket = stream.reserve(command, true, receiver);
            QVERIFY(stream.decide(command, ticket).execute);
            QVERIFY(stream.finishCatalog(instance, command.requestId, {}, "RUNTIME.UNCONFIRMED"));
            state.nodeGroups.front().nodes.front().latencyMilliseconds.reset();
            if (committed)
                state.catalogRevision = CatalogRevision{5};
            auto status =
                committed ? CatalogCommitStatus::committed : CatalogCommitStatus::notCommitted;
            state.nodeGroups.front().displayName = "Unexpected";
            stream.reconcileCatalog(state, status);
            QVERIFY(!stream.catalogAvailable());
            state.nodeGroups.front().displayName = committed ? "Work" : "Pacific";
            stream.reconcileCatalog(state, status);
            const auto current = stream.snapshot();
            QVERIFY(current.catalogAvailable && current.catalogVerification &&
                    current.catalogVerification->status == status);
            QVERIFY(current.nodeGroups.front().nodes.front().latencyMilliseconds == 37);
            QVERIFY(stream.find(instance, command.requestId).status == RequestStatus::failed);
        }
    }

    void subscriptionRenameCannotChangeMembersSelectionOrTime() {
        DesktopStateStream stream;
        DesktopStateStream::CatalogProjection state{CatalogRevision{4},
                                                    RuntimeRevision{3},
                                                    NodeId{2},
                                                    {{GroupId{2},
                                                      "Pacific",
                                                      {{NodeId{2}, "Manual", "HTTP", true, 37}},
                                                      SubscriptionId{2},
                                                      {},
                                                      1700000000}}};
        stream.initializeCatalog(state);
        const auto instance = stream.instance();
        DesktopCommand command{instance, RequestId{1},
                               RenameNodeSubscription{SubscriptionId{2}, "Work",
                                                      state.catalogRevision,
                                                      state.runtimeRevision}};
        DesktopStateStream::ReceiptReceiver receiver;
        const auto ticket = stream.reserve(command, true, receiver);
        QVERIFY(stream.decide(command, ticket).execute);
        state.catalogRevision = CatalogRevision{5};
        auto& group = state.nodeGroups.front();
        group.displayName = "Work";
        group.nodes.front().latencyMilliseconds.reset();
        ++group.updatedAtUtc;
        QVERIFY(!stream.finishCatalog(instance, command.requestId, state));
        --group.updatedAtUtc;
        group.nodes.front().displayName = "Other";
        QVERIFY(!stream.finishCatalog(instance, command.requestId, state));
        group.nodes.front().displayName = "Manual";
        group.displayName = "Wrong";
        QVERIFY(!stream.finishCatalog(instance, command.requestId, state));
        group.displayName = "Work";
        QCOMPARE(stream.snapshot().nodeGroups.front().displayName, "Pacific");
        QVERIFY(stream.finishCatalog(instance, command.requestId, state));
        const auto current = stream.snapshot();
        QCOMPARE(current.selectedNodeId, NodeId{2});
        QCOMPARE(current.nodeGroups.front().displayName, "Work");
        QVERIFY(current.nodeGroups.front().nodes.front().latencyMilliseconds == 37);
        const auto result = stream.find(instance, command.requestId);
        QVERIFY(result.operationKind == OperationKind::renameNodeSubscription &&
                result.targetSubscriptionId == SubscriptionId{2});
    }

    void singleRefreshPreservesOtherGroupsAndAcceptsOnlyMatchingRecovery() {
        DesktopStateStream stream;
        DesktopStateStream::CatalogProjection state{
            CatalogRevision{5},
            RuntimeRevision{2},
            NodeId{4},
            {{GroupId{1}, "Local", {{NodeId{2}, "A", "HTTP", false, 13}}},
             {GroupId{3},
              "Work",
              {{NodeId{4}, "B", "HTTP", true, 17}},
              SubscriptionId{3},
              {},
              91}}};
        stream.initializeCatalog(state, {}, false, false, false, false, false, true);
        const auto sdk = stream.instance();
        const auto admit = [&](RequestId id) {
            DesktopCommand cmd{
                sdk, id,
                RefreshNodeSubscription{SubscriptionId{3}, CatalogRevision{5}, RuntimeRevision{2}}};
            DesktopStateStream::ReceiptReceiver receiver;
            const auto ticket = stream.reserve(cmd, true, receiver);
            return stream.decide(cmd, ticket).execute;
        };
        QVERIFY(admit(RequestId{1}));
        QVERIFY(stream.find(sdk, RequestId{1}).validPending());
        QVERIFY(stream.finishCatalog(sdk, RequestId{1}, {}, "SERVICE.UNAVAILABLE"));
        auto result = stream.find(sdk, RequestId{1});
        QVERIFY(result.validTerminal() && result.refreshResults.size() == 1);
        auto failed = stream.snapshot();
        QVERIFY(!failed.nodeGroups[0].lastRefresh &&
                failed.nodeGroups[1].recoveryAction() == RecoveryAction::retry);
        QVERIFY(admit(RequestId{2}));
        state.catalogRevision = CatalogRevision{6};
        state.nodeGroups.back().nodes.front().displayName = "New";
        QVERIFY(!stream.finishCatalog(sdk, RequestId{2}, state));
        ++state.nodeGroups.back().updatedAtUtc;
        state.nodeGroups.front().nodes.front().displayName = "Other";
        QVERIFY(!stream.finishCatalog(sdk, RequestId{2}, state));
        QVERIFY(stream.finishCatalog(sdk, RequestId{2}, {}, "RUNTIME.UNCONFIRMED"));
        stream.reconcileCatalog(state, CatalogCommitStatus::committed);
        QVERIFY(!stream.catalogAvailable());
        state.nodeGroups.front().nodes.front().displayName = "A";
        stream.reconcileCatalog(state, CatalogCommitStatus::committed);
        const auto after = stream.snapshot();
        QVERIFY(after.catalogAvailable && after.nodeGroups.back().lastRefresh &&
                after.nodeGroups.back().lastRefresh->refreshStatus == RefreshStatus::succeeded);
        QVERIFY(after.nodeGroups.front().nodes.front().latencyMilliseconds == 13);
        QCOMPARE(after.recentRequestResults.size(), 2u);
    }

    void subscriptionAppendKeepsThePreviousMeasurementAndSelection() {
        DesktopStateStream stream;
        DesktopStateStream::CatalogProjection state{
            CatalogRevision{4},
            RuntimeRevision{3},
            NodeId{2},
            {{GroupId{1}, "本地", {{NodeId{2}, "Manual", "HTTP", true, 37}}}}};
        stream.initializeCatalog(state);
        const auto instance = stream.instance();
        DesktopCommand save{instance, RequestId{1},
                            CommitImport{PreviewToken{3ull << 62}, state.catalogRevision,
                                         state.runtimeRevision, false, false, true}};
        DesktopStateStream::ReceiptReceiver receiver;
        const auto ticket = stream.reserve(save, true, receiver);
        QVERIFY(stream.decide(save, ticket).execute);
        state.catalogRevision = CatalogRevision{5};
        state.nodeGroups.front().nodes.front().latencyMilliseconds.reset();
        state.nodeGroups.push_back(
            {GroupId{5}, "Work", {{NodeId{5}, "Edge", "SOCKS5"}}, SubscriptionId{5}});
        QVERIFY(!stream.finishCatalog(instance, save.requestId, state));
        state.nodeGroups.back().updatedAtUtc = 1700000000;
        state.nodeGroups.back().nodes.front().nodeId = NodeId{2};
        QVERIFY(!stream.finishCatalog(instance, save.requestId, state));
        state.nodeGroups.back().nodes.front().nodeId = NodeId{5};
        state.nodeGroups.front().nodes.front().favorite = false;
        QVERIFY(!stream.finishCatalog(instance, save.requestId, state));
        state.nodeGroups.front().nodes.front().favorite = true;
        state.selectedNodeId = NodeId{5};
        QVERIFY(!stream.finishCatalog(instance, save.requestId, state));
        state.selectedNodeId = NodeId{2};
        QVERIFY(stream.finishCatalog(instance, save.requestId, state));
        const auto groups = stream.publishedGroups(CatalogRevision{5});
        QCOMPARE(groups.size(), 2u);
        QVERIFY(groups[0].nodes[0].latencyMilliseconds == 37);
        QVERIFY(stream.publishedGroups(CatalogRevision{4}).empty());
        QCOMPARE(stream.snapshot().selectedNodeId, NodeId{2});
    }

    void legacyProjectionMayOmitRulesAndEmptyCatalogCanAppendOneProfile() {
        DesktopStateStream legacy;
        legacy.initializeCatalog({CatalogRevision{1}, RuntimeRevision{1}, {}, {}});
        const auto previous = legacy.snapshot();
        QVERIFY(previous.catalogAvailable && previous.routingProfiles.empty() &&
                !previous.defaultRoutingProfileId && !previous.activeRoutingProfileId);

        std::promise<DesktopEvent> received;
        DesktopStateStream stream;
        DesktopStateStream::CatalogProjection projection{
            CatalogRevision{1}, RuntimeRevision{1}, {}, {}, {{1, "default.conf", 0, 11}}, 1, 1};
        stream.initializeCatalog(projection);
        const auto before = stream.snapshot();
        const auto id = stream.instance();
        const CommitImport commit{PreviewToken{1ull << 62}, before.catalogRevision,
                                  before.runtimeRevision, false, true};
        DesktopCommand save{id, RequestId{4}, commit};
        DesktopStateStream::ReceiptReceiver receiver;
        const auto reserved = stream.reserve(save, true, receiver);
        QVERIFY(stream.decide(save, reserved).execute);
        QVERIFY(!stream.finishCatalog(id, save.requestId, projection));
        projection.catalogRevision = CatalogRevision{2};
        projection.routingProfiles.push_back({2, "Work.conf", 1711111111, 11});
        projection.activeRoutingProfileId = 2;
        QVERIFY(!stream.finishCatalog(id, save.requestId, projection));
        projection.activeRoutingProfileId = 1;
        projection.runtimeRevision = RuntimeRevision{2};
        QVERIFY(!stream.finishCatalog(id, save.requestId, projection));
        projection.runtimeRevision = RuntimeRevision{1};
        projection.routingProfiles[0].displayName = "changed.conf";
        QVERIFY(!stream.finishCatalog(id, save.requestId, projection));
        projection.routingProfiles[0].displayName = "default.conf";
        QVERIFY(stream.snapshot().eventSequence == 0);
        QVERIFY(stream.finishCatalog(id, save.requestId, projection));
        QVERIFY(!stream.finishCatalog(id, save.requestId, projection));
        const auto subscription = stream.subscribe(
            {id, 0}, [&](DesktopEvent value) { received.set_value(std::move(value)); });
        auto future = received.get_future();
        QVERIFY(future.wait_for(3s) == std::future_status::ready);
        const auto event = future.get();
        QVERIFY(event.catalogSnapshot && event.catalogSnapshot->nodeGroups.empty() &&
                event.catalogSnapshot->routingProfiles == projection.routingProfiles &&
                event.catalogSnapshot->defaultRoutingProfileId == 1 &&
                event.catalogSnapshot->activeRoutingProfileId == 1 &&
                event.catalogSnapshot->runtimeRevision == before.runtimeRevision &&
                event.catalogSnapshot->catalogRevision == projection.catalogRevision);
        QVERIFY(before.routingProfiles.size() == 1 && stream.settled());
    }

    void changingProbeMethodNeedsAnExactReadbackAndCannotProduceASample() {
        DesktopStateStream stream;
        DesktopPreferences initial{5, DesktopLanguage::English};
        initial.logRetention = DesktopLogRetention::Days7;
        initial.probeMethod = DesktopProbeMethod::Http;
        stream.initializeCatalog({CatalogRevision{2},
                                  RuntimeRevision{3},
                                  NodeId{1},
                                  {{GroupId{1}, "A", {{NodeId{1}, "one", "HTTP", false, 27}}}}},
                                 initial, true);
        DesktopCommand command{stream.instance(), RequestId{1},
                               UpdateDesktopPreferences{5, DesktopProbeMethod::Icmp}};
        DesktopStateStream::ReceiptReceiver receiver;
        const auto registration = stream.reserve(command, true, receiver);
        QVERIFY(stream.decide(command, registration).execute);
        auto candidate = initial;
        ++candidate.preferenceRevision;
        QVERIFY(!stream.finishPreferences(command.requestId, candidate));
        candidate.probeMethod = DesktopProbeMethod::Icmp;
        candidate.logRetention = DesktopLogRetention::Off;
        QVERIFY(!stream.finishPreferences(command.requestId, candidate));
        QVERIFY(stream.preferences() == initial && stream.snapshot().eventSequence == 0);
        candidate.logRetention = initial.logRetention;
        QVERIFY(stream.finishPreferences(command.requestId, candidate));
        const auto snapshot = stream.snapshot();
        QVERIFY(snapshot.preferences == candidate && snapshot.eventSequence == 1 &&
                snapshot.measurementAvailable && snapshot.selectedNodeId == NodeId{1});
        QCOMPARE(snapshot.nodeGroups.front().nodes.front().latencyMilliseconds.value_or(0), 27u);
    }

    void retentionRequiresExactReadbackAndNeverPublishesAClear() {
        DesktopStateStream stream;
        DesktopPreferences initial{1, DesktopLanguage::English};
        stream.initializeCatalog({CatalogRevision{3}, RuntimeRevision{2}, {}, {}}, initial);
        DesktopCommand command{stream.instance(), RequestId{1},
                               UpdateDesktopPreferences{1, DesktopLogRetention::Days30}};
        DesktopStateStream::ReceiptReceiver receiver;
        const auto registration = stream.reserve(command, true, receiver);
        QVERIFY(stream.decide(command, registration).execute);
        auto confirmed = initial;
        ++confirmed.preferenceRevision;
        confirmed.logRetention = DesktopLogRetention::Days7;
        QVERIFY(!stream.finishPreferences(command.requestId, confirmed));
        confirmed.logRetention = DesktopLogRetention::Days30;
        confirmed.gentlePolicy = false;
        QVERIFY(!stream.finishPreferences(command.requestId, confirmed));
        QVERIFY(stream.preferences() == initial && stream.snapshot().eventSequence == 0);
        confirmed.gentlePolicy = true;
        QVERIFY(stream.finishPreferences(command.requestId, confirmed));
        auto result = stream.find(stream.instance(), command.requestId);
        QVERIFY(result.operationKind == OperationKind::updateDesktopPreferences &&
                result.status == RequestStatus::succeeded && stream.preferences() == confirmed);
    }

    void preferenceSwitchCannotRewriteAnotherOptionOrFrequency() {
        DesktopStateStream stream;
        DesktopPreferences initial{4, DesktopLanguage::English};
        stream.initializeCatalog({CatalogRevision{1}, RuntimeRevision{2}, {}, {}}, initial);
        DesktopCommand command{
            stream.instance(), RequestId{1},
            UpdateDesktopPreferences{4, SetPreferenceSwitch{PreferenceSwitch::ExcludeRoute, true}}};
        DesktopStateStream::ReceiptReceiver receiver;
        auto registration = stream.reserve(command, true, receiver);
        QVERIFY(stream.decide(command, registration).execute);
        auto expected = initial;
        expected.preferenceRevision++;
        expected.excludeRoute = true;
        for (auto member : {&DesktopPreferences::vpnReminder, &DesktopPreferences::gentlePolicy,
                            &DesktopPreferences::excludeRoute}) {
            auto wrong = expected;
            wrong.*member = !(expected.*member);
            QVERIFY(!stream.finishPreferences(command.requestId, wrong));
        }
        auto altered = expected;
        altered.profileUpdate = DesktopUpdateFrequency::Daily;
        QVERIFY(!stream.finishPreferences(command.requestId, altered));
        QVERIFY(stream.preferences() == initial && stream.snapshot().eventSequence == 0);
        QVERIFY(stream.finishPreferences(command.requestId, expected));
        QVERIFY(stream.preferences() == expected && stream.snapshot().eventSequence == 1);
    }

    void frequencyReadbackCannotChangeAnotherField() {
        using Frequency = DesktopUpdateFrequency;
        DesktopStateStream stream;
        DesktopPreferences initial{8, DesktopLanguage::English, Frequency::Daily, Frequency::Weekly,
                                   Frequency::Hours6};
        stream.initializeCatalog({CatalogRevision{7}, RuntimeRevision{4}, {}, {}}, initial);
        DesktopCommand command{
            stream.instance(), RequestId{1},
            UpdateDesktopPreferences{
                8, SetUpdateFrequency{UpdateTarget::Subscriptions, Frequency::Manual}}};
        DesktopStateStream::ReceiptReceiver receiver;
        auto registration = stream.reserve(command, true, receiver);
        QVERIFY(stream.decide(command, registration).execute);
        auto expected = initial;
        expected.preferenceRevision++;
        expected.subscriptionUpdate = Frequency::Manual;
        for (const auto member :
             {&DesktopPreferences::profileUpdate, &DesktopPreferences::regionDatabaseUpdate,
              &DesktopPreferences::subscriptionUpdate}) {
            auto wrong = expected;
            wrong.*member = Frequency::Weekly;
            QVERIFY(!stream.finishPreferences(command.requestId, wrong));
        }
        auto wrong = expected;
        wrong.language = DesktopLanguage::Default;
        QVERIFY(!stream.finishPreferences(command.requestId, wrong));
        QVERIFY(stream.preferences() == initial && stream.snapshot().eventSequence == 0);
        QVERIFY(stream.finishPreferences(command.requestId, expected));
        QVERIFY(stream.preferences() == expected && stream.snapshot().eventSequence == 1);
    }

    void preferencesFreezeOnlyTheConfirmedLanguageAtTheTerminalWatermark() {
        std::promise<DesktopEvent> replay;
        DesktopStateStream stream;
        const auto instance = stream.instance();
        const DesktopPreferences initial{1, DesktopLanguage::Default};
        stream.initializeCatalog({CatalogRevision{7}, RuntimeRevision{4}, {}, {}}, initial);
        DesktopCommand command{instance, RequestId{1},
                               UpdateDesktopPreferences{1, DesktopLanguage::English}};
        DesktopStateStream::ReceiptReceiver receiver;
        auto registration = stream.reserve(command, true, receiver);
        QVERIFY(stream.decide(command, registration).execute);
        const auto pending = stream.find(instance, command.requestId);
        QVERIFY(pending.validPending() &&
                pending.operationKind == OperationKind::updateDesktopPreferences);
        QVERIFY(!stream.finishCatalog(instance, command.requestId, {}, "STATE.CONFLICT"));
        const DesktopPreferences english{2, DesktopLanguage::English};
        QVERIFY(!stream.finishPreferences(command.requestId, initial));
        QVERIFY(!stream.finishPreferences(command.requestId,
                                          DesktopPreferences{2, DesktopLanguage::Default}));
        QVERIFY(!stream.finishPreferences(command.requestId, english, "SERVICE.UNAVAILABLE"));
        QVERIFY(!stream.finishPreferences(command.requestId, {}, "private exception"));
        QVERIFY(stream.snapshot().eventSequence == 0 && stream.preferences() == initial);
        QVERIFY(stream.finishPreferences(command.requestId, english));
        QVERIFY(!stream.finishPreferences(command.requestId, english));

        command.requestId = RequestId{2};
        command.payload = UpdateDesktopPreferences{2, DesktopLanguage::SimplifiedChinese};
        registration = stream.reserve(command, true, receiver);
        QVERIFY(stream.decide(command, registration).execute);
        const DesktopPreferences chinese{3, DesktopLanguage::SimplifiedChinese};
        QVERIFY(stream.finishPreferences(command.requestId, chinese));
        auto subscription = stream.subscribe({instance, 0}, [&](DesktopEvent event) {
            if (event.eventSequence == 1)
                replay.set_value(std::move(event));
        });
        auto future = replay.get_future();
        QVERIFY(future.wait_for(3s) == std::future_status::ready);
        const auto first = future.get();
        const auto& result = std::get<RequestResult>(first.payload);
        QVERIFY(result.status == RequestStatus::succeeded && result.eventSequence == 1 &&
                result.operationKind == OperationKind::updateDesktopPreferences);
        QVERIFY(first.catalogSnapshot && first.catalogSnapshot->preferences == english &&
                first.catalogSnapshot->pendingRequestIds.empty() &&
                first.catalogSnapshot->eventSequence == 1);
        const auto latest = stream.snapshot();
        QVERIFY(latest.preferences == chinese && latest.eventSequence == 2 &&
                latest.catalogRevision == CatalogRevision{7} &&
                latest.runtimeRevision == RuntimeRevision{4});
    }

    void preferenceVerificationIsASeparateFactAndCannotReverseTheFailure() {
        std::promise<DesktopEvent> first, second;
        DesktopStateStream stream;
        const auto instance = stream.instance();
        const DesktopPreferences initial{5, DesktopLanguage::Default};
        const DesktopPreferences newer{7, DesktopLanguage::SimplifiedChinese};
        stream.initializeCatalog({CatalogRevision{7}, RuntimeRevision{4}, {}, {}}, initial);
        DesktopCommand command{instance, RequestId{1},
                               UpdateDesktopPreferences{5, DesktopLanguage::English}};
        DesktopStateStream::ReceiptReceiver receiver;
        auto registration = stream.reserve(command, true, receiver);
        QVERIFY(stream.decide(command, registration).execute);
        stream.reconcilePreferences(command.requestId, newer);
        QVERIFY(stream.preferences() == initial && stream.snapshot().eventSequence == 0);
        QVERIFY(stream.finishPreferences(command.requestId, {}, "STATE.CONFLICT"));
        stream.reconcilePreferences(RequestId{2}, newer);
        stream.reconcilePreferences(command.requestId, {5, DesktopLanguage::English});
        QVERIFY(stream.preferences() == initial && stream.snapshot().eventSequence == 1);
        stream.reconcilePreferences(command.requestId, newer);
        stream.reconcilePreferences(command.requestId, initial);
        stream.reconcilePreferences(command.requestId, newer);
        QVERIFY(stream.preferences() == newer && stream.snapshot().eventSequence == 2);
        const auto original = stream.find(instance, command.requestId);
        QVERIFY(original.status == RequestStatus::failed && original.eventSequence == 1);
        auto subscription = stream.subscribe({instance, 0}, [&](DesktopEvent event) {
            (event.eventSequence == 1 ? first : second).set_value(std::move(event));
        });
        auto failure = first.get_future();
        auto verification = second.get_future();
        QVERIFY(failure.wait_for(3s) == std::future_status::ready);
        QVERIFY(verification.wait_for(3s) == std::future_status::ready);
        const auto failed = failure.get();
        const auto verified = verification.get();
        QVERIFY(std::holds_alternative<RequestResult>(failed.payload) && failed.catalogSnapshot &&
                failed.catalogSnapshot->preferences == initial);
        QVERIFY(std::holds_alternative<RuntimeStateReconciled>(verified.payload) &&
                verified.catalogSnapshot && verified.catalogSnapshot->preferences == newer &&
                verified.catalogSnapshot->recentRequestResults.size() == 1);
    }

    void latencyPublishesOneCompleteProjectionOrNothing() {
        DesktopStateStream stream;
        auto instance = stream.instance();
        stream.initializeCatalog(
            {CatalogRevision{2},
             RuntimeRevision{3},
             NodeId{1},
             {{GroupId{1}, "A", {{NodeId{1}, "one", "HTTP"}, {NodeId{2}, "two", "VLESS"}}}}});
        DesktopCommand test{instance, RequestId{42},
                            TestNodeLatency{{NodeId{2}}, BatchId{7}, CatalogRevision{2}}};
        DesktopStateStream::ReceiptReceiver receiver;
        auto reservation = stream.reserve(test, true, receiver);
        QVERIFY(stream.decide(test, reservation).execute);
        QVERIFY(!stream.finishCatalog(instance, test.requestId, {}, "STATE.CONFLICT"));
        DesktopStateStream::Measurements values{{NodeId{1}, {9, {}}}};
        QVERIFY(!stream.finishLatency(test.requestId, CatalogRevision{2}, values));
        values = {{NodeId{2}, {9, MeasurementFailure::timeout}}};
        QVERIFY(!stream.finishLatency(test.requestId, CatalogRevision{2}, values));
        values = {{NodeId{2}, {9, {}}}};
        QVERIFY(!stream.finishLatency(test.requestId, CatalogRevision{3}, values));
        QVERIFY(stream.finishLatency(test.requestId, CatalogRevision{2}, values));
        QVERIFY(!stream.finishLatency(test.requestId, CatalogRevision{2}, values));
        const auto final = stream.snapshot();
        QVERIFY(final.selectedNodeId == NodeId{1} && final.eventSequence == 1 &&
                final.runtimeRevision == RuntimeRevision{3});
        QVERIFY(!final.nodeGroups.front().nodes.front().latencyMilliseconds);
        QVERIFY(final.nodeGroups.front().nodes.back().latencyMilliseconds == 9);
    }

    void groupLookupBindsLatencyToPublishedRevision() {
        DesktopStateStream stream;
        stream.initializeCatalog({CatalogRevision{5},
                                  RuntimeRevision{3},
                                  NodeId{6},
                                  {{GroupId{1}, "本地", {{NodeId{6}, "A", "HTTP", false, 37}}}}});
        QVERIFY(!stream.publishedGroup(CatalogRevision{4}, GroupId{1}));
        QVERIFY(!stream.publishedGroup(CatalogRevision{5}, GroupId{2}));
        const auto* group = stream.publishedGroup(CatalogRevision{5}, GroupId{1});
        QVERIFY(group && group->nodes.front().latencyMilliseconds == 37);
    }

    void startFreezesResultAndOutletAtOneWatermark() {
        std::promise<DesktopEvent> delivered;
        DesktopStateStream stream;
        stream.initializeCatalog({CatalogRevision{2},
                                  RuntimeRevision{2},
                                  NodeId{2},
                                  {{GroupId{1}, "本地", {{NodeId{2}, "A", "HTTP"}}}}});
        const auto instance = stream.instance();
        DesktopCommand start{
            instance, RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{2}, RuntimeRevision{2}}};
        DesktopStateStream::ReceiptReceiver receiver;
        auto reservation = stream.reserve(start, true, receiver);
        QVERIFY(stream.decide(start, reservation).execute);
        QVERIFY(!stream.finishStop(instance, start.requestId, true));
        QVERIFY(!stream.finishStart(instance, start.requestId, {}));
        QVERIFY(!stream.finishStart(instance, start.requestId, RuntimeGeneration{0}));
        QVERIFY(!stream.finishStart(instance, start.requestId, RuntimeGeneration{1},
                                    "SERVICE.UNAVAILABLE"));
        QVERIFY(!stream.finishStart(instance, start.requestId, {}, "private exception"));
        QVERIFY(stream.snapshot().eventSequence == 0 && !stream.settled());
        QVERIFY(stream.finishStart(instance, start.requestId, RuntimeGeneration{1}));
        QVERIFY(!stream.finishStart(instance, start.requestId, RuntimeGeneration{1}));
        QVERIFY(publish(stream, RequestId{2}));
        auto subscription = stream.subscribe({instance, 0}, [&](DesktopEvent event) {
            if (event.eventSequence == 1)
                delivered.set_value(std::move(event));
        });
        auto reply = delivered.get_future();
        QVERIFY(reply.wait_for(3s) == std::future_status::ready);
        const auto event = reply.get();
        const auto& result = std::get<RequestResult>(event.payload);
        QVERIFY(result.status == RequestStatus::succeeded &&
                result.eventSequence == event.eventSequence);
        QVERIFY(event.catalogSnapshot &&
                event.catalogSnapshot->eventSequence == event.eventSequence);
        QVERIFY(event.catalogSnapshot->connectionEnabled &&
                event.catalogSnapshot->activeNodeId == NodeId{2});
        QVERIFY(event.catalogSnapshot->runtimeGeneration == RuntimeGeneration{1});
        QVERIFY(event.catalogSnapshot->connectedAtUnixMs && !stream.snapshot().connectedAtUnixMs);
        QCOMPARE(stream.elapsedSeconds(), 0u);
        QVERIFY(event.catalogSnapshot->pendingRequestIds.empty() &&
                event.catalogSnapshot->recentRequestResults.size() == 1);
        QVERIFY(stream.settled() && !stream.snapshot().connectionEnabled &&
                stream.snapshot().eventSequence == 2);
    }

    void onlineAppendRequiresExactReadbackAndPreservesActiveNode() {
        DesktopStateStream stream;
        const auto sdk = stream.instance();
        DesktopStateStream::CatalogProjection prior{
            CatalogRevision{2},
            RuntimeRevision{2},
            NodeId{2},
            {{GroupId{1}, "Local", {{NodeId{2}, "A", "HTTP", false, 19}}}}};
        stream.initializeCatalog(prior, {}, false, true, false, true);
        const auto admit = [&](RequestId id, CommandPayload payload) {
            DesktopStateStream::ReceiptReceiver receive;
            DesktopCommand cmd{sdk, id, std::move(payload)};
            const auto registration = stream.reserve(cmd, true, receive);
            return stream.decide(cmd, registration).execute;
        };
        QVERIFY(!stream.onlineAppendGeneration());
        QVERIFY(admit(RequestId{1}, SetConnectionEnabled{true, NodeId{2}, CatalogRevision{2},
                                                         RuntimeRevision{2}}));
        QVERIFY(stream.finishStart(sdk, RequestId{1}, RuntimeGeneration{8}));
        QVERIFY(!stream.onlineSelectionGeneration());
        QVERIFY(stream.onlineAppendGeneration() == RuntimeGeneration{8});
        QVERIFY(admit(RequestId{2},
                      CommitImport{PreviewToken{7}, CatalogRevision{2}, RuntimeRevision{2}}));
        auto next = prior;
        next.catalogRevision = CatalogRevision{3};
        auto& nodes = next.nodeGroups.front().nodes;
        nodes.front().latencyMilliseconds.reset();
        QVERIFY(!stream.finishCatalog(sdk, RequestId{2}, next));
        nodes.push_back({NodeId{3}, "B", "HTTP"});
        next.selectedNodeId = NodeId{3};
        QVERIFY(!stream.finishCatalog(sdk, RequestId{2}, next));
        next.selectedNodeId = NodeId{2};
        nodes.back().nodeId = NodeId{2};
        QVERIFY(!stream.finishCatalog(sdk, RequestId{2}, next));
        nodes.back().nodeId = NodeId{3};
        QVERIFY(stream.finishCatalog(sdk, RequestId{2}, next));
        const auto after = stream.snapshot();
        QVERIFY(after.activeNodeId == NodeId{2} && after.runtimeGeneration == RuntimeGeneration{8});
        QVERIFY(after.nodeGroups.front().nodes.front().latencyMilliseconds == 19);
        QVERIFY(!stream.finishCatalog(sdk, RequestId{2}, next));
    }

    void onlineSelectionMovesBothIdsTogetherAndRevokesExpiredReturnTarget() {
        DesktopStateStream stream;
        const auto sdk = stream.instance();
        DesktopStateStream::CatalogProjection prior{
            CatalogRevision{2},
            RuntimeRevision{2},
            NodeId{2},
            {{GroupId{1}, "Local", {{NodeId{2}, "A", "HTTP"}, {NodeId{3}, "C", "HTTP"}}}}};
        stream.initializeCatalog(prior, {}, false, true, true);
        const auto admit = [&](RequestId id, CommandPayload payload) {
            DesktopStateStream::ReceiptReceiver receive;
            DesktopCommand cmd{sdk, id, std::move(payload)};
            const auto registration = stream.reserve(cmd, true, receive);
            return stream.decide(cmd, registration).execute;
        };
        QVERIFY(admit(RequestId{1}, SetConnectionEnabled{true, NodeId{2}, CatalogRevision{2},
                                                         RuntimeRevision{2}}));
        QVERIFY(stream.finishStart(sdk, RequestId{1}, RuntimeGeneration{8}));
        QVERIFY(admit(RequestId{2}, SelectNode{NodeId{3}, CatalogRevision{2}, RuntimeRevision{2}}));
        QVERIFY(!stream.finishCatalog(sdk, RequestId{2}, prior));
        QVERIFY(!stream.previousNode() && stream.snapshot().activeNodeId == NodeId{2});
        auto next = prior;
        next.selectedNodeId = NodeId{3};
        next.runtimeRevision = RuntimeRevision{3};
        QVERIFY(stream.finishCatalog(sdk, RequestId{2}, next));
        QVERIFY(stream.previousNode() == NodeId{2} && stream.snapshot().activeNodeId == NodeId{3});
        QVERIFY(stream.onlineSelectionGeneration() == RuntimeGeneration{8});
        // 旧目标不再属于发布目录，不能再交给详情页发起切回。
        next.nodeGroups.front().nodes.erase(next.nodeGroups.front().nodes.begin());
        next.catalogRevision = CatalogRevision{3};
        QVERIFY(admit(RequestId{3},
                      SetNodeFavorite{NodeId{3}, true, CatalogRevision{2}, RuntimeRevision{3}}));
        QVERIFY(stream.finishCatalog(sdk, RequestId{3}, next));
        QVERIFY(!stream.previousNode());
    }

    void exitRevokesOutletBeforeAnUncertainRelease() {
        std::vector<RuntimeGeneration> generations;
        DesktopStateStream stream([&](RuntimeGeneration id) { generations.push_back(id); });
        stream.initializeCatalog({CatalogRevision{2},
                                  RuntimeRevision{2},
                                  NodeId{2},
                                  {{GroupId{1}, "Local", {{NodeId{2}, "A", "HTTP"}}}}});
        DesktopCommand start{
            stream.instance(), RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{2}, RuntimeRevision{2}}};
        DesktopStateStream::ReceiptReceiver receiver;
        auto reservation = stream.reserve(start, true, receiver);
        QVERIFY(stream.decide(start, reservation).execute);
        QVERIFY(stream.finishStart(stream.instance(), start.requestId, RuntimeGeneration{7}));
        QVERIFY(!stream.beginSessionExit(RuntimeGeneration{6}, true));
        QVERIFY(stream.beginSessionExit(RuntimeGeneration{7}, false));
        const auto revoked = stream.snapshot();
        QVERIFY(!revoked.activeNodeId && !revoked.runtimeGeneration && !revoked.connectionEnabled);
        QVERIFY(!revoked.connectedAtUnixMs &&
                revoked.proxyLeaseState == ProxyLeaseState::releasing);
        stream.finishSessionExit(false);
        stream.finishSessionExit(true);
        const auto failed = stream.snapshot();
        QVERIFY(failed.connectionState == ConnectionState::fault &&
                failed.proxyLeaseState == ProxyLeaseState::unknown && failed.eventSequence == 3);
        QVERIFY(failed.selectedNodeId == NodeId{2} && failed.recentRequestResults.size() == 1);
        QVERIFY(generations.size() == 2 && generations.front() == RuntimeGeneration{7} &&
                !generations.back().valid());
    }

    void ordinaryCapacityDoesNotConsumeCleanupOrStopReserve() {
        DesktopStateStream stream;
        DesktopStateStream::ReceiptReceiver receiver;
        const auto instance = stream.instance();
        DesktopCommand item{
            instance, RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{2}, RuntimeRevision{2}}};
        auto first = stream.reserve(item, true, receiver);
        QVERIFY(stream.decide(item, first).execute);
        for (std::uint64_t i = 2; i <= 4096; ++i) {
            item.requestId = RequestId{i};
            QVERIFY(stream.reserve(item, true, receiver).first);
        }
        item.requestId = RequestId{4097};
        const auto busy = stream.reserve(item, true, receiver);
        QVERIFY(busy.reply && busy.reply->error && busy.reply->error->code == "REQUEST.BUSY");
        item.requestId = RequestId{1};
        const auto replay = stream.reserve(item, false, receiver);
        QVERIFY(!replay.first && replay.ingressSequence == first.ingressSequence && replay.reply &&
                replay.reply->accepted());
        for (std::uint64_t i = 4097; i <= 4224; ++i) {
            DesktopCommand cleanup{instance, RequestId{i}, CancelRequest{RequestId{1}}};
            if (i == 4097)
                cleanup.payload = ReleaseImportPreview{PreviewToken{1}};
            QVERIFY(stream.reserve(cleanup, true, receiver).first);
        }
        QVERIFY(publish(stream, RequestId{4225}));
        QVERIFY(stream.find(instance, RequestId{1}).status == RequestStatus::pending);
        QVERIFY(stream.finishStart(instance, RequestId{1}, {}, "REQUEST.CANCELLED"));
        QVERIFY(stream.find(instance, RequestId{1}).status == RequestStatus::cancelled);
    }

    void slowReceiverGetsResyncWhileResultsRemainQueryable() {
        std::promise<void> entered, resume;
        std::promise<bool> ended;
        std::promise<void> midpoint, latest;
        DesktopStateStream stream;
        auto handle = stream.subscribe(
            {stream.instance(), 0}, [&, gate = resume.get_future().share()](DesktopEvent event) {
                if (event.eventSequence == 1) {
                    entered.set_value();
                    gate.wait_for(5s);
                } else {
                    ended.set_value(std::holds_alternative<ResyncRequired>(event.payload));
                }
            });
        auto fast = stream.subscribe({stream.instance(), 0}, [&](DesktopEvent event) {
            if (event.eventSequence == 16)
                midpoint.set_value();
            if (event.eventSequence == 35 && std::holds_alternative<RequestResult>(event.payload))
                latest.set_value();
        });
        QVERIFY(publish(stream, RequestId{1}));
        QVERIFY(entered.get_future().wait_for(3s) == std::future_status::ready);
        for (std::uint64_t i = 2; i <= 35; ++i) {
            QVERIFY(publish(stream, RequestId{i}));
            if (i == 16)
                QVERIFY(midpoint.get_future().wait_for(3s) == std::future_status::ready);
        }
        QVERIFY(latest.get_future().wait_for(3s) == std::future_status::ready);
        const auto current = stream.find(stream.instance(), RequestId{35});
        resume.set_value();
        auto response = ended.get_future();
        QVERIFY(response.wait_for(3s) == std::future_status::ready && response.get());
        QVERIFY(current.status == RequestStatus::succeeded && current.eventSequence == 35);
    }

    void clearActivityPublishesOnlyOneTerminalWithoutCatalogChanges() {
        struct Case {
            std::optional<std::uint64_t> removed;
            std::optional<std::string_view> error;
            RequestStatus status;
        };
        for (const auto& expected :
             {Case{3, {}, RequestStatus::succeeded}, Case{0, {}, RequestStatus::succeeded},
              Case{{}, "REQUEST.CANCELLED", RequestStatus::cancelled},
              Case{{}, "SERVICE.UNAVAILABLE", RequestStatus::failed}}) {
            std::promise<DesktopEvent> received;
            DesktopStateStream stream;
            stream.initializeCatalog(subscriptions());
            const auto before = stream.snapshot();
            const auto sdk = stream.instance();
            DesktopStateStream::ReceiptReceiver receive;
            DesktopCommand command{sdk, RequestId{8},
                                   ClearActivityLogs{LogCategory::dns, ClearToken{19}}};
            const auto id = command.requestId;
            const auto registration = stream.reserve(command, true, receive);
            QVERIFY(stream.decide(command, registration).execute);
            stream.markCancellable(id, true);
            const auto pending = stream.find(sdk, id);
            QVERIFY(pending.validPending() && pending.cancellable &&
                    pending.operationKind == OperationKind::clearActivityLogs &&
                    !pending.clearedLogCount);
            QVERIFY(!stream.finishCatalog(sdk, id, {}, "REQUEST.CANCELLED"));
            QVERIFY(!stream.finishActivityClear(id, {}, {}));
            QVERIFY(!stream.finishActivityClear(id, 0, "SERVICE.UNAVAILABLE"));
            QVERIFY(stream.finishActivityClear(id, expected.removed, expected.error));
            QVERIFY(!stream.finishActivityClear(id, 1, {}));
            const auto replay = stream.reserve(command, true, receive);
            QVERIFY(!stream.decide(command, replay).execute);
            command.payload = ClearActivityLogs{LogCategory::proxy, ClearToken{19}};
            const auto conflict = stream.reserve(command, true, receive);
            QVERIFY(conflict.reply && !conflict.reply->accepted());
            const auto terminal = stream.find(sdk, id);
            QVERIFY(terminal.validTerminal() && !terminal.cancellable &&
                    terminal.status == expected.status &&
                    terminal.clearedLogCount == expected.removed &&
                    terminal.operationId == pending.operationId && terminal.eventSequence == 1);
            if (expected.status == RequestStatus::failed)
                QVERIFY(terminal.error && terminal.error->stage == "clearActivity" &&
                        terminal.error->action == "reload" && !terminal.error->retryable);
            const auto after = stream.snapshot();
            QVERIFY(after.eventSequence == 1 && after.pendingRequestIds.empty() &&
                    after.recentRequestResults.size() == 1 &&
                    after.recentRequestResults.front().clearedLogCount == expected.removed &&
                    after.catalogRevision == before.catalogRevision &&
                    after.runtimeRevision == before.runtimeRevision &&
                    after.selectedNodeId == before.selectedNodeId && !after.catalogVerification);
            auto subscription = stream.subscribe(
                {sdk, 0}, [&](DesktopEvent value) { received.set_value(std::move(value)); });
            auto future = received.get_future();
            QVERIFY(future.wait_for(3s) == std::future_status::ready);
            const auto event = future.get();
            QVERIFY(!event.catalogSnapshot && event.eventSequence == 1);
            const auto& result = std::get<RequestResult>(event.payload);
            QVERIFY(result.validTerminal() && result.requestId == id &&
                    result.status == expected.status && result.clearedLogCount == expected.removed);
        }
    }

    void invalidActivityGrantCannotEnterThePendingList() {
        DesktopStateStream stream;
        DesktopStateStream::ReceiptReceiver receive;
        const DesktopCommand command{stream.instance(), RequestId{1},
                                     ClearActivityLogs{LogCategory::proxy, {}}};
        const auto registration = stream.reserve(command, true, receive);
        QVERIFY(!stream.decide(command, registration).execute);
        QVERIFY(stream.snapshot().pendingRequestIds.empty());
        QVERIFY(!stream.finishActivityClear(command.requestId, 0, {}));
    }

    void exportReceiptChecksCountAndCannotPublishACatalogChange() {
        std::promise<DesktopEvent> received;
        DesktopStateStream stream;
        const DesktopStateStream::CatalogProjection current{
            CatalogRevision{2},
            RuntimeRevision{2},
            NodeId{2},
            {{GroupId{1}, "本地", {{NodeId{2}, "A", "HTTP"}}}}};
        stream.initializeCatalog(current);
        const auto id = stream.instance();
        DesktopCommand save{id, RequestId{5},
                            ExportNodeList{WriteToken{6}, current.catalogRevision}};
        DesktopStateStream::ReceiptReceiver receive;
        auto reservation = stream.reserve(save, true, receive);
        QVERIFY(stream.decide(save, reservation).execute);
        const auto pending = stream.find(id, save.requestId);
        QVERIFY(pending.validPending() && pending.operationKind == OperationKind::exportNodeList);
        const NodeListExportSummary summary{1, 56};
        QVERIFY(!stream.finishCatalog(id, save.requestId, current));
        QVERIFY(!stream.finishExport(save.requestId, {}));
        QVERIFY(!stream.finishExport(save.requestId, summary, "INPUT.INVALID"));
        QVERIFY(!stream.finishExport(save.requestId, NodeListExportSummary{2, 56}));
        QVERIFY(!stream.finishExport(save.requestId, NodeListExportSummary{1, 0}));
        QCOMPARE(stream.snapshot().eventSequence, 0u);
        QVERIFY(stream.finishExport(save.requestId, summary));
        QVERIFY(!stream.finishExport(save.requestId, summary));
        auto subscription = stream.subscribe(
            {id, 0}, [&](DesktopEvent value) { received.set_value(std::move(value)); });
        auto future = received.get_future();
        QVERIFY(future.wait_for(3s) == std::future_status::ready);
        const auto event = future.get();
        QVERIFY(!event.catalogSnapshot && event.eventSequence == 1);
        const auto& result = std::get<RequestResult>(event.payload);
        QVERIFY(result.validTerminal() && result.nodeListExport == summary &&
                result.operationId == pending.operationId && result.requestId == save.requestId);
        subscription.release();
        save.requestId = RequestId{6};
        reservation = stream.reserve(save, true, receive);
        QVERIFY(stream.decide(save, reservation).execute);
        QVERIFY(stream.finishExport(save.requestId, {}, "RUNTIME.UNCONFIRMED"));
        const auto after = stream.snapshot();
        QVERIFY(after.catalogAvailable && !after.catalogVerification &&
                after.catalogRevision == current.catalogRevision &&
                after.selectedNodeId == current.selectedNodeId &&
                after.runtimeRevision == current.runtimeRevision);
        const auto failed = stream.find(id, save.requestId);
        QVERIFY(failed.status == RequestStatus::failed && !failed.nodeListExport);
    }

    void demoCommitPublishesOnlyItsTerminalAndRejectsARealProjection() {
        std::promise<DesktopEvent> received;
        DesktopStateStream stream;
        const DesktopStateStream::CatalogProjection current{
            CatalogRevision{2},
            RuntimeRevision{2},
            NodeId{2},
            {{GroupId{1}, "本地", {{NodeId{2}, "A", "HTTP"}}}}};
        stream.initializeCatalog(current);
        const auto id = stream.instance();
        DesktopCommand save{id, RequestId{4},
                            CommitImport{PreviewToken{1ull << 63}, current.catalogRevision,
                                         current.runtimeRevision, true}};
        DesktopStateStream::ReceiptReceiver receiver;
        auto reservation = stream.reserve(save, true, receiver);
        QVERIFY(stream.decide(save, reservation).execute);
        QVERIFY(!stream.finishCatalog(id, save.requestId, current));
        QVERIFY(!stream.settled() && stream.snapshot().eventSequence == 0);
        QVERIFY(stream.finishCatalog(id, save.requestId));
        QVERIFY(!stream.finishCatalog(id, save.requestId));
        auto subscription = stream.subscribe(
            {id, 0}, [&](DesktopEvent value) { received.set_value(std::move(value)); });
        auto future = received.get_future();
        QVERIFY(future.wait_for(3s) == std::future_status::ready);
        const auto event = future.get();
        QVERIFY(!event.catalogSnapshot && event.eventSequence == 1);
        const auto& result = std::get<RequestResult>(event.payload);
        QVERIFY(result.status == RequestStatus::succeeded && result.requestId == save.requestId &&
                result.operationKind == OperationKind::commitImport);
        QVERIFY(stream.settled() && stream.selectedNode() == current.selectedNodeId &&
                stream.catalogRevision() == current.catalogRevision &&
                stream.runtimeRevision() == current.runtimeRevision);
    }

    void catalogPublishIsAtomicAndPreservesLeaseFailure() {
        std::promise<DesktopEvent> event;
        DesktopStateStream stream;
        stream.initializeCatalog({CatalogRevision{1}, RuntimeRevision{1}, {}, {}});
        DesktopCommand save{stream.instance(), RequestId{4},
                            CommitImport{PreviewToken{9}, CatalogRevision{1}, RuntimeRevision{1}}};
        DesktopStateStream::ReceiptReceiver receiver;
        const auto reserved = stream.reserve(save, true, receiver);
        QVERIFY(stream.decide(save, reserved).execute);
        const auto original = stream.snapshot();
        auto pending = stream.find(save.sdkInstanceId, save.requestId);
        QVERIFY(pending.operationKind == OperationKind::commitImport && !pending.cancellable);
        QVERIFY(!stream.finishStop(save.sdkInstanceId, save.requestId, true));
        stream.reconcileShutdown(false);
        const DesktopStateStream::CatalogProjection catalog{
            CatalogRevision{2},
            RuntimeRevision{2},
            NodeId{2},
            {{GroupId{1}, "本地", {{NodeId{2}, "A", "HTTP"}}}}};
        QVERIFY(!stream.finishCatalog(SdkInstanceId{}, save.requestId, catalog));
        QVERIFY(!stream.finishCatalog(save.sdkInstanceId, save.requestId));
        QVERIFY(stream.finishCatalog(save.sdkInstanceId, save.requestId, catalog));
        QVERIFY(!stream.finishCatalog(save.sdkInstanceId, save.requestId, catalog));
        const auto committed = stream.snapshot();
        QVERIFY(committed.connectionState == ConnectionState::fault);
        QVERIFY(committed.proxyLeaseState == ProxyLeaseState::unknown);
        QVERIFY(committed.pendingRequestIds.empty() && committed.recentRequestResults.size() == 1);
        QVERIFY(original.nodeGroups.empty() && original.pendingRequestIds.size() == 1);
        QVERIFY(original.eventSequence == 0 && committed.eventSequence == 2);
        // 在恢复会话后补订，历史中的目录必须继续反映其原水位看到的归还故障。
        stream.reconcileShutdown(true);
        auto handle = stream.subscribe({stream.instance(), 1}, [&](DesktopEvent value) {
            if (value.eventSequence == 2) {
                event.set_value(std::move(value));
            }
        });
        auto delivered = event.get_future();
        QVERIFY(delivered.wait_for(3s) == std::future_status::ready);
        const auto replay = delivered.get();
        const auto& result = std::get<RequestResult>(replay.payload);
        QVERIFY(replay.catalogSnapshot && replay.catalogSnapshot->selectedNodeId == NodeId{2});
        QVERIFY(replay.catalogSnapshot->connectionState == ConnectionState::fault);
        QVERIFY(replay.catalogSnapshot->eventSequence == replay.eventSequence);
        QVERIFY(result.eventSequence == replay.eventSequence &&
                result.operationId == pending.operationId);
        QVERIFY(result.status == RequestStatus::succeeded && result.requestId == save.requestId);
        QVERIFY(stream.snapshot().connectionState == ConnectionState::off);
    }

    void unconfirmedWriteRetainsResultWhenFactsAreReconciled() {
        DesktopStateStream stream;
        stream.initializeCatalog({CatalogRevision{2},
                                  RuntimeRevision{2},
                                  NodeId{2},
                                  {{GroupId{1}, "本地", {{NodeId{2}, "A", "HTTP"}}}}});
        DesktopCommand change{
            stream.instance(), RequestId{7},
            SetNodeFavorite{NodeId{2}, true, CatalogRevision{2}, RuntimeRevision{2}}};
        DesktopStateStream::ReceiptReceiver receiver;
        const auto reserved = stream.reserve(change, true, receiver);
        QVERIFY(stream.decide(change, reserved).execute);
        stream.markCancellable(change.requestId, true);
        auto pending = stream.find(change.sdkInstanceId, change.requestId);
        QVERIFY(pending.operationKind == OperationKind::setNodeFavorite);
        QVERIFY(pending.targetNodeId == NodeId{2} && pending.cancellable);
        stream.markCancellable(change.requestId, false);
        QVERIFY(!stream.finishCatalog(change.sdkInstanceId, change.requestId, {}, ""));
        QCOMPARE(stream.snapshot().eventSequence, 0u);
        QCOMPARE(stream.find(change.sdkInstanceId, change.requestId).status,
                 RequestStatus::pending);
        QVERIFY(stream.finishCatalog(change.sdkInstanceId, change.requestId, {},
                                     "RUNTIME.UNCONFIRMED"));
        const auto before = stream.snapshot();
        QVERIFY(!before.catalogAvailable && !before.nodeGroups.at(0).nodes.at(0).favorite);
        stream.reconcileCatalog({CatalogRevision{3},
                                 RuntimeRevision{2},
                                 NodeId{2},
                                 {{GroupId{1}, "本地", {{NodeId{2}, "A", "HTTP", true}}}}},
                                CatalogCommitStatus::committed);
        auto after = stream.snapshot();
        QVERIFY(after.catalogVerification &&
                after.catalogVerification->requestId == change.requestId);
        QCOMPARE(after.catalogVerification->status, CatalogCommitStatus::committed);
        QVERIFY(after.catalogAvailable && after.nodeGroups.at(0).nodes.at(0).favorite);
        QCOMPARE(after.eventSequence, 2u);
        QCOMPARE(after.recentRequestResults.size(), 1u);
        auto failed = stream.find(change.sdkInstanceId, change.requestId);
        QVERIFY(failed.eventSequence == 1 && failed.status == RequestStatus::failed);
        QVERIFY(!failed.cancellable && failed.error && failed.error->code == "RUNTIME.UNCONFIRMED");
    }

    void releaseRetryHasItsOwnIdentityAndNoTarget() {
        DesktopStateStream stream;
        stream.reconcileShutdown(false);
        QVERIFY(stream.releaseUnconfirmed());
        DesktopCommand retry{stream.instance(), RequestId{17}, RetryProxyRelease{}};
        DesktopStateStream::ReceiptReceiver receive;
        auto registration = stream.reserve(retry, true, receive);
        QVERIFY(stream.decide(retry, registration).execute);
        const auto pending = stream.find(retry.sdkInstanceId, retry.requestId);
        QVERIFY(pending.operationKind == OperationKind::setConnectionEnabled &&
                !pending.targetNodeId && pending.status == RequestStatus::pending);
        QVERIFY(stream.finishStop(retry.sdkInstanceId, retry.requestId, true));
        QVERIFY(!stream.releaseUnconfirmed() && stream.confirmedOffline());
        retry.payload = SetConnectionEnabled{false};
        auto conflict = stream.reserve(retry, true, receive);
        QVERIFY(conflict.reply && !conflict.reply->accepted());
    }

    void shutdownFailureIsIndependentOfUserTerminals() {
        std::promise<DesktopEvent> first;
        std::promise<DesktopEvent> second;
        DesktopStateStream stream;
        stream.reconcileShutdown(false);
        const auto failed = stream.snapshot();
        QVERIFY(failed.connectionState == ConnectionState::fault);
        QVERIFY(failed.proxyLeaseState == ProxyLeaseState::unknown);
        QVERIFY(failed.recentRequestResults.empty() && failed.pendingRequestIds.empty());
        auto handle = stream.subscribe({stream.instance(), 0}, [&](DesktopEvent event) {
            (event.eventSequence == 1 ? first : second).set_value(std::move(event));
        });
        QVERIFY(publish(stream, RequestId{1}));
        auto failure = first.get_future();
        auto terminal = second.get_future();
        QVERIFY(failure.wait_for(3s) == std::future_status::ready);
        QVERIFY(terminal.wait_for(3s) == std::future_status::ready);
        auto fact = std::get<RuntimeStateReconciled>(failure.get().payload);
        QVERIFY(fact.operationId.valid() && fact.error && !fact.error->requestId);
        QVERIFY(fact.error->operationId == fact.operationId);
        QVERIFY(fact.error->code == "RUNTIME.UNCONFIRMED");
        QVERIFY(std::get<RequestResult>(terminal.get().payload).status == RequestStatus::succeeded);
        QCOMPARE(stream.snapshot().eventSequence, 2u);
    }

    void retainsFirstIngressAndOnlyOneTerminal() {
        DesktopStateStream stream;
        DesktopCommand stop{stream.instance(), RequestId{1}, SetConnectionEnabled{false}};
        DesktopStateStream::ReceiptReceiver receive;
        const auto first = stream.reserve(stop, true, receive);
        const auto duplicate = stream.reserve(stop, false, receive);
        QCOMPARE(first.ingressSequence, duplicate.ingressSequence);
        QVERIFY(first.first && !duplicate.first && !duplicate.reply);
        QVERIFY(stream.snapshot().pendingRequestIds.empty());
        const auto decision = stream.decide(stop, first);
        QVERIFY(decision.execute);
        QCOMPARE(decision.receivers.size(), 2u);
        const auto replay = stream.reserve(stop, false, receive);
        QVERIFY(!replay.first && replay.reply && replay.reply->accepted());
        const auto before = stream.snapshot();
        QCOMPARE(before.pendingRequestIds.size(), 1u);
        QVERIFY(!stream.finishStop(SdkInstanceId{}, stop.requestId, true));
        QVERIFY(stream.finishStop(stop.sdkInstanceId, stop.requestId, false));
        QVERIFY(!stream.finishStop(stop.sdkInstanceId, stop.requestId, true));
        const auto after = stream.snapshot();
        QCOMPARE(before.eventSequence, 0u);
        QCOMPARE(after.eventSequence, 1u);
        QVERIFY(after.pendingRequestIds.empty());
        QVERIFY(after.connectionState == ConnectionState::fault);
        QVERIFY(after.proxyLeaseState == ProxyLeaseState::unknown);
        const auto result = stream.find(stream.instance(), stop.requestId);
        QVERIFY(result.status == RequestStatus::failed && result.error->valid());
        QCOMPARE(*result.eventSequence, after.eventSequence);
    }

    void forgottenDetailNeverAuthorizesReplay() {
        DesktopStateStream stream;
        for (std::size_t index = 1; index <= DesktopStateStream::historyLimit + 1; ++index) {
            QVERIFY(publish(stream, RequestId{index}));
        }
        DesktopCommand stop{stream.instance(), RequestId{1}, SetConnectionEnabled{false}};
        DesktopStateStream::ReceiptReceiver receive;
        const auto replay = stream.reserve(stop, false, receive);
        QVERIFY(!replay.first && replay.reply && replay.reply->error);
        QVERIFY(replay.reply->error->code == "REQUEST.EXPIRED");
        QVERIFY(stream.find(stream.instance(), RequestId{1}).status == RequestStatus::expired);
        QVERIFY(stream.find(stream.instance(), RequestId{90}).status == RequestStatus::unknown);
        QVERIFY(stream.find({}, RequestId{1}).status == RequestStatus::instanceChanged);
        auto notification = std::make_shared<std::promise<DesktopEvent>>();
        auto event = notification->get_future();
        auto handle = stream.subscribe({stream.instance(), 0}, [notification](DesktopEvent value) {
            notification->set_value(std::move(value));
        });
        QVERIFY(event.wait_for(3s) == std::future_status::ready);
        QVERIFY(std::holds_alternative<ResyncRequired>(event.get().payload));
    }

    void unsubscribeDoesNotWaitForConsumerOrRemoveNextReceiver() {
        auto started = std::make_shared<std::promise<void>>();
        auto blocked = started->get_future();
        std::promise<void> resume;
        DesktopStateStream stream;
        auto old = stream.subscribe({stream.instance(), 0},
                                    [started, gate = resume.get_future().share()](DesktopEvent) {
                                        started->set_value();
                                        gate.wait_for(5s);
                                    });
        QVERIFY(publish(stream, RequestId{1}));
        QVERIFY(blocked.wait_for(3s) == std::future_status::ready);
        auto notification = std::make_shared<std::promise<DesktopEvent>>();
        auto event = notification->get_future();
        auto next = stream.subscribe({stream.instance(), 1}, [notification](DesktopEvent value) {
            notification->set_value(std::move(value));
        });
        old.release();
        old.release();
        QVERIFY(publish(stream, RequestId{2}));
        QVERIFY(event.wait_for(3s) == std::future_status::ready);
        QCOMPARE(event.get().eventSequence, 2u);
        resume.set_value();
    }
};

QTEST_APPLESS_MAIN(DesktopStateStreamTest)
#include "desktop-state-stream.unit-tests.moc"
