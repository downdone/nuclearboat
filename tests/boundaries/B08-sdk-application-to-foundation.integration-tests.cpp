// B08 · 未确认资源保留原分类，异常与内部详情不跨越公开协议。
// 验证　CTest · B08-sdk-application-to-foundation.integration-tests
#include "../support/session-commands.hpp"
#include "../support/uncertain-catalog-store.hpp"
#include "connection-session.hpp"
#include "diagnostics.hpp"
#include "lease-release.hpp"
#include <stdexcept>

#include <QtTest/QTest>

using namespace nuclearboat;
using namespace nuclearboat::sdk::application;

struct UnverifiedResources final : ProxyCorePort, SystemProxyLease {
    CoreState inspectCore() const noexcept override { return CoreState::Unknown; }
    LeaseFacts inspectLease() const noexcept override { return {}; }
};

namespace session = nuclearboat::tests::session;

class SessionFailureTests final : public QObject {
    Q_OBJECT

private slots:
    void leaseErrorsKeepConflictSeparateFromRecovery() {
        ReturnFacts facts{
            {11, 22, 33, 4040, 4041}, ReturnState::ExternalChange, EndpointReference::Absent, true};
        QCOMPARE(foundation::stableCode(*recoveryFailure(facts)),
                 std::string_view("LEASE.CONFLICT"));
        facts.state = ReturnState::StillOwned;
        QCOMPARE(foundation::stableCode(*recoveryFailure(facts)),
                 std::string_view("LEASE.STILL_OWNED"));
        facts.state = ReturnState::Unknown;
        QCOMPARE(foundation::stableCode(*recoveryFailure(facts)),
                 std::string_view("LEASE.UNKNOWN"));
        facts.state = ReturnState::Restored;
        QVERIFY(!recoveryFailure(facts));
    }

    void unresolvedWriteKeepsOnePublicErrorAcrossIndependentRecovery() {
        using namespace contract;
        auto storage = std::make_unique<tests::UncertainCatalogStore>(true);
        auto& evidence = *storage;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(storage)));
        auto state = session::snapshot(sdk);
        auto id = state.sdkInstanceId;
        const auto preview = session::read<ImportPreview>(
            sdk, PreviewImport{QueryId{71}, id, "private.invalid", 8080, "A"});
        QVERIFY(session::submit(sdk, {id, RequestId{1},
                                      CommitImport{preview.token, state.catalogRevision,
                                                   state.runtimeRevision}})
                    .accepted());
        QTRY_VERIFY(session::snapshot(sdk).selectedNodeId.has_value());
        auto result = session::result(sdk, id, 1);
        QVERIFY(result.error &&
                result.error->code == foundation::stableCode(foundation::ErrorCode::Unconfirmed));
        QVERIFY(result.error->stage == "catalog" && result.error->requestId == RequestId{1});
        const auto current = session::snapshot(sdk);
        QVERIFY(current.catalogVerification &&
                current.catalogVerification->status == CatalogCommitStatus::committed);
        QVERIFY(current.catalogVerification->requestId == RequestId{1});
        QVERIFY(result.eventSequence && *result.eventSequence + 1 == current.eventSequence);
        const auto conflict = session::submit(
            sdk,
            {id, RequestId{2},
             SelectNode{*current.selectedNodeId, current.catalogRevision, state.runtimeRevision}});
        QVERIFY(conflict.error && conflict.error->code ==
                                      foundation::stableCode(foundation::ErrorCode::StaleRuntime));
        QCOMPARE(evidence.writes.load(), 1);
        QCOMPARE(evidence.inspections.load(), 2);
    }

    void thrownStartHasOnlyPublicFieldsAndRemainsQueryableWhenDiagnosticsDrop() {
        using namespace contract;
        foundation::DiagnosticBuffer unavailable(0);
        DesktopRequests requests(
            [] { return true; }, session::catalog(),
            [&](const auto&) -> bool {
                unavailable.record(
                    {15, {foundation::ErrorCode::Unconfirmed, foundation::FailureStage::Dispatch}});
                throw std::runtime_error("private sentinel");
            });
        const auto instance = session::snapshot(requests).sdkInstanceId;
        const auto receipt = session::submit(requests, session::start(instance, 1));
        QVERIFY(receipt.accepted() && !receipt.error);
        const auto fault = session::afterStart(requests);
        QCOMPARE(unavailable.dropped(), 1u);
        QVERIFY(fault.pendingRequestIds.empty() && fault.recentRequestResults.size() == 1);
        QVERIFY(!fault.activeNodeId && !fault.runtimeGeneration &&
                fault.connectionState == ConnectionState::fault);
        QVERIFY(fault.proxyLeaseState == ProxyLeaseState::unknown);
        const auto result = session::result(requests, instance, 1);
        for (const auto* value : {&result, &fault.recentRequestResults.front()}) {
            QVERIFY(value->validTerminal() && value->status == RequestStatus::failed &&
                    value->error);
            QVERIFY(value->error->code == "RUNTIME.UNCONFIRMED" && value->error->stage == "start");
            QVERIFY(value->error->action == "verify" && value->error->requestId == RequestId{1});
        }
        QVERIFY(!session::submit(requests, session::start(instance, 2)).accepted());
        QVERIFY(session::submit(requests, session::stop(instance, 3)).accepted());
        QVERIFY(session::snapshot(requests).proxyLeaseState == ProxyLeaseState::none);
        QVERIFY(session::result(requests, instance, 1).status == RequestStatus::failed);
    }

    void diagnosticDropDoesNotReleaseSession() {
        UnverifiedResources resources;
        ConnectionSession session(resources, resources);
        QVERIFY(!session.stopSession());
        auto error = session.lastStopFailure();
        QVERIFY(error && foundation::stableCode(*error) == "RUNTIME.UNCONFIRMED");
        foundation::DiagnosticBuffer unavailable(0);
        unavailable.record({19, {*error, foundation::FailureStage::Shutdown}});
        QCOMPARE(unavailable.dropped(), 1u);
        QVERIFY(!session.stopSession());
        QVERIFY(session.lastStopFailure() == error);
    }
};

QTEST_APPLESS_MAIN(SessionFailureTests)
#include "B08-sdk-application-to-foundation.integration-tests.moc"
