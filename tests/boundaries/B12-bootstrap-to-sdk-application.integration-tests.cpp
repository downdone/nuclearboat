// B12 · 真实 M26 与受控会话不依赖窗口，回调回到宿主才放行。
// 验证　CTest · B12-bootstrap-to-sdk-application.integration-tests
#include "../support/session-commands.hpp"
#include "connection-session.hpp"
#include "desktop-lifecycle.hpp"
#include "desktop-ports.hpp"
#include "desktop-requests.hpp"
#include "desktop-startup.hpp"
#include "lease-release.hpp"

#include <QtTest/QTest>

#include <atomic>
#include <chrono>
#include <future>
#include <utility>
#include <variant>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using Task = DesktopLifecycle::Task;

namespace session = nuclearboat::tests::session;

class HostShutdownTests final : public QObject {
    Q_OBJECT

private slots:
    void firstSnapshotIncludesTheNetworkStateObservedBeforeWindowBinding() {
        using namespace sdk::application;
        using contract::NetworkAvailability;
        foundation::DiagnosticBuffer log(1);
        DesktopInitialization startup(log);
        std::function<void(NetworkSample)> report;
        struct Window {
            void show() {}
        };
        std::optional<contract::DesktopSnapshot> first;
        const auto status = runDesktopHost(
            startup, {}, [] { return DesktopRequests([] { return true; }, session::catalog()); },
            [&](DesktopPorts ports, DesktopLifecycle::Dispatch) {
                first = session::snapshot(ports.queries);
                return Window{};
            },
            [&](DesktopRequests& control) {
                report({NetworkState::Online, 3});
                report({NetworkState::Offline, 2});
                const auto next = session::snapshot(control);
                return first && next.networkStatus == NetworkAvailability::online &&
                               next.eventSequence == first->eventSequence + 1 &&
                               next.selectedNodeId == first->selectedNodeId &&
                               !next.connectionEnabled
                           ? EXIT_SUCCESS
                           : EXIT_FAILURE;
            },
            [&](DesktopRequests& control) {
                report = [&control](NetworkSample sample) { control.reportNetworkStatus(sample); };
                report({NetworkState::Offline, 1});
                return contract::Subscription{[&] { report = {}; }};
            });
        QCOMPARE(status, EXIT_SUCCESS);
        QVERIFY(!report && first && first->networkStatus == NetworkAvailability::offline &&
                first->catalogAvailable && !first->connectionEnabled && first->selectedNodeId &&
                first->recentRequestResults.empty());
    }

    void retryBeforeApplicationReadyCannotReleaseHost() {
        using namespace sdk::application;
        struct Ports final : LeasedServicePort, LeaseRecoveryPort {
            LeaseBinding id{10, 20, 30, 5001, 5002};
            ReturnFacts facts{id, ReturnState::StillOwned, EndpointReference::Present, false};
            int stops{};
            Acquisition acquire(LeaseBinding, std::stop_token) override {
                return Acquisition::Held;
            }
            ReturnFacts restore(LeaseBinding) override { return facts; }
            ReturnFacts inspectReturn(LeaseBinding) override { return facts; }
            bool stopAfterReturn(ReleasedLeasePermit permit) noexcept override {
                ++stops;
                return permit.consume(id);
            }
        } ports;
        LeaseRelease lease(ports.id, ports, ports);
        foundation::DiagnosticBuffer log(2);
        int released{};
        Task done, posted;
        DesktopLifecycle host(
            log, [&](Task ready) { done = ready; }, [&](Task task) { posted = task; },
            [&] { ++released; });
        host.requestShutdown();
        QVERIFY(!lease.release() && !lease.confirmation() && !posted);
        QVERIFY(ports.stops == 0 && lease.observed().state == ReturnState::StillOwned);
        ports.facts = {ports.id, ReturnState::Restored, EndpointReference::Absent, true};
        QVERIFY(lease.release() && lease.release() && lease.confirmation() && !posted);
        QCOMPARE(ports.stops, 1);
        host.requestShutdown();
        QCOMPARE(released, 0);
        done();
        QCOMPARE(released, 0);
        posted();
        QCOMPARE(released, 1);
    }

    void previousLeaseIsCheckedBeforeAnyCatalogFactory() {
        using namespace sdk::application;
        struct Lease final : SystemProxyLease {
            explicit Lease(bool clear, int& calls) : clean(clear), reads(calls) {}
            bool clean;
            int& reads;
            explicit operator bool() const { return true; }
            bool busy() const { return false; }
            LeaseFacts inspectLease() const noexcept override {
                ++reads;
                return {EndpointReference::Absent, clean, true};
            }
        };
        for (bool clear : {false, true}) {
            int reads = 0, opened = 0;
            auto result = runAfterLeaseInspection(
                [&] { return Lease(clear, reads); }, ConnectionSession::canStartDesktop,
                [&] {
                    if (reads != 1)
                        return EXIT_FAILURE;
                    ++opened;
                    DesktopRequests sdk([] { return true; }, session::catalog());
                    return session::snapshot(sdk).catalogAvailable ? EXIT_SUCCESS : EXIT_FAILURE;
                },
                [](StartupBlock reason) {
                    return reason == StartupBlock::RecoveryRequired ? EXIT_FAILURE : -1;
                });
            QCOMPARE(reads, 1);
            QCOMPARE(opened, clear ? 1 : 0);
            QCOMPARE(result, clear ? EXIT_SUCCESS : EXIT_FAILURE);
        }
    }

    void maintenanceKeepsExclusiveOwnershipAndRechecksAfterMigration() {
        using namespace sdk::application;
        // 这里仅持有实例资格。只有迁移完成后的第二次只读核查可以提交整包更换。
        struct Owner final : PreviousLeaseRecovery {
            Owner(bool& held, LeaseFacts& lease) : owned(held), facts(lease) { owned = true; }
            ~Owner() override { owned = false; }
            Owner(const Owner&) = delete;
            bool& owned;
            LeaseFacts& facts;
            int reconciliations{};
            explicit operator bool() const { return owned; }
            bool busy() const { return false; }
            bool reconcilePrevious() override { return owned && ++reconciliations == 1; }
            LeaseFacts inspectLease() const noexcept override {
                return owned ? facts : LeaseFacts{};
            }
        };
        using Ref = EndpointReference;
        const LeaseFacts clean{Ref::Absent, true, true};
        for (auto after :
             {LeaseFacts{Ref::Present, true, true}, LeaseFacts{Ref::Unknown, true, true},
              LeaseFacts{Ref::Absent, false, true}, LeaseFacts{Ref::Absent, true, false}, clean}) {
            auto facts = clean;
            bool held = false;
            Owner* active = nullptr;
            const auto result = runAfterLeaseInspection(
                [&] { return Owner(held, facts); },
                [&](Owner& owner) {
                    active = &owner;
                    return ConnectionSession::prepareDesktop(owner);
                },
                [&] {
                    if (!held || !active || active->reconciliations != 1)
                        return -1;
                    facts = after;
                    const bool clear = ConnectionSession::canStartDesktop(*active);
                    return held && active->reconciliations == 1 ? int(clear) : -1;
                },
                [](StartupBlock) { return -1; });
            QVERIFY(!held);
            QCOMPARE(result, int(after.settled && after.guardStopped &&
                                 after.endpointReference == Ref::Absent));
        }
    }

    void closingAfterAcceptedStartWaitsForCancellationAndHostDispatch() {
        using namespace contract;
        foundation::DiagnosticBuffer log(2);
        std::promise<Task> queue;
        std::promise<bool> received;
        std::promise<void> resume;
        std::atomic_int starts{}, stops{};
        int released = 0;
        sdk::application::DesktopRequests requests(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [&](const auto&) {
                ++starts;
                return true;
            });
        DesktopLifecycle host(
            log, [&](Task callback) { requests.beginDesktopShutdown(std::move(callback)); },
            [&](Task callback) { queue.set_value(std::move(callback)); }, [&] { ++released; });
        const auto instance = session::snapshot(requests).sdkInstanceId;
        requests.submitCommand(session::start(instance, 1),
                               [&, gate = resume.get_future().share()](CommandReceipt receipt) {
                                   received.set_value(receipt.accepted());
                                   gate.wait_for(std::chrono::seconds(5));
                               });
        QVERIFY(session::await(received));
        host.requestShutdown();
        host.requestShutdown();
        resume.set_value();
        auto completion = session::await(queue);
        QCOMPARE(starts.load(), 0);
        QCOMPARE(stops.load(), 1);
        QCOMPARE(released, 0);
        QVERIFY(session::result(requests, instance, 1).status == RequestStatus::cancelled);
        completion();
        QCOMPARE(released, 1);
    }

    void failedShutdownRemainsObservableAndCanBeRetried() {
        using namespace contract;
        using namespace std::chrono_literals;
        foundation::DiagnosticBuffer log(2);
        std::atomic_int stops{};
        std::atomic_int posted{};
        std::promise<Task> queue;
        auto completion = queue.get_future();
        std::promise<SnapshotReply> snapshot;
        std::promise<CommandReceipt> receipt;
        int released = 0;
        sdk::application::DesktopRequests requests([&] { return ++stops > 1; });
        DesktopLifecycle host(
            log, [&](Task ready) { requests.beginDesktopShutdown(std::move(ready)); },
            [&](Task work) {
                if (++posted == 1) {
                    queue.set_value(std::move(work));
                }
            },
            [&] { ++released; });
        host.requestShutdown();
        auto query = requests.runQuery(GetDesktopSnapshot{QueryId{1}}, [&](SnapshotReply reply) {
            snapshot.set_value(std::move(reply));
        });
        auto response = snapshot.get_future();
        QVERIFY(response.wait_for(3s) == std::future_status::ready);
        const auto reply = response.get();
        auto* state = std::get_if<DesktopSnapshot>(&reply.result);
        QVERIFY(state && state->connectionState == ConnectionState::fault);
        QVERIFY(state->proxyLeaseState == ProxyLeaseState::unknown);
        QVERIFY(state->recentRequestResults.empty());
        QCOMPARE(posted.load(), 0);
        QVERIFY(host.phase() == DesktopLifecycle::Phase::Waiting);
        requests.submitCommand({reply.sdkInstanceId, RequestId{7}, SetConnectionEnabled{false}},
                               [&](CommandReceipt value) { receipt.set_value(std::move(value)); });
        QVERIFY(completion.wait_for(3s) == std::future_status::ready);
        auto accepted = receipt.get_future();
        QVERIFY(accepted.wait_for(0s) == std::future_status::ready && accepted.get().accepted());
        completion.get()();
        QCOMPARE(posted.load(), 1);
        QCOMPARE(released, 1);
        QCOMPARE(stops.load(), 2);
    }

    void stopsWithoutWidgets() {
        foundation::DiagnosticBuffer log(2);
        std::promise<Task> queue;
        auto completion = queue.get_future();
        sdk::application::ConnectionSession session;
        sdk::application::DesktopRequests requests([&] { return session.stopSession(); });
        int released = 0;
        DesktopLifecycle host(
            log, [&](Task callback) { requests.beginDesktopShutdown(std::move(callback)); },
            [&](Task task) { queue.set_value(std::move(task)); }, [&] { ++released; });
        host.requestShutdown();
        host.requestShutdown();
        QVERIFY(completion.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        QCOMPARE(released, 0);
        completion.get()();
        QCOMPARE(released, 1);
    }
};

QTEST_APPLESS_MAIN(HostShutdownTests)
#include "B12-bootstrap-to-sdk-application.integration-tests.moc"
