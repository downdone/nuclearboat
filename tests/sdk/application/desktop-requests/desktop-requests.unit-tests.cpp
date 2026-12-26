// U26 · 暂停决策、目录或偏好写入，验证优先停止、拒绝、取消和退出栅栏。
#include "desktop-requests.hpp"
#include "../../../support/controlled-session-runtime.hpp"
#include "../../../support/controlled-traffic-source.hpp"
#include "../../../support/session-commands.hpp"
#include "activity-journal.hpp"
#include "hourly-traffic-history.hpp"
#include "offline-catalog.hpp"
#include "ports/import-source-port.hpp"

#include <QtTest/QTest>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

using namespace nuclearboat::contract;
using namespace nuclearboat::sdk::application;
using namespace std::chrono_literals;

namespace session = nuclearboat::tests::session;
using ReadToken = nuclearboat::contract::FileToken;
using ExportToken = nuclearboat::contract::WriteToken;

class DesktopRequestsTest : public QObject {
    Q_OBJECT

    struct PausedQueue {
        std::promise<SdkInstanceId> entered;
        std::promise<void> resume;
        QueryHandle pause(DesktopRequests& sdk) {
            return sdk.runQuery(GetDesktopSnapshot{QueryId{1}},
                                [this, gate = resume.get_future().share()](SnapshotReply reply) {
                                    entered.set_value(reply.sdkInstanceId);
                                    gate.wait_for(5s);
                                });
        }
    };

    struct BlockedStore : LocalCatalogStore {
        std::promise<std::thread::id> entered;
        std::promise<void> resume;
        std::atomic_int writes{};
        bool loseReceipt{};
        std::optional<CatalogWrite> last;
        mutable std::promise<void> checkedForExit;
        mutable std::atomic_int checks{};
        std::optional<LocalCatalog> readCatalog() override {
            return LocalCatalog{{2, 2}, {{2, "server.invalid", 80, "A"}}, 2};
        }
        CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog&) override {
            last = write;
            ++writes;
            entered.set_value(std::this_thread::get_id());
            resume.get_future().wait_for(5s);
            return loseReceipt ? CommitState::Unknown : CommitState::Committed;
        }
        std::optional<CommitReceipt> inspectCommit(std::string_view changeId) const override {
            if (last && changeId == last->changeId) {
                const auto count = ++checks;
                if (count == 2) {
                    checkedForExit.set_value();
                } else if (count == 3) {
                    return CommitReceipt{*last, CommitState::Committed};
                }
            }
            return std::nullopt;
        }
    };

    struct BlockedExport final : NodeListExportWriter {
        std::promise<AuthorizedExport> entered;
        std::promise<void> interrupted;
        std::promise<void> resume;
        std::atomic_int calls{};
        bool replaced{};
        ExportOutcome writeNodeList(AuthorizedExport target,
                                    std::span<const PublicExportNode> nodes,
                                    std::stop_token stop) override {
            if (++calls > 1)
                return stop.stop_requested() ? ExportFailure::Cancelled
                                             : ExportFailure::Unauthorized;
            std::stop_callback interruptedWrite(stop, [this] { interrupted.set_value(); });
            entered.set_value(target);
            resume.get_future().wait_for(5s);
            if (stop.stop_requested() && !replaced)
                return ExportFailure::Cancelled;
            return ExportReceipt{static_cast<std::uint32_t>(nodes.size()), 57};
        }
    };

    struct BlockedFile final : LocalFileReader {
        std::promise<AuthorizedFileRead> entered;
        std::promise<void> stopped;
        std::promise<void> resume;
        std::atomic_int reads{};
        std::atomic_int profileReads{};
        std::atomic_bool queuedCancelled{};
        std::optional<ReadFailure> waitForRead(AuthorizedFileRead request, std::stop_token stop) {
            ++reads;
            if (request.token.value == 9) {
                queuedCancelled = stop.stop_requested();
                return ReadFailure::Cancelled;
            }
            if (reads != 1)
                return ReadFailure::Unauthorized;
            std::stop_callback interrupted(stop, [this] { stopped.set_value(); });
            entered.set_value(request);
            resume.get_future().wait_for(5s);
            // 模拟读取完成后取消信号才到达，不能交付这份迟到的结果。
            return {};
        }
        SourceContent readFile(AuthorizedFileRead request, std::stop_token stop) override {
            if (auto error = waitForRead(request, stop))
                return *error;
            return std::string{R"([{"name":"private","protocol":"SOCKS5"}])"};
        }
        ProfileFileResult readProfileFile(AuthorizedFileRead request,
                                          std::stop_token stop) override {
            ++profileReads;
            if (auto error = waitForRead(request, stop))
                return *error;
            return ProfileFileContent{"Work.conf", "MATCH,PROXY\n"};
        }
    };

    struct BlockedRemote final : RemoteSourceReader {
        std::promise<bool> entered;
        std::promise<void> stopped;
        std::promise<void> resume;
        std::atomic_int reads{};
        bool subscription{};
        RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
            if (++reads != 1)
                return RemoteReadFailure::Unavailable;
            std::stop_callback interrupted(stop, [this] { stopped.set_value(); });
            entered.set_value(subscription
                                  ? source.url == "https://fixture.invalid/feed?token=test" &&
                                        source.userAgent == "Fixture/1.0"
                                  : source.url == "https://fixture.invalid/rules?token=test" &&
                                        source.userAgent.empty());
            resume.get_future().wait_for(5s);
            // 返回合法但已迟到的内容。取消后不得生成可用候选。
            if (subscription)
                return std::string{"proxies:\n  - {name: Alpha, type: http, server: "
                                   "fixture.invalid, port: 8080}\n"};
            return std::string{"MATCH,PROXY\n"};
        }
    };

    static PreviewImport remoteRequest(SdkInstanceId instance, std::uint64_t query,
                                       bool subscription = false) {
        PreviewImport request{QueryId{query}, instance};
        if (subscription)
            request.source = SubscriptionSource{"Work", "https://fixture.invalid/feed?token=test",
                                                "Fixture/1.0", "Alpha", 1};
        else
            request.source =
                RemoteRoutingProfile{"Work", "https://fixture.invalid/rules?token=test"};
        return request;
    }

    static PreviewImport fileRequest(SdkInstanceId instance, std::uint64_t query,
                                     std::uint64_t token = 8) {
        PreviewImport request{QueryId{query}, instance};
        request.source = NodeListFile{ReadToken{token}};
        return request;
    }

    static PreviewImport profileRequest(SdkInstanceId instance, std::uint64_t query,
                                        std::uint64_t token = 8) {
        PreviewImport request{QueryId{query}, instance};
        request.source = RoutingProfileFile{ReadToken{token}};
        return request;
    }

    struct PreferenceMemory final : PreferenceStore {
        PreferenceSnapshot current{
            5, {Language::SimplifiedChinese, ProbeMethod::Http, LogRetention::Days7}};
        std::promise<void> entered;
        std::promise<void> resume;
        bool pause{};
        bool readable{true};
        bool mismatch{};
        bool loseReadback{};
        std::atomic_int saves{};
        std::optional<PreferenceSnapshot> readPreferences() override {
            if (!readable)
                return {};
            return current;
        }
        std::optional<PreferenceSnapshot>
        savePreferences(std::uint64_t expected, const PreferenceSnapshot& candidate) override {
            ++saves;
            if (expected != current.preferenceRevision)
                return {};
            if (pause) {
                entered.set_value();
                resume.get_future().wait_for(5s);
            }
            if (mismatch)
                return current;
            current = candidate;
            if (loseReadback) {
                loseReadback = false;
                return {};
            }
            return current;
        }
    };

private slots:
    void trafficStatsUseTheRequestedRangeAndHonorCancelledReads() {
        struct Storage final : TrafficStore {
            std::optional<std::uint64_t> beginStream() override { return 1; }
            bool accumulate(const TrafficWrite&) override { return false; }
            std::optional<std::vector<TrafficHour>> readHours(std::uint64_t first,
                                                              std::uint64_t end) override {
                if (end != 2402)
                    return {};
                std::vector<TrafficHour> data;
                if (first < 2400)
                    data.push_back({2399, 50, 60, false, true});
                data.push_back({2400, 1, 2, false, true});
                return data;
            }
        };
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {}, {},
                            SessionExecution::immediate, {}, {}, {}, {}, {},
                            std::make_shared<HourlyTrafficHistory>(
                                std::make_shared<Storage>(), [] { return 2401ULL * 3600000; }, 0));
        auto id = session::snapshot(sdk).sdkInstanceId;
        const GetTrafficStats day{QueryId{1}, id, TrafficRange::today};
        const GetTrafficStats week{QueryId{2}, id, TrafficRange::lastSevenDays};
        const auto daily = session::read<TrafficStats>(sdk, day);
        QVERIFY(daily.valid() && daily.available && daily.uploadBytes == 1 &&
                daily.downloadBytes == 2);
        PausedQueue pause;
        auto blocker = pause.pause(sdk);
        session::await(pause.entered);
        std::atomic_bool delivered{};
        auto late = sdk.runQuery(day, [&](auto) { delivered = true; });
        late.cancel();
        pause.resume.set_value();
        const auto weekly = session::read<TrafficStats>(sdk, week);
        QVERIFY(weekly.valid() && weekly.uploadBytes == 51 && weekly.downloadBytes == 62 &&
                !delivered.load());
        std::promise<TrafficStatsReply> rejected;
        auto handle = sdk.runQuery(GetTrafficStats{QueryId{3}, SdkInstanceId{id.value + 1}},
                                   [&](auto response) { rejected.set_value(std::move(response)); });
        QVERIFY(std::holds_alternative<PublicError>(session::await(rejected).result));
    }

    void logQueriesKeepAnIsolatedPageCursorAndSuppressCancelledDelivery() {
        struct Source final : ActivityStore, ActivityLogSource {
            std::atomic_bool blockRead{};
            std::promise<void> held, release;
            std::atomic_int attempts{};
            std::optional<std::uint64_t> eraseThrough(ActivityCategory, std::uint64_t) override {
                ++attempts;
                return {};
            }
            bool available(ActivityCategory category) const noexcept override {
                return category == ActivityCategory::Proxy;
            }
            bool append(ActivityCategory, const ActivityEntry&) override { return false; }
            std::optional<std::vector<StoredActivity>> read(ActivityCategory, std::uint64_t before,
                                                            std::size_t) override {
                if (blockRead.exchange(false)) {
                    held.set_value();
                    release.get_future().wait_for(5s);
                }
                std::vector<StoredActivity> rows;
                if (!before)
                    rows.push_back({30, {1500, ActivityOutcome::Direct, 12}});
                rows.push_back({20, {1000, ActivityOutcome::Proxied, 55}});
                return rows;
            }
        };
        auto source = std::make_shared<Source>();
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {}, {},
                            SessionExecution::immediate, {}, {}, {}, {},
                            std::make_shared<ActivityJournal>(source, source, true));
        auto id = session::snapshot(sdk).sdkInstanceId;
        auto page = session::read<ActivityLogPage>(sdk, ListProxyLogs{QueryId{1}, id, 0, 1});
        QVERIFY(page.valid() && page.nextCursor && page.rows.front().observedAtUtcMs == 1500);
        std::promise<ActivityLogReply> denied;
        auto bad = sdk.runQuery(ListDnsLogs{QueryId{2}, id, page.nextCursor, 1},
                                [&](auto value) { denied.set_value(std::move(value)); });
        QVERIFY(std::holds_alternative<PublicError>(session::await(denied).result));
        const auto dns = session::read<ActivityLogPage>(sdk, ListDnsLogs{QueryId{3}, id});
        QVERIFY(dns.valid() && !dns.available);
        PausedQueue pause;
        auto blocker = pause.pause(sdk);
        session::await(pause.entered);
        std::atomic_bool notified{};
        auto cancelled =
            sdk.runQuery(ListProxyLogs{QueryId{4}, id}, [&](auto) { notified = true; });
        cancelled.cancel();
        pause.resume.set_value();
        auto last =
            session::read<ActivityLogPage>(sdk, ListProxyLogs{QueryId{5}, id, page.nextCursor, 1});
        QVERIFY(last.valid() && !last.nextCursor && last.rows.front().durationMs == 55 &&
                !notified && last.clearToken);
        QVERIFY(session::submit(sdk, {id, RequestId{99},
                                      ClearActivityLogs{LogCategory::proxy, *last.clearToken}})
                    .accepted());
        QTRY_VERIFY(session::result(sdk, id, 99).status == RequestStatus::failed);
        QVERIFY(!session::result(sdk, id, 99).clearedLogCount);
        // 读屏障固定排队位置，取消必须在工作线程取得写权限前完成。
        source->blockRead = true;
        auto parked = sdk.runQuery(ListProxyLogs{QueryId{6}, id}, [](auto) {});
        session::await(source->held);
        QVERIFY(session::submit(sdk, {id, RequestId{100},
                                      ClearActivityLogs{LogCategory::proxy, *page.clearToken}})
                    .accepted());
        auto replay = [&](std::uint64_t n) {
            return session::submit(sdk, {id, RequestId{n},
                                         ClearActivityLogs{LogCategory::proxy, *page.clearToken}})
                .accepted();
        };
        QVERIFY(replay(102));
        QVERIFY(
            session::submit(sdk, {id, RequestId{101}, CancelRequest{RequestId{100}}}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 100).status == RequestStatus::cancelled);
        QVERIFY(replay(103));
        source->release.set_value();
        QTRY_VERIFY(session::result(sdk, id, 102).status == RequestStatus::failed);
        QTRY_VERIFY(session::result(sdk, id, 103).status == RequestStatus::failed);
        (void)session::read<ActivityLogPage>(sdk, ListProxyLogs{QueryId{7}, id});
        QCOMPARE(source->attempts.load(), 1);
    }

    void clearAfterSelectedGroupDeletionKeepsRuntimeAndRejectsReplay() {
        struct Remaining final : BlockedStore {
            LocalCatalog data{
                {5, 3}, {{6, "left.invalid", 81, "Remaining"}}, {}, {}, {{3, "Left", 123, {7}}}};
            std::optional<LocalCatalog> readCatalog() override {
                data.nodes.front().subscriptionId = 3;
                data.highestRemovedNodeId = 7;
                return data;
            }
            CommitState saveCatalog(const CatalogWrite&, const LocalCatalog& next) override {
                ++writes;
                data = next;
                return CommitState::Committed;
            }
        };
        auto store = std::make_unique<Remaining>();
        auto& memory = *store;
        DesktopRequests sdk([] { return false; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto initial = session::snapshot(sdk);
        QVERIFY(initial.catalogAvailable && !initial.selectedNodeId);
        auto id = initial.sdkInstanceId;
        const auto catalog = initial.catalogRevision;
        const auto runtime = initial.runtimeRevision;
        ClearAllNodes clear{catalog, runtime, {{}, catalog, runtime}};
        DesktopCommand command{id, RequestId{1}, clear};
        QVERIFY(session::submit(sdk, command).accepted());
        QTRY_VERIFY(session::result(sdk, id, 1).status == RequestStatus::succeeded);
        QVERIFY(session::submit(sdk, command).accepted());
        QVERIFY(!session::submit(sdk, {id, RequestId{2}, clear}).accepted());
        auto final = session::snapshot(sdk);
        QCOMPARE(final.catalogRevision.value, 6u);
        QCOMPARE(final.runtimeRevision, runtime);
        QVERIFY(final.nodeGroups.empty() && !final.activeNodeId && !final.selectedNodeId);
        QVERIFY(memory.data.highestRemovedNodeId == 7 && memory.writes == 1);
    }

    void autoResumeDoesNotTrustLateSuccessAfterOnlineEvidenceIsLost() {
        std::promise<void> waiting, cancelled, permit;
        std::atomic_uint starts{}, stops{};
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [&](const SessionStartRequest& start) {
                if (++starts > 1) {
                    std::stop_callback abort(start.stop, [&] { cancelled.set_value(); });
                    waiting.set_value();
                    permit.get_future().wait_for(4s);
                }
                return true;
            },
            {}, {}, {}, SessionExecution::worker);
        auto id = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(id, 1)).accepted());
        QTRY_VERIFY(session::snapshot(sdk).runtimeGeneration);
        sdk.reportNetworkStatus({NetworkState::Offline, 1});
        QTRY_VERIFY(session::snapshot(sdk).connectionState == ConnectionState::waitingNetwork);
        sdk.reportNetworkStatus({NetworkState::Online, 2});
        session::await(waiting);
        sdk.reportNetworkStatus({NetworkState::Unknown, 3});
        session::await(cancelled);
        sdk.reportNetworkStatus({NetworkState::Online, 4});
        permit.set_value();
        QTRY_VERIFY(session::snapshot(sdk).connectionState == ConnectionState::off);
        QCOMPARE(stops.load(), 2u);
        QCOMPARE(starts.load(), 2u);
    }

    void shutdownWhileWaitingDoesNotReturnAReleasedLeaseTwice() {
        std::atomic_uint stops{};
        DesktopRequests sdk([&] { return ++stops == 1; }, session::catalog(),
                            [](const SessionStartRequest&) { return true; });
        auto id = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(id, 1)).accepted());
        QVERIFY(session::afterStart(sdk).runtimeGeneration);
        sdk.reportNetworkStatus({NetworkState::Offline, 1});
        QTRY_VERIFY(session::snapshot(sdk).connectionState == ConnectionState::waitingNetwork);
        std::promise<void> closed;
        sdk.beginDesktopShutdown([&] { closed.set_value(); });
        session::await(closed);
        QCOMPARE(stops.load(), 1u);
    }

    void pausedOfflineDeadlineRequiresOnlineAndConfirmedRelease() {
        std::atomic_uint starts{}, stops{};
        std::atomic_uint64_t now{100};
        std::atomic_bool released{true};
        DesktopRequests sdk(
            [&] {
                ++stops;
                return released.load();
            },
            session::catalog(),
            [&](const SessionStartRequest&) { return SessionStartReceipt::verified(++starts); }, {},
            {}, {}, SessionExecution::worker, {}, {}, {}, [&] { return now.load(); });
        auto id = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(id, 1)).accepted());
        QTRY_VERIFY(session::snapshot(sdk).runtimeGeneration);
        QVERIFY(session::submit(sdk, {id, RequestId{2}, PauseConnection{RuntimeGeneration{1}}})
                    .accepted());
        QTRY_VERIFY(session::snapshot(sdk).pauseId);
        sdk.reportNetworkStatus({NetworkState::Offline, 10});
        sdk.reportNetworkStatus({NetworkState::Online, 11});
        QVERIFY(session::afterStart(sdk).pauseId);
        sdk.reportNetworkStatus({NetworkState::Offline, 12});
        QCOMPARE(session::snapshot(sdk).networkStatus, NetworkAvailability::offline);
        now = 600000;
        sdk.checkResumeDeadline();
        sdk.reportNetworkStatus({NetworkState::Unknown, 13});
        QVERIFY(session::afterStart(sdk).pauseId);
        QCOMPARE(starts.load(), 1u);
        sdk.reportNetworkStatus({NetworkState::Online, 14});
        sdk.checkResumeDeadline();
        QTRY_VERIFY(session::snapshot(sdk).runtimeGeneration == RuntimeGeneration{2});
        released = false;
        sdk.reportNetworkStatus({NetworkState::Offline, 15});
        QTRY_VERIFY(session::snapshot(sdk).proxyLeaseState == ProxyLeaseState::unknown);
        sdk.reportNetworkStatus({NetworkState::Online, 16});
        QCOMPARE(session::afterStart(sdk).connectionState, ConnectionState::fault);
        QCOMPARE(starts.load(), 2u);
        released = true;
        QVERIFY(session::submit(sdk, session::stop(id, 3)).accepted());
        QTRY_VERIFY(session::snapshot(sdk).connectionState == ConnectionState::off);
        QCOMPARE(stops.load(), 3u);
    }

    void offlineCancelsRemoteReadsWithoutRevivingThemOnReconnect() {
        auto remote = std::make_shared<BlockedRemote>();
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::make_unique<BlockedStore>(),
                                                             nullptr, nullptr, remote));
        const auto id = session::snapshot(sdk).sdkInstanceId;
        std::promise<PreviewReply> first, second, blocked;
        auto query = [&](int n, std::promise<PreviewReply>& output) {
            return sdk.runQuery(remoteRequest(id, n, n != 1), [&output](PreviewReply reply) {
                output.set_value(std::move(reply));
            });
        };
        auto active = query(1, first);
        QVERIFY(session::await(remote->entered));
        auto queued = query(2, second);
        QVERIFY(!session::snapshot(sdk).networkStatus);
        sdk.reportNetworkStatus({NetworkState::Offline, 10});
        session::await(remote->stopped);
        sdk.reportNetworkStatus({NetworkState::Online, 9});
        QCOMPARE(session::snapshot(sdk).networkStatus, NetworkAvailability::offline);
        auto rejected = query(3, blocked);
        QVERIFY(std::holds_alternative<PublicError>(session::await(blocked).result));
        sdk.reportNetworkStatus({NetworkState::Online, 11});
        QCOMPARE(session::snapshot(sdk).networkStatus, NetworkAvailability::online);
        remote->resume.set_value();
        QVERIFY(std::holds_alternative<PublicError>(session::await(first).result));
        QVERIFY(std::holds_alternative<PublicError>(session::await(second).result));
        QCOMPARE(remote->reads.load(), 1);
    }

    void explicitResumeAndCancellationRejectStaleAndForeignPlans() {
        std::atomic_uint starts{}, stops{};
        std::atomic_uint64_t now{30000};
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [&](const SessionStartRequest&) { return SessionStartReceipt::verified(++starts); }, {},
            {}, {}, SessionExecution::worker, {}, {}, {}, [&] { return now.load(); });
        auto id = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(id, 1)).accepted());
        QTRY_VERIFY(session::snapshot(sdk).connectionEnabled);
        QVERIFY(session::submit(sdk, {id, RequestId{2}, PauseConnection{RuntimeGeneration{1}}})
                    .accepted());
        QTRY_VERIFY(session::snapshot(sdk).pauseId);
        auto pause = session::snapshot(sdk).pauseId;
        QVERIFY(!session::submit(
                     sdk, {SdkInstanceId{id.value + 1}, RequestId{3}, ResumeConnection{pause}})
                     .accepted());
        QVERIFY(!session::submit(sdk, {id, RequestId{4}, ResumeConnection{pause + 1}}).accepted());
        DesktopCommand resume{id, RequestId{5}, ResumeConnection{pause}};
        QVERIFY(session::submit(sdk, resume).accepted());
        QTRY_VERIFY(session::result(sdk, id, 5).status == RequestStatus::succeeded);
        QCOMPARE(starts.load(), 2u);
        QVERIFY(session::submit(sdk, resume).accepted());
        QVERIFY(session::submit(sdk, {id, RequestId{6}, PauseConnection{RuntimeGeneration{2}}})
                    .accepted());
        QTRY_VERIFY(session::snapshot(sdk).pauseId);
        QVERIFY(session::snapshot(sdk).pauseId != pause);
        QVERIFY(!session::submit(sdk, {id, RequestId{7}, ResumeConnection{pause}}).accepted());
        QVERIFY(session::submit(sdk, session::stop(id, 8)).accepted());
        QTRY_VERIFY(session::result(sdk, id, 8).status == RequestStatus::succeeded);
        now = 800000;
        sdk.checkResumeDeadline();
        QCOMPARE(session::snapshot(sdk).connectionState, ConnectionState::off);
        QCOMPARE(starts.load(), 2u);
        QCOMPARE(stops.load(), 2u);
    }

    void pausedResumeIsSingleUseAndCannotCreateASecondUserResult() {
        std::atomic_uint starts{}, stops{};
        std::atomic_uint64_t now{120000};
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [&](const SessionStartRequest&) {
                return ++starts == 1 ? SessionStartReceipt::verified(91)
                                     : SessionStartReceipt{false};
            },
            {}, {}, {}, SessionExecution::worker, {}, {}, {}, [&] { return now.load(); });
        const auto id = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(id, 1)).accepted());
        QTRY_VERIFY(session::snapshot(sdk).connectionEnabled);
        QVERIFY(!session::submit(sdk, {id, RequestId{2}, PauseConnection{RuntimeGeneration{90}}})
                     .accepted());
        DesktopCommand cmd{id, RequestId{3}, PauseConnection{RuntimeGeneration{91}}};
        QVERIFY(session::submit(sdk, cmd).accepted());
        QTRY_VERIFY(session::snapshot(sdk).pauseId);
        auto state = session::snapshot(sdk);
        QVERIFY(state.validPause() && state.resumeAtUtc == 420000 && state.connectionEnabled);
        QVERIFY(session::submit(sdk, cmd).accepted());
        QCOMPARE(stops.load(), 1u);
        const auto count = state.recentRequestResults.size();
        now = 419999;
        sdk.checkResumeDeadline();
        QCOMPARE(session::snapshot(sdk).pauseId, state.pauseId);
        QCOMPARE(starts.load(), 1u);
        now = 420000;
        sdk.checkResumeDeadline();
        QTRY_VERIFY(!session::snapshot(sdk).pauseId);
        sdk.checkResumeDeadline();
        auto after = session::snapshot(sdk);
        QVERIFY(after.connectionState == ConnectionState::off && after.validPause());
        QCOMPARE(after.recentRequestResults.size(), count);
        QCOMPARE(session::result(sdk, id, 3).status, RequestStatus::succeeded);
        QCOMPARE(starts.load(), 2u);
    }

    void interruptedFallbackReadback_data() {
        QTest::addColumn<bool>("disconnect");
        QTest::addColumn<bool>("expired");
        QTest::newRow("user") << true << false;
        QTest::newRow("network") << false << false;
        QTest::newRow("edge") << false << false;
        QTest::newRow("expired") << false << true;
    }

    void interruptedFallbackReadback() {
        QFETCH(bool, disconnect);
        QFETCH(bool, expired);
        struct Monitor final : NetworkStatusMonitor {
            std::atomic_bool online{true};
            std::optional<NetworkSample> latest() const noexcept override {
                return NetworkSample{online.load() ? NetworkState::Online : NetworkState::Offline,
                                     1};
            }
        };
        struct Store final : BlockedStore {
            std::optional<LocalCatalog> readCatalog() override {
                LocalCatalog data{
                    {3, 2}, {{2, "server.invalid", 80, "A"}, {3, "backup.invalid", 81, "B"}}, 2};
                data.fallbackEnabled = true;
                return data;
            }
        };
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        VerifiedSession verified(runtime);
        ActiveExitCheck checks;
        auto monitor = std::make_shared<Monitor>();
        checks.monitor = monitor;
        checks.inspect = [&] {
            return ActiveExitFacts{runtime.generation.load(), runtime.activeNode.load(), true,
                                   runtime.held.load()};
        };
        checks.probe.execute = [](const ProbeTask& task, std::stop_token) {
            return LatencyResult{task.identity, LatencyStatus::Failed, {}};
        };
        checks.fallbackTargetId = 4;
        std::thread::id probeThread{};
        checks.now = [&] {
            // 核验者完成并交接后才由目录线程读时钟，模拟排队跨过有效期。
            const bool queued =
                probeThread != std::thread::id{} && probeThread != std::this_thread::get_id();
            return std::chrono::steady_clock::time_point{} + (expired && queued ? 40s : 1s);
        };
        checks.fallbackProbe.execute = [&](const ProbeTask& task, std::stop_token) {
            probeThread = std::this_thread::get_id();
            return LatencyResult{task.identity, LatencyStatus::Success, 17};
        };
        auto store = std::make_unique<Store>();
        auto& memory = *store;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, nullptr, &runtime,
                                             &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {}, {},
            SessionExecution::immediate, {}, {}, checks);
        auto id = session::snapshot(sdk).sdkInstanceId;
        SetConnectionEnabled start{true, NodeId{2}, CatalogRevision{3}, RuntimeRevision{2}};
        QVERIFY(session::submit(sdk, {id, RequestId{1}, start}).accepted());
        auto state = session::afterStart(sdk);
        QVERIFY(state.connectionEnabled && state.runtimeGeneration);
        runtime.pauseSelectionReadback = true;
        sdk.reportExitConcern(*state.runtimeGeneration, NodeId{2});
        if (expired) {
            QTRY_VERIFY(session::snapshot(sdk).interruptedNodeId == NodeId{2});
            QCOMPARE(runtime.selectionWrites.load(), 0u);
            return;
        }
        QTRY_VERIFY(runtime.selectionWaiting.load());
        QCOMPARE(session::snapshot(sdk).activeNodeId, NodeId{2});
        if (disconnect) {
            QVERIFY(session::submit(sdk, session::stop(id, 2)).accepted());
            QTRY_VERIFY(session::result(sdk, id, 2).status == RequestStatus::succeeded);
        } else if (std::string_view(QTest::currentDataTag()) == "edge") {
            sdk.reportNetworkStatus({NetworkState::Offline, 9});
            sdk.reportNetworkStatus({NetworkState::Online, 10});
            QTRY_VERIFY(session::snapshot(sdk).runtimeGeneration &&
                        session::snapshot(sdk).runtimeGeneration != state.runtimeGeneration);
            auto back = session::snapshot(sdk);
            QVERIFY(back.activeNodeId == NodeId{2} && !back.interruptedNodeId);
            QCOMPARE(runtime.stops.load(), 1u);
            QCOMPARE(runtime.plans.load(), 2u);
            QVERIFY(session::submit(sdk, session::stop(id, 3)).accepted());
            QTRY_VERIFY(runtime.idle());
            return;
        } else {
            monitor->online = false;
            runtime.resumeSelection();
            QTRY_VERIFY(!session::snapshot(sdk).connectionEnabled);
        }
        auto after = session::snapshot(sdk);
        QVERIFY(after.interruptedNodeId.has_value() != disconnect && !after.activeNodeId &&
                after.selectedNodeId == NodeId{2});
        QCOMPARE(memory.writes.load(), 0);
        QCOMPARE(runtime.stops.load(), 1u);
    }

    void fallbackRejectsMissingGroupAndDoesNotStartAConnection() {
        auto store = std::make_unique<BlockedStore>();
        auto& memory = *store;
        memory.resume.set_value();
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto state = session::snapshot(sdk);
        auto id = state.sdkInstanceId;
        SetFallbackPolicy policy{true, GroupId{8}, state.catalogRevision, state.runtimeRevision};
        QVERIFY(!session::submit(sdk, {id, RequestId{2}, policy}).accepted());
        policy.groupId = GroupId{1};
        QVERIFY(session::submit(sdk, {id, RequestId{3}, policy}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 3).status == RequestStatus::succeeded);
        auto saved = session::snapshot(sdk);
        QVERIFY(saved.fallbackEnabled && saved.fallbackGroupId == GroupId{1} &&
                !saved.connectionEnabled);
        QCOMPARE(memory.writes.load(), 1u);
    }

    void stoppingAnInFlightExitCheckDoesNotCreateARetry() {
        struct Monitor final : NetworkStatusMonitor {
            std::optional<NetworkSample> latest() const noexcept override {
                return NetworkSample{NetworkState::Online, 1};
            }
        };
        std::promise<void> entered, released;
        std::atomic_uint probes{}, stops{};
        ActiveExitCheck checks;
        checks.monitor = std::make_shared<Monitor>();
        checks.inspect = [] { return ActiveExitFacts{41, 2, true, true}; };
        checks.probe.execute = [&](const ProbeTask& task, std::stop_token cancel) {
            if (++probes == 1) {
                entered.set_value();
                std::stop_callback notify(cancel, [&] { released.set_value(); });
                released.get_future().wait_for(3s);
            }
            return LatencyResult{task.identity, LatencyStatus::Failed, {}};
        };
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [](const SessionStartRequest&) { return SessionStartReceipt::verified(41); }, {}, {},
            {}, SessionExecution::immediate, {}, {}, checks);
        auto id = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(id, 1)).accepted());
        QVERIFY(session::afterStart(sdk).connectionEnabled);
        sdk.reportExitConcern(RuntimeGeneration{40}, NodeId{2});
        QVERIFY(session::snapshot(sdk).connectionEnabled);
        QCOMPARE(probes.load(), 0u);
        sdk.reportExitConcern(RuntimeGeneration{41}, NodeId{2});
        QVERIFY(entered.get_future().wait_for(2s) == std::future_status::ready);
        sdk.reportExitConcern(RuntimeGeneration{41}, NodeId{2});
        QVERIFY(session::submit(sdk, {id, RequestId{2}, SetConnectionEnabled{false}}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 2).status == RequestStatus::succeeded);
        auto after = session::snapshot(sdk);
        QVERIFY(!after.interruptedNodeId && !after.connectionEnabled);
        QCOMPARE(probes.load(), 1u);
        QCOMPARE(stops.load(), 1u);
    }

    void selectingASceneAndOverridingItsModeHaveDifferentTargets() {
        struct Store final : BlockedStore {
            std::optional<LocalCatalog> readCatalog() override {
                auto data = BlockedStore::readCatalog();
                data->selectedScene = 0;
                return data;
            }
        };
        auto store = std::make_unique<Store>();
        auto& memory = *store;
        memory.resume.set_value();
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        const auto state = session::snapshot(sdk);
        const auto id = state.sdkInstanceId;
        QVERIFY(state.selectedScene == SceneId::home);
        SetRouteMode target{RouteMode::scene, state.catalogRevision, state.runtimeRevision,
                            SceneId::home};
        QVERIFY(!session::submit(sdk, {id, RequestId{1}, target}).accepted());
        target.routeMode = RouteMode::profile;
        target.sceneId.reset();
        QVERIFY(session::submit(sdk, {id, RequestId{2}, target}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 2).status == RequestStatus::succeeded);
        const auto after = session::snapshot(sdk);
        QVERIFY(!after.selectedScene && after.routeMode == RouteMode::profile &&
                after.runtimeRevision.value == state.runtimeRevision.value + 1);
        SetSceneRouteMode stale{SceneId::office, RouteMode::direct, state.catalogRevision,
                                state.runtimeRevision};
        QVERIFY(!session::submit(sdk, {id, RequestId{3}, stale}).accepted());
        QCOMPARE(memory.writes.load(), 1);
    }

    void singleRemovalDoesNotChooseAnUnrelatedNodeOrAcceptUnknownScope() {
        struct Store final : BlockedStore {
            std::optional<LocalCatalog> readCatalog() override {
                LocalCatalog data{{3, 2},
                                  {{2, "server.invalid", 80, "A"}, {3, "other.invalid", 80, "B"}},
                                  2,
                                  {},
                                  {{2, "Alpha", 123, {7}}, {3, "Bravo", 124, {8}}}};
                data.nodes[0].subscriptionId = 2;
                data.nodes[1].subscriptionId = 3;
                return data;
            }
        };
        auto store = std::make_unique<Store>();
        auto& memory = *store;
        memory.resume.set_value();
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto state = session::snapshot(sdk);
        const auto id = state.sdkInstanceId;
        auto remove = [&](std::uint64_t seq, SubscriptionId scope) {
            return session::submit(sdk, {id, RequestId{seq},
                                         DeleteNodeSubscription{scope,
                                                                state.catalogRevision,
                                                                state.runtimeRevision,
                                                                {scope,
                                                                 state.catalogRevision,
                                                                 state.runtimeRevision,
                                                                 {},
                                                                 {state.selectedNodeId}}}});
        };
        QVERIFY(!remove(1, SubscriptionId{9}).accepted());
        QCOMPARE(memory.writes.load(), 0);
        QVERIFY(remove(2, SubscriptionId{2}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 2).status == RequestStatus::succeeded);
        auto after = session::snapshot(sdk);
        QVERIFY(!after.selectedNodeId && after.nodeGroups.size() == 1 &&
                after.nodeGroups.front().subscriptionId == SubscriptionId{3});
        QVERIFY(!remove(3, SubscriptionId{3}).accepted());
        QCOMPARE(memory.writes.load(), 1);
    }

    void removalChecksHeldIdentityBeforeStoppingAndRetainsCatalogOnSaveFailure() {
        std::atomic_uint stops{};
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(), [](const auto&) { return true; });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        const auto state = session::afterStart(sdk);
        QVERIFY(state.connectionEnabled && state.runtimeGeneration);
        ClearAllNodes clear{state.catalogRevision,
                            state.runtimeRevision,
                            {{},
                             state.catalogRevision,
                             state.runtimeRevision,
                             state.runtimeGeneration,
                             state.selectedNodeId,
                             state.activeNodeId}};
        clear.confirmation.generation = RuntimeGeneration{state.runtimeGeneration->value + 1};
        QVERIFY(!session::submit(sdk, {instance, RequestId{2}, clear}).accepted());
        clear.confirmation.generation = state.runtimeGeneration;
        clear.confirmation.activeNodeId.reset();
        QVERIFY(!session::submit(sdk, {instance, RequestId{3}, clear}).accepted());
        QCOMPARE(stops.load(), 0u);
        clear.confirmation.activeNodeId = state.activeNodeId;
        QVERIFY(session::submit(sdk, {instance, RequestId{4}, clear}).accepted());
        QTRY_VERIFY(session::result(sdk, instance, 4).status == RequestStatus::failed);
        const auto after = session::snapshot(sdk);
        QVERIFY(!after.connectionEnabled && !after.runtimeGeneration && !after.activeNodeId &&
                after.selectedNodeId == state.selectedNodeId &&
                after.catalogRevision == state.catalogRevision && after.catalogAvailable &&
                after.nodeGroups.size() == 1);
        QVERIFY(session::submit(sdk, {instance, RequestId{4}, clear}).accepted());
        QVERIFY(!session::submit(sdk, {instance, RequestId{5}, clear}).accepted());
        QCOMPARE(stops.load(), 1u);
    }

    void predictionUsesTheActiveProfileAndEffectiveModeAtOneVersion() {
        struct Store final : BlockedStore {
            std::optional<LocalCatalog> readCatalog() override {
                LocalCatalog data{
                    {3, 2},
                    {{2, "proxy.invalid", 80, "Entry"}},
                    2,
                    {{3, "Work.conf", "DOMAIN-SUFFIX,office.example,DIRECT\nMATCH,PROXY\n", 61}}};
                data.activeProfileId = 3;
                data.routeMode = ControlMode::Global;
                return data;
            }
        };
        auto store = std::make_unique<Store>();
        auto& memory = *store;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        const auto state = session::snapshot(sdk);
        PredictDomainRoute query{QueryId{1},
                                 state.sdkInstanceId,
                                 3,
                                 state.catalogRevision,
                                 state.runtimeRevision,
                                 "https://intranet.office.example:443/calendar?private=fixture"};
        const auto prediction = session::read<DomainRoutePrediction>(sdk, query);
        QVERIFY(prediction.valid() && prediction.matched == PredictedRoute::direct &&
                prediction.effective == PredictedRoute::proxy && prediction.ruleLine == 1);
        QCOMPARE(prediction.host, std::string{"intranet.office.example"});
        query.queryId = QueryId{2};
        query.destination = "https://";
        auto unknown = session::read<DomainRoutePrediction>(sdk, query);
        QVERIFY(unknown.valid() && unknown.host.empty() && !unknown.ruleLine);
        const auto refused = [&] {
            std::promise<QueryReply<DomainRoutePrediction>> reply;
            auto handle = sdk.runQuery(query, [&](auto item) { reply.set_value(std::move(item)); });
            return std::holds_alternative<PublicError>(session::await(reply).result);
        };
        query.queryId = QueryId{3};
        query.profileId = 1;
        query.destination = "intranet.office.example";
        QVERIFY(refused());
        query.queryId = QueryId{4};
        query.profileId = 3;
        query.runtimeRevision = RuntimeRevision{1};
        QVERIFY(refused());
        query.queryId = QueryId{5};
        query.runtimeRevision = state.runtimeRevision;
        query.catalogRevision = CatalogRevision{2};
        QVERIFY(refused());
        QCOMPARE(memory.writes.load(), 0);
    }

    void directConnectionDetailsRetainTheSelectionWithoutClaimingAnOutlet() {
        struct Store final : BlockedStore {
            std::optional<LocalCatalog> readCatalog() override {
                auto data = BlockedStore::readCatalog();
                data->routeMode = ControlMode::Direct;
                return data;
            }
        };
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::make_unique<Store>()),
                            [](const SessionStartRequest& start) {
                                return start.routeMode == ControlMode::Direct;
                            });
        const auto id = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(id, 1)).accepted());
        const auto state = session::afterStart(sdk);
        QVERIFY(state.runtimeGeneration && !state.activeNodeId && state.connectionEnabled);
        const auto detail = session::read<ConnectionDetails>(
            sdk, GetConnectionDetails{QueryId{90}, id, *state.runtimeGeneration});
        QVERIFY(!detail.activeNodeId && !detail.previousNodeId &&
                detail.selectedNodeId == NodeId{2} && detail.routeMode == RouteMode::direct);
        QVERIFY(session::submit(sdk, session::stop(id, 2)).accepted());
    }

    void modeWriteTracksTheConfirmedVersionWithoutRewritingNodes() {
        auto store = std::make_unique<BlockedStore>();
        auto& memory = *store;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        auto mode =
            SetRouteMode{RouteMode::profile, before.catalogRevision, before.runtimeRevision};
        QVERIFY(!session::submit(sdk, {id, RequestId{12}, mode}).accepted());
        mode.routeMode = RouteMode::proxy;
        QVERIFY(session::submit(sdk, {id, RequestId{13}, mode}).accepted());
        QTRY_COMPARE(memory.writes.load(), 1);
        QCOMPARE(session::snapshot(sdk).routeMode, RouteMode::profile);
        memory.resume.set_value();
        QTRY_VERIFY(session::result(sdk, id, 13).status == RequestStatus::succeeded);
        const auto after = session::snapshot(sdk);
        QVERIFY(after.catalogRevision == before.catalogRevision &&
                after.runtimeRevision.value == before.runtimeRevision.value + 1 &&
                after.routeMode == RouteMode::proxy &&
                after.selectedNodeId == before.selectedNodeId);
        mode.routeMode = RouteMode::profile;
        QVERIFY(!session::submit(sdk, {id, RequestId{14}, mode}).accepted());
        QCOMPARE(memory.writes.load(), 1);
    }

    void restoringAProfileRequiresTheMatchingDefaultEvenWithFreshVersions() {
        struct Store final : BlockedStore {
            std::optional<LocalCatalog> readCatalog() override {
                return LocalCatalog{
                    {4, 2},
                    {{2, "host.invalid", 80, "Entry"}},
                    2,
                    {{3, "Work.conf", "MATCH,DIRECT", 42}, {4, "Office.conf", "MATCH,PROXY", 43}}};
            }
            CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog&) override {
                ++writes;
                last = write;
                return CommitState::Committed;
            }
        };
        auto store = std::make_unique<Store>();
        auto& memory = *store;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        const auto initial = session::snapshot(sdk);
        const auto id = initial.sdkInstanceId;
        auto set = SetDefaultRoutingProfile{3, initial.catalogRevision, initial.runtimeRevision};
        QVERIFY(session::submit(sdk, {id, RequestId{1}, set}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 1).status == RequestStatus::succeeded);
        auto snapshot = session::snapshot(sdk);
        QCOMPARE(snapshot.defaultRoutingProfileId, 3u);
        QCOMPARE(snapshot.activeRoutingProfileId, 1u);
        QCOMPARE(snapshot.runtimeRevision, initial.runtimeRevision);
        QCOMPARE(snapshot.catalogRevision.value, 5u);
        ActivateRoutingProfile action{4, snapshot.catalogRevision, snapshot.runtimeRevision, true};
        QVERIFY(!session::submit(sdk, {id, RequestId{2}, action}).accepted());
        action.profileId = 3;
        action.catalogRevision = initial.catalogRevision;
        QVERIFY(!session::submit(sdk, {id, RequestId{3}, action}).accepted());
        QCOMPARE(memory.writes.load(), 1);
        action.catalogRevision = snapshot.catalogRevision;
        QVERIFY(session::submit(sdk, {id, RequestId{4}, action}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 4).status == RequestStatus::succeeded);
        snapshot = session::snapshot(sdk);
        QCOMPARE(snapshot.activeRoutingProfileId, snapshot.defaultRoutingProfileId);
        QCOMPARE(snapshot.runtimeRevision.value, 3u);
        QCOMPARE(memory.writes.load(), 2);
    }

    void profileDetailsFollowOneCatalogAndActivationOnlyAdvancesRuntime() {
        struct Store final : BlockedStore {
            std::optional<LocalCatalog> readCatalog() override {
                return LocalCatalog{
                    {3, 2},
                    {{2, "proxy.invalid", 80, "Entry"}},
                    2,
                    {{3, "Studio.conf", "DOMAIN,corp.invalid,DIRECT\r\nMATCH,PROXY\n", 61}}};
            }
        };
        auto store = std::make_unique<Store>();
        auto& memory = *store;
        memory.resume.set_value();
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        GetRoutingProfile query{QueryId{1}, id, 3, before.catalogRevision};
        const auto profile = session::read<RoutingProfileDetails>(sdk, query);
        QCOMPARE(profile.name, std::string{"Studio.conf"});
        QCOMPARE(profile.rules,
                 (std::vector<std::string>{"DOMAIN,corp.invalid,DIRECT", "MATCH,PROXY"}));
        query.catalogRevision = CatalogRevision{2};
        std::promise<QueryReply<RoutingProfileDetails>> reply;
        auto waiting =
            sdk.runQuery(query, [&](auto response) { reply.set_value(std::move(response)); });
        QVERIFY(std::holds_alternative<PublicError>(session::await(reply).result));
        ActivateRoutingProfile activation{1, before.catalogRevision, before.runtimeRevision};
        QVERIFY(!session::submit(sdk, {id, RequestId{2}, activation}).accepted());
        activation.profileId = 3;
        QVERIFY(session::submit(sdk, {id, RequestId{3}, activation}).accepted());
        QTRY_VERIFY(session::result(sdk, id, 3).status == RequestStatus::succeeded);
        auto after = session::snapshot(sdk);
        QCOMPARE(after.catalogRevision, before.catalogRevision);
        QCOMPARE(after.runtimeRevision.value, 3u);
        QCOMPARE(after.activeRoutingProfileId, 3u);
        QCOMPARE(after.defaultRoutingProfileId, 1u);
        QCOMPARE(memory.writes.load(), 1);
        QVERIFY(!after.connectionEnabled);
    }

    void telemetryRejectsMismatchedIdentitiesAndSupportsReentrantRelease() {
        const auto source = std::make_shared<nuclearboat::tests::ControlledTrafficSource>();
        DesktopRequests sdk([] { return true; }, session::catalog(),
                            [](const auto&) { return true; }, {}, {}, {},
                            SessionExecution::immediate, source);
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const auto ignore = [](ConnectionRateSample) {};
        auto offline = sdk.subscribeToTelemetry({instance, RuntimeGeneration{1}}, ignore);
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        const auto initial = session::afterStart(sdk);
        QVERIFY(initial.runtimeGeneration);
        const auto generation = *initial.runtimeGeneration;
        auto wrong =
            sdk.subscribeToTelemetry({SdkInstanceId{instance.value + 1}, generation}, ignore);
        auto next =
            sdk.subscribeToTelemetry({instance, RuntimeGeneration{generation.value + 1}}, ignore);
        QCOMPARE(source->subscriptions.load(), 0u);
        Subscription one;
        unsigned calls{};
        one = sdk.subscribeToTelemetry({instance, generation}, [&](ConnectionRateSample) {
            ++calls;
            one.release();
        });
        auto second = sdk.subscribeToTelemetry({instance, generation}, ignore);
        QCOMPARE(source->active.load(), 2u);
        source->push({generation.value, 1, 10, 20, 1000});
        source->push({generation.value, 2, 12, 22, 2000});
        QVERIFY(calls == 1 && source->active == 1);
        QCOMPARE(session::snapshot(sdk).eventSequence, initial.eventSequence);
        QVERIFY(session::submit(sdk, session::stop(instance, 2)).accepted());
        QVERIFY(!session::snapshot(sdk).connectionEnabled && !source->active);
        second.release();
        QCOMPARE(source->releases.load(), 2u);
    }
    void detailsAreBoundToTheHeldGeneration() {
        DesktopRequests offline([] { return true; }, session::catalog());
        QVERIFY(!session::snapshot(offline).connectionAvailable);
        DesktopRequests sdk([] { return true; }, session::catalog(),
                            [](const auto&) { return true; });
        auto state = session::snapshot(sdk);
        const auto instance = state.sdkInstanceId;
        QVERIFY(state.connectionAvailable && !state.connectedAtUnixMs);
        session::submit(sdk, session::start(instance, 901));
        state = session::afterStart(sdk);
        QVERIFY(state.connectionEnabled && state.connectedAtUnixMs && state.runtimeGeneration);
        const GetConnectionDetails query{QueryId{81}, instance, *state.runtimeGeneration};
        const auto detail = session::read<ConnectionDetails>(sdk, query);
        QVERIFY(!state.onlineSelectionAvailable && !state.onlineAppendAvailable &&
                !detail.previousNodeId);
        std::promise<PreviewReply> denied;
        auto heldPreview =
            sdk.runQuery(PreviewImport{QueryId{904}, instance, "demo.test", 8080, "B"},
                         [&](auto reply) { denied.set_value(std::move(reply)); });
        QVERIFY(std::holds_alternative<PublicError>(session::await(denied).result));
        const auto refused = session::submit(
            sdk, {instance, RequestId{903},
                  SelectNode{NodeId{2}, state.catalogRevision, state.runtimeRevision}});
        QVERIFY(!refused.accepted() &&
                session::snapshot(sdk).runtimeGeneration == state.runtimeGeneration);
        QVERIFY(detail.activeNodeId == state.activeNodeId &&
                detail.selectedNodeId == state.selectedNodeId &&
                detail.runtimeGeneration == state.runtimeGeneration &&
                detail.routeMode == RouteMode::profile);
        session::submit(sdk, session::stop(instance, 902));
        QVERIFY(!session::snapshot(sdk).connectedAtUnixMs);
        std::promise<ConnectionDetailsReply> result;
        auto read = sdk.runQuery(query, [&](auto reply) { result.set_value(std::move(reply)); });
        QVERIFY(std::holds_alternative<PublicError>(session::await(result).result));
    }
    void replacementBindsFailedGroupAndCannotBeReplayedAfterAnotherRefresh() {
        struct Store final : BlockedStore {
            std::optional<LocalCatalog> readCatalog() override {
                LocalCatalog data{{3, 2},
                                  {{2, "server.invalid", 80, "A"}, {3, "other.invalid", 80, "B"}},
                                  2,
                                  {},
                                  {{2, "Alpha", 123, {7}}, {3, "Bravo", 124, {8}}}};
                data.nodes[0].subscriptionId = 2;
                data.nodes[1].subscriptionId = 3;
                return data;
            }
            bool withSubscriptionSource(const LocalSubscription&,
                                        const SubscriptionSourceReceiver& receive) override {
                receive("https://fixture.invalid/old", "", "", 500);
                return true;
            }
            std::optional<ProtectedAuthentication>
            protectSubscriptionSource(std::uint64_t id, std::string_view url, std::string_view,
                                      std::string_view, std::uint32_t) override {
                if (id != 2 || url != "https://fixture.invalid/new")
                    return {};
                return ProtectedAuthentication{9};
            }
        };
        struct Reader final : RemoteSourceReader {
            std::atomic_int reads{};
            RemoteReadResult readRemote(const RemoteSource& source, std::stop_token) override {
                ++reads;
                if (source.url == "https://fixture.invalid/old")
                    return RemoteReadFailure::Unavailable;
                return std::string{"proxies:\n  - {name: Updated, type: http, server: "
                                   "server.invalid, port: 80}\n"};
            }
        };
        auto reader = std::make_shared<Reader>();
        auto store = std::make_unique<Store>();
        auto& memory = *store;
        memory.resume.set_value();
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::move(store), nullptr, nullptr, reader));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        const auto first = SubscriptionId{2};
        const auto second = SubscriptionId{3};
        PreviewImport request{QueryId{66}, id};
        request.source = SubscriptionReplacement{first, "https://fixture.invalid/new"};
        auto makePreview = [&] {
            std::promise<PreviewReply> reply;
            auto handle = sdk.runQuery(
                request, [&](PreviewReply result) { reply.set_value(std::move(result)); });
            return session::await(reply).result;
        };
        QVERIFY(std::holds_alternative<PublicError>(makePreview()));
        QCOMPARE(reader->reads.load(), 0);
        QVERIFY(
            session::submit(sdk, {id, RequestId{1},
                                  RefreshAllNodeSubscriptions{BatchId{81}, before.catalogRevision,
                                                              before.runtimeRevision}})
                .accepted());
        QTRY_VERIFY(session::result(sdk, id, 1).status == RequestStatus::failed);
        const auto candidate = std::get<ImportPreview>(makePreview());
        QVERIFY(candidate.validSubscription());
        const auto token = candidate.subscription->token;
        QVERIFY(!session::submit(sdk, {id, RequestId{2},
                                       CommitImport{token, before.catalogRevision,
                                                    before.runtimeRevision, false, false, true}})
                     .accepted());
        const auto replace = [&](std::uint64_t seq, SubscriptionId group, PreviewToken offered) {
            return session::submit(
                       sdk, {id, RequestId{seq},
                             ReplaceNodeSubscriptionSource{group, offered, before.catalogRevision,
                                                           before.runtimeRevision}})
                .accepted();
        };
        QVERIFY(replace(3, second, token));
        QTRY_VERIFY(session::result(sdk, id, 3).status == RequestStatus::failed);
        QVERIFY(replace(4, first, token));
        QTRY_VERIFY(session::result(sdk, id, 4).status == RequestStatus::failed);
        QCOMPARE(memory.writes.load(), 0);
        auto older = std::get<ImportPreview>(makePreview());
        auto fresh = std::get<ImportPreview>(makePreview());
        QVERIFY(replace(5, first, fresh.subscription->token));
        QTRY_VERIFY(session::result(sdk, id, 5).status == RequestStatus::succeeded);
        QVERIFY(!replace(6, first, older.subscription->token));
        QCOMPARE(memory.writes.load(), 1);
        const auto saved = session::snapshot(sdk);
        QCOMPARE(saved.nodeGroups[0].recoveryAction(), RecoveryAction::none);
        QCOMPARE(saved.nodeGroups[1].recoveryAction(), RecoveryAction::retry);
        QCOMPARE(saved.catalogRevision.value, 4u);
        QCOMPARE(reader->reads.load(), 5);
    }

    void batchStopKeepsPublishedSourceAndSkipsNextAfterReadOnlyRepair() {
        struct Store final : BlockedStore {
            std::optional<LocalCatalog> committed;
            CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& data) override {
                ++writes;
                committed = data;
                last = write;
                return CommitState::Committed;
            }
            std::optional<CommitReceipt> inspectCommit(std::string_view id) const override {
                if (last && last->changeId == id)
                    return CommitReceipt{*last, CommitState::Committed};
                return {};
            }
            std::optional<LocalCatalog> readCatalog() override {
                if (committed)
                    return committed;
                LocalCatalog data{{4, 2},
                                  {{2, "server.invalid", 80, "First"},
                                   {3, "other.invalid", 80, "Second"},
                                   {4, "local.invalid", 80, "Local"}},
                                  2,
                                  {},
                                  {{2, "A", 123, {7}}, {3, "B", 124, {8}}}};
                data.nodes[0].subscriptionId = 2;
                data.nodes[1].subscriptionId = 3;
                return data;
            }
            bool withSubscriptionSource(const LocalSubscription&,
                                        const SubscriptionSourceReceiver& receive) override {
                receive("https://fixture.invalid/work", "", "", 500);
                return true;
            }
        };
        struct Reader final : RemoteSourceReader {
            std::atomic_int reads{};
            RemoteReadResult readRemote(const RemoteSource&, std::stop_token) override {
                ++reads;
                return std::string{"proxies:\n  - {name: Updated, type: http, server: "
                                   "server.invalid, port: 80}\n"};
            }
        };
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        auto reader = std::make_shared<Reader>();
        auto store = std::make_unique<Store>();
        auto& memory = *store;
        std::atomic_int publications{};
        runtime.initialMembers = {2, 3, 4};
        std::atomic_bool firstPublished{};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, reader, &runtime,
                                             &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); },
            [&](CatalogPublicationStage stage) {
                if (stage == CatalogPublicationStage::beforePublish && !publications++)
                    throw std::runtime_error("publication interrupted");
            },
            {}, {}, SessionExecution::immediate, {},
            [&](SubscriptionId group, std::stop_token token) {
                std::promise<void> signal;
                std::stop_callback callback(token, [&] { signal.set_value(); });
                firstPublished = group == SubscriptionId{2};
                signal.get_future().wait_for(5s);
            });
        const auto id = session::snapshot(sdk).sdkInstanceId;
        const auto start =
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{4}, RuntimeRevision{2}};
        QVERIFY(session::submit(sdk, {id, RequestId{1}, start}).accepted());
        auto state = session::afterStart(sdk);
        QVERIFY(state.connectionEnabled);
        auto command = DesktopCommand{
            id, RequestId{2},
            RefreshAllNodeSubscriptions{BatchId{42}, state.catalogRevision, state.runtimeRevision}};
        QVERIFY(session::submit(sdk, command).accepted());
        QTRY_VERIFY(firstPublished.load());
        state = session::snapshot(sdk);
        QCOMPARE(state.catalogRevision.value, 5u);
        QVERIFY(
            !session::submit(sdk, {id, RequestId{3},
                                   RefreshNodeSubscription{SubscriptionId{3}, state.catalogRevision,
                                                           state.runtimeRevision}})
                 .accepted());
        QVERIFY(session::submit(sdk, session::stop(id, 4)).accepted());
        QTRY_VERIFY(session::result(sdk, id, 4).status == RequestStatus::succeeded);
        const auto result = session::result(sdk, id, 2);
        QCOMPARE(result.status, RequestStatus::cancelled);
        QCOMPARE(result.refreshResults.size(), 2u);
        QCOMPARE(result.refreshResults.front().refreshStatus, RefreshStatus::succeeded);
        QCOMPARE(result.refreshResults.back().refreshStatus, RefreshStatus::skipped);
        QCOMPARE(reader->reads.load(), 1);
        QCOMPARE(memory.writes.load(), 1);
        QCOMPARE(publications.load(), 2);
        QVERIFY(!session::snapshot(sdk).connectionEnabled);
    }

    void stopRechecksAnUnconfirmedRefreshOnceWithoutReapplyingThePlan() {
        struct Store final : BlockedStore {
            std::optional<LocalCatalog> readCatalog() override {
                LocalCatalog data{
                    {2, 2}, {{2, "server.invalid", 80, "A"}}, 2, {}, {{2, "Original", 123, {7}}}};
                data.nodes.front().subscriptionId = 2;
                return data;
            }
            bool withSubscriptionSource(const LocalSubscription&,
                                        const SubscriptionSourceReceiver& receive) override {
                receive("https://fixture.invalid/work", "", "", 500);
                return true;
            }
        };
        struct Reader final : RemoteSourceReader {
            std::atomic_int reads{};
            RemoteReadResult readRemote(const RemoteSource&, std::stop_token) override {
                ++reads;
                return std::string{
                    "proxies:\n"
                    "  - {name: Updated, type: http, server: server.invalid, port: 80}\n"};
            }
        };
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        auto reader = std::make_shared<Reader>();
        auto store = std::make_unique<Store>();
        auto& memory = *store;
        memory.loseReceipt = true;
        memory.resume.set_value();
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, reader, &runtime,
                                             &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto id = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(id, 1)).accepted());
        const auto state = session::afterStart(sdk);
        QVERIFY(state.connectionEnabled);
        const RefreshNodeSubscription refresh{SubscriptionId{2}, state.catalogRevision,
                                              state.runtimeRevision};
        QVERIFY(session::submit(sdk, {id, RequestId{2}, refresh}).accepted());
        QTRY_COMPARE(memory.checks.load(), 2);
        const auto checking = session::snapshot(sdk);
        QVERIFY(!checking.catalogAvailable && checking.connectionEnabled &&
                checking.proxyLeaseState == ProxyLeaseState::held);
        QVERIFY(session::submit(sdk, session::stop(id, 3)).accepted());
        QTRY_VERIFY(session::snapshot(sdk).catalogAvailable);
        const auto repaired = session::snapshot(sdk);
        QVERIFY(!repaired.connectionEnabled && !repaired.activeNodeId &&
                !repaired.runtimeGeneration && repaired.proxyLeaseState == ProxyLeaseState::none);
        QVERIFY(repaired.catalogRevision == CatalogRevision{3} &&
                repaired.nodeGroups.front().nodes.front().displayName == "Updated");
        QVERIFY(repaired.nodeGroups.front().lastRefresh &&
                repaired.nodeGroups.front().lastRefresh->refreshStatus == RefreshStatus::succeeded);
        QVERIFY(session::result(sdk, id, 2).status == RequestStatus::failed);
        QVERIFY(session::submit(sdk, session::stop(id, 4)).accepted());
        QCOMPARE(memory.checks.load(), 3);
        QCOMPARE(memory.writes.load(), 1);
        QCOMPARE(reader->reads.load(), 1);
        QCOMPARE(runtime.reloadWrites.load(), 1u);
        QVERIFY(runtime.idle());
    }

    void cancellationAfterSubscriptionCommitStartsCannotUndoTheWrite() {
        struct SubscriptionStore final : BlockedStore {
            std::optional<ProtectedAuthentication>
            protectSubscriptionSource(std::uint64_t, std::string_view, std::string_view,
                                      std::string_view, std::uint32_t) override {
                // 只保留来源保护成功的证据，绝不把原始订阅地址交给写入观察者。
                return ProtectedAuthentication{12, 34};
            }
        };
        struct Reader final : RemoteSourceReader {
            RemoteReadResult readRemote(const RemoteSource&, std::stop_token) override {
                return std::string{
                    "proxies:\n"
                    "  - {name: Alpha, type: http, server: new.invalid, port: 8080}\n"};
            }
        };
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<SubscriptionStore>();
        auto& memory = *store;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr,
                                             std::make_shared<Reader>(), &runtime, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto id = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(id, 1)).accepted());
        const auto state = session::afterStart(sdk);
        QVERIFY(state.onlineSubscriptionAvailable && state.connectionEnabled);
        const auto preview = session::read<ImportPreview>(sdk, remoteRequest(id, 1, true));
        QVERIFY(preview.validSubscription());
        const CommitImport save{preview.subscription->token,
                                state.catalogRevision,
                                state.runtimeRevision,
                                false,
                                false,
                                true};
        QVERIFY(session::submit(sdk, {id, RequestId{2}, save}).accepted());
        (void)session::await(memory.entered);
        QVERIFY(session::submit(sdk, {id, RequestId{3}, CancelRequest{RequestId{2}}}).accepted());
        QVERIFY(!session::result(sdk, id, 2).cancellable);
        memory.resume.set_value();
        QTRY_VERIFY(session::result(sdk, id, 3).status == RequestStatus::failed);
        const auto saved = session::result(sdk, id, 2);
        const auto cancelled = session::result(sdk, id, 3);
        QVERIFY(saved.status == RequestStatus::succeeded &&
                saved.eventSequence < cancelled.eventSequence);
        const auto final = session::snapshot(sdk);
        QVERIFY(final.nodeGroups.size() == 2 && final.nodeGroups.back().updatedAtUtc &&
                final.activeNodeId == state.activeNodeId &&
                final.runtimeGeneration == state.runtimeGeneration);
        QCOMPARE(memory.writes.load(), 1);
        QCOMPARE(runtime.reloadWrites.load(), 1u);
        QVERIFY(session::submit(sdk, session::stop(id, 4)).accepted());
    }

    void subscriptionPreviewOnlyReleasesAndNeverWritesTheCatalog() {
        struct Reader final : RemoteSourceReader {
            std::atomic_int reads{};
            RemoteReadResult readRemote(const RemoteSource& source, std::stop_token) override {
                ++reads;
                if (source.url != "https://fixture.invalid/feed?token=test" ||
                    source.userAgent != "Fixture/1.0")
                    return RemoteReadFailure::Unauthorized;
                return std::string{
                    "proxies:\n"
                    "  - {name: Beta, type: http, server: one.invalid, port: 8080}\n"
                    "  - {name: Alpha, type: socks5, server: two.invalid, port: 1080}\n"
                    "  - {name: Alpha2, type: http, server: three.invalid, port: 8080}\n"};
            }
        };
        auto remote = std::make_shared<Reader>();
        auto store = std::make_unique<BlockedStore>();
        auto& memory = *store;
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::move(store), nullptr, nullptr, remote));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        QVERIFY(before.subscriptionRefreshAvailable);
        const auto unknown = session::submit(
            sdk, {id, RequestId{830},
                  RefreshNodeSubscription{SubscriptionId{71}, before.catalogRevision,
                                          before.runtimeRevision}});
        QVERIFY(!unknown.accepted() && !remote->reads && !memory.writes);
        const auto first = session::read<ImportPreview>(sdk, remoteRequest(id, 1, true));
        QVERIFY(first.validSubscription() && first.subscription->name == "Work" &&
                first.subscription->nodeCount == 1);
        auto next = remoteRequest(id, 2, true);
        std::get<SubscriptionSource>(*next.source).limit = 500;
        const auto more = session::read<ImportPreview>(sdk, next);
        QVERIFY(more.validSubscription() && more.subscription->nodeCount == 2);
        const auto token = first.subscription->token;
        QVERIFY(token != more.subscription->token && !first.validRoutingProfile() &&
                !first.validDemoNodeList() &&
                session::snapshot(sdk).eventSequence == before.eventSequence);
        // 拒绝回执也占用请求标识，每种用途必须独立登记才能核对载荷校验。
        for (std::uint64_t kind = 0; kind < 3; ++kind) {
            CommitImport save{token, before.catalogRevision, before.runtimeRevision, kind == 2,
                              kind == 1};
            const auto denied = session::submit(sdk, {id, RequestId{kind + 1}, save});
            QVERIFY(!denied.accepted() && denied.error && denied.error->code == "INPUT.INVALID");
        }
        auto release = [&](PreviewToken value, std::uint64_t number, RequestStatus status) {
            QVERIFY(session::submit(sdk, {id, RequestId{number}, ReleaseImportPreview{value}})
                        .accepted());
            QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, number).status == status, 3000);
        };
        release(token, 4, RequestStatus::succeeded);
        release(token, 5, RequestStatus::failed);
        release(more.subscription->token, 6, RequestStatus::succeeded);
        std::promise<PreviewReply> lost;
        auto failed = sdk.runQuery(remoteRequest(id, 3, true), [&](PreviewReply reply) {
            lost.set_value(std::move(reply));
            throw std::runtime_error("no receiver");
        });
        const auto abandoned = std::get<ImportPreview>(session::await(lost).result);
        QVERIFY(abandoned.validSubscription());
        release(abandoned.subscription->token, 7, RequestStatus::failed);
        const auto after = session::snapshot(sdk);
        QVERIFY(memory.writes == 0 && remote->reads == 3 &&
                after.catalogRevision == before.catalogRevision &&
                after.runtimeRevision == before.runtimeRevision &&
                after.selectedNodeId == before.selectedNodeId && !after.connectionEnabled);
    }

    void remoteProfileReturnsASummaryOnlyAndSavesAfterConfirmation() {
        struct Reader final : RemoteSourceReader {
            std::atomic_int reads{};
            RemoteReadResult readRemote(const RemoteSource&, std::stop_token) override {
                switch (++reads) {
                case 1:
                    return RemoteReadFailure::Unauthorized;
                case 2:
                    return std::string{"[Proxy]\nTest=HTTP\nMATCH,PROXY"};
                case 3:
                    throw std::runtime_error("fixture private address");
                default:
                    return std::string{"MATCH,PROXY\n"};
                }
            }
        };
        auto remote = std::make_shared<Reader>();
        auto store = std::make_unique<BlockedStore>();
        auto& memory = *store;
        memory.resume.set_value();
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::move(store), nullptr, nullptr, remote));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        const auto rejected = [&](PreviewImport input, std::string_view code) {
            auto response = std::make_shared<std::promise<PreviewReply>>();
            auto handle = sdk.runQuery(std::move(input), [response](PreviewReply value) {
                response->set_value(std::move(value));
            });
            const auto reply = session::await(*response);
            const auto* error = std::get_if<PublicError>(&reply.result);
            return error && error->valid() && error->code == code && error->stage == "preview" &&
                   error->action == "reload" && !error->requestId;
        };
        auto mixed = remoteRequest(id, 1);
        mixed.remark = "other";
        QVERIFY(rejected(mixed, "INPUT.INVALID"));
        const SdkInstanceId wrong{id.value == 1 ? 2u : 1u};
        QVERIFY(rejected(remoteRequest(wrong, 2), "REQUEST.INSTANCE_CHANGED"));
        QCOMPARE(remote->reads.load(), 0);
        QVERIFY(rejected(remoteRequest(id, 3), "INPUT.INVALID"));
        QVERIFY(rejected(remoteRequest(id, 4), "INPUT.INVALID"));
        QVERIFY(rejected(remoteRequest(id, 5), "SERVICE.UNAVAILABLE"));
        const auto value = session::read<ImportPreview>(sdk, remoteRequest(id, 6));
        QVERIFY(value.validRoutingProfile() && value.routingProfile->name == "Work.conf" &&
                value.routingProfile->ruleCount == 1 && value.routingProfile->sizeBytes == 12);
        QVERIFY(memory.writes == 0 &&
                session::snapshot(sdk).routingProfiles == before.routingProfiles);
        CommitImport save{value.routingProfile->token, before.catalogRevision,
                          before.runtimeRevision};
        QVERIFY(!session::submit(sdk, {id, RequestId{1}, save}).accepted());
        save.routingProfile = true;
        QVERIFY(session::submit(sdk, {id, RequestId{2}, save}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 2).status == RequestStatus::succeeded,
                                 3000);
        const auto after = session::snapshot(sdk);
        QVERIFY(after.routingProfiles.size() == 2 &&
                after.routingProfiles.back().displayName == "Work.conf" &&
                after.defaultRoutingProfileId == 1 && after.activeRoutingProfileId == 1 &&
                after.catalogRevision.value == before.catalogRevision.value + 1 &&
                after.runtimeRevision == before.runtimeRevision &&
                after.selectedNodeId == before.selectedNodeId);
        QVERIFY(memory.writes == 1 && remote->reads == 4);
    }

    void cancellingActiveAndQueuedRemotePreviewsSuppressesBothResults_data() {
        QTest::addColumn<bool>("subscription");
        QTest::newRow("routing profile") << false;
        QTest::newRow("subscription") << true;
    }

    void cancellingActiveAndQueuedRemotePreviewsSuppressesBothResults() {
        QFETCH(bool, subscription);
        std::atomic_int deliveries{};
        auto remote = std::make_shared<BlockedRemote>();
        remote->subscription = subscription;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::make_unique<BlockedStore>(),
                                                             nullptr, nullptr, remote));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        auto receive = [&](PreviewReply) { ++deliveries; };
        auto active = sdk.runQuery(remoteRequest(id, 1, subscription), receive);
        QVERIFY(session::await(remote->entered));
        auto queued = sdk.runQuery(remoteRequest(id, 2, subscription), receive);
        // 读取期间快照仍可用。此时第二项已到目录队列，可确定性地在出队前撤销。
        QCOMPARE(session::snapshot(sdk).eventSequence, before.eventSequence);
        queued.cancel();
        active.cancel();
        session::await(remote->stopped);
        remote->resume.set_value();
        PreviewImport manual{QueryId{3}, id};
        manual.source = NewRoutingProfile{"Work", "MATCH,DIRECT"};
        QVERIFY(session::read<ImportPreview>(sdk, manual).validRoutingProfile());
        QVERIFY(remote->reads == 1 && deliveries == 0);
        QVERIFY(session::snapshot(sdk).routingProfiles == before.routingProfiles);
    }

    void shutdownWaitsForRemoteReadAndRejectsItsLateSuccess_data() {
        cancellingActiveAndQueuedRemotePreviewsSuppressesBothResults_data();
    }

    void shutdownWaitsForRemoteReadAndRejectsItsLateSuccess() {
        QFETCH(bool, subscription);
        std::promise<PreviewReply> reply;
        std::promise<void> ready;
        auto remote = std::make_shared<BlockedRemote>();
        remote->subscription = subscription;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::make_unique<BlockedStore>(),
                                                             nullptr, nullptr, remote));
        const auto id = session::snapshot(sdk).sdkInstanceId;
        auto handle = sdk.runQuery(remoteRequest(id, 1, subscription),
                                   [&](PreviewReply value) { reply.set_value(std::move(value)); });
        QVERIFY(session::await(remote->entered));
        sdk.beginDesktopShutdown([&] { ready.set_value(); });
        session::await(remote->stopped);
        auto done = ready.get_future();
        QVERIFY(done.wait_for(0s) != std::future_status::ready);
        remote->resume.set_value();
        QVERIFY(std::get<PublicError>(session::await(reply).result).code == "REQUEST.CLOSING");
        QVERIFY(done.wait_for(3s) == std::future_status::ready);
        QCOMPARE(remote->reads.load(), 1);
    }

    void profilePreviewRejectsMixedInputAndReleasesAfterCancelledDelivery() {
        PausedQueue queue;
        std::atomic_int deliveries{};
        auto store = std::make_unique<BlockedStore>();
        auto& gate = *store;
        auto files = std::make_shared<BlockedFile>();
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store), files));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        auto paused = queue.pause(sdk);
        QVERIFY(session::await(queue.entered) == id);
        PreviewImport input{QueryId{2}, id};
        input.source = NewRoutingProfile{"Work", "MATCH,PROXY"};
        auto cancelled = sdk.runQuery(input, [&](PreviewReply) { ++deliveries; });
        cancelled.cancel();
        queue.resume.set_value();
        std::promise<PreviewReply> response;
        auto fromFile = profileRequest(id, 3);
        fromFile.remark = "not a second source";
        auto unavailable = sdk.runQuery(
            fromFile, [&](PreviewReply reply) { response.set_value(std::move(reply)); });
        const auto rejected = session::await(response);
        QVERIFY(std::get<PublicError>(rejected.result).code == "INPUT.INVALID");
        QVERIFY(files->reads == 0 && deliveries == 0);

        std::promise<PreviewReply> failedDelivery;
        input.queryId = QueryId{4};
        auto failed = sdk.runQuery(input, [&](PreviewReply reply) {
            failedDelivery.set_value(std::move(reply));
            throw std::runtime_error("no receiver");
        });
        const auto reply = session::await(failedDelivery);
        const auto* value = std::get_if<ImportPreview>(&reply.result);
        QVERIFY(value && value->validRoutingProfile());
        const CommitImport commit{value->routingProfile->token, before.catalogRevision,
                                  before.runtimeRevision, false, true};
        QVERIFY(session::submit(sdk, {id, RequestId{5}, commit}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 5).status == RequestStatus::failed, 3000);
        const auto after = session::snapshot(sdk);
        QVERIFY(gate.writes == 0 && after.routingProfiles == before.routingProfiles &&
                after.catalogRevision == before.catalogRevision);
    }

    void profileFileCancellationConsumesQueuedAndActiveGrants() {
        std::atomic_int deliveries{};
        auto files = std::make_shared<BlockedFile>();
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::make_unique<BlockedStore>(), files));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        auto receive = [&](PreviewReply) { ++deliveries; };
        auto active = sdk.runQuery(profileRequest(id, 1), receive);
        const auto read = session::await(files->entered);
        QVERIFY(read.instance == id.value && read.token.value == 8 &&
                read.purpose == ImportFilePurpose::RoutingProfile);
        auto queued = sdk.runQuery(profileRequest(id, 2, 9), receive);
        queued.cancel();
        active.cancel();
        session::await(files->stopped);
        files->resume.set_value();
        // 后续手动配置预览与读取共享目录队列，返回时两项取消均已处理。
        PreviewImport manual{QueryId{3}, id};
        manual.source = NewRoutingProfile{"Work", "MATCH,DIRECT"};
        QVERIFY(session::read<ImportPreview>(sdk, manual).validRoutingProfile());
        QVERIFY(files->reads == 2 && files->profileReads == 2 && files->queuedCancelled);
        QCOMPARE(deliveries.load(), 0);
        const auto after = session::snapshot(sdk);
        QVERIFY(after.routingProfiles == before.routingProfiles &&
                after.eventSequence == before.eventSequence);
    }

    void shutdownConsumesProfileGrantBeforeDecisionDispatch() {
        PausedQueue queue;
        std::promise<PreviewReply> reply;
        std::promise<void> ready;
        auto files = std::make_shared<BlockedFile>();
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::make_unique<BlockedStore>(), files));
        auto paused = queue.pause(sdk);
        const auto id = session::await(queue.entered);
        auto handle = sdk.runQuery(profileRequest(id, 2, 9),
                                   [&](PreviewReply value) { reply.set_value(std::move(value)); });
        // 优先退出越过普通查询，退出栅栏之前的文件仍需在停止状态下核销。
        sdk.beginDesktopShutdown([&] { ready.set_value(); });
        queue.resume.set_value();
        session::await(ready);
        QVERIFY(files->profileReads == 1 && files->queuedCancelled);
        QVERIFY(std::get<PublicError>(session::await(reply).result).code == "REQUEST.CLOSING");
    }

    void measurementUsesTheMethodConfirmedAtAdmission() {
        auto store = std::make_unique<PreferenceMemory>();
        auto& gate = *store;
        gate.pause = true;
        std::atomic_int calls{}, unexpected{};
        std::promise<void> sampling, resume;
        // 固定服务声明 TCP。首批在 HTTP → ICMP 写入未确认时受理，目录排队结束后仍须测 HTTP。
        ProbeService probes{
            ProbeMethod::Tcp,
            [&](const ProbeTask& task, std::stop_token) {
                ++calls;
                const auto& id = task.identity;
                if (id.batchId == 1) {
                    if (id.method != ProbeMethod::Http || !task.target.host.empty() ||
                        task.target.port)
                        ++unexpected;
                    return LatencyResult{id, LatencyStatus::Unavailable, {}};
                }
                const auto expected = id.batchId == 2 ? ProbeMethod::Icmp : ProbeMethod::Tcp;
                if (id.method != expected || task.target.host != "server.invalid" ||
                    task.target.port != 80)
                    ++unexpected;
                if (id.batchId == 2) {
                    sampling.set_value();
                    resume.get_future().wait_for(5s);
                }
                return LatencyResult{id, LatencyStatus::Success, id.batchId == 2 ? 15u : 28u};
            },
            10s};
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, std::move(probes),
                            std::move(store));
        const auto initial = session::snapshot(sdk);
        QVERIFY(initial.measurementAvailable && initial.preferences &&
                initial.preferences->probeMethod == DesktopProbeMethod::Http);
        const auto instance = initial.sdkInstanceId;
        auto change = [&](std::uint64_t id, std::uint64_t version, DesktopProbeMethod method) {
            return session::submit(
                       sdk, {instance, RequestId{id}, UpdateDesktopPreferences{version, method}})
                .accepted();
        };
        auto measure = [&](std::uint64_t id, std::uint64_t batch) {
            return session::submit(
                       sdk, {instance, RequestId{id},
                             TestNodeLatency{{NodeId{2}}, BatchId{batch}, initial.catalogRevision}})
                .accepted();
        };
        auto done = [&](std::uint64_t id) {
            return session::result(sdk, instance, id).status == RequestStatus::succeeded;
        };
        QVERIFY(change(1, 5, DesktopProbeMethod::Icmp));
        session::await(gate.entered);
        QVERIFY(measure(2, 1));
        QVERIFY(session::snapshot(sdk).preferences == initial.preferences);
        gate.resume.set_value();
        QTRY_VERIFY_WITH_TIMEOUT(done(1) && done(2), 3000);
        const auto first = session::snapshot(sdk);
        auto expected = *initial.preferences;
        ++expected.preferenceRevision;
        expected.probeMethod = DesktopProbeMethod::Icmp;
        QVERIFY(first.preferences == expected);
        const auto& node = first.nodeGroups.front().nodes.front();
        QVERIFY(!node.latencyMilliseconds &&
                node.measurementFailure == MeasurementFailure::unavailable);
        QCOMPARE(calls.load(), 1);

        // 第二批真正执行中写入 TCP，旧样本照常交付，下一批才应用新方法。
        gate.pause = false;
        QVERIFY(measure(3, 2));
        session::await(sampling);
        QVERIFY(change(4, 6, DesktopProbeMethod::Tcp));
        QTRY_VERIFY_WITH_TIMEOUT(done(4), 3000);
        ++expected.preferenceRevision;
        expected.probeMethod = DesktopProbeMethod::Tcp;
        QVERIFY(session::snapshot(sdk).preferences == expected);
        QVERIFY(!done(3));
        resume.set_value();
        QTRY_VERIFY_WITH_TIMEOUT(done(3), 3000);
        const auto second = session::snapshot(sdk);
        QVERIFY(second.nodeGroups.front().nodes.front().latencyMilliseconds == 15);
        QVERIFY(measure(5, 3));
        QTRY_VERIFY_WITH_TIMEOUT(done(5), 3000);
        const auto last = session::snapshot(sdk);
        QVERIFY(last.nodeGroups.front().nodes.front().latencyMilliseconds == 28 &&
                last.preferences == expected && last.catalogRevision == initial.catalogRevision &&
                last.runtimeRevision == initial.runtimeRevision &&
                last.selectedNodeId == initial.selectedNodeId && !last.connectionEnabled);
        QCOMPARE(calls.load(), 3);
        QCOMPARE(unexpected.load(), 0);

        gate.mismatch = true;
        QVERIFY(change(6, 7, DesktopProbeMethod::Http));
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, instance, 6).status == RequestStatus::failed,
                                 3000);
        QVERIFY(session::snapshot(sdk).preferences == expected);
        QCOMPARE(gate.saves.load(), 3);
        QCOMPARE(calls.load(), 3);
    }

    void retentionWritesOnlyTheConfirmedPreference() {
        auto store = std::make_unique<PreferenceMemory>();
        auto& memory = *store;
        memory.current.values.vpnReminder = true;
        memory.current.values.profileUpdate = UpdateFrequency::Weekly;
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {}, std::move(store));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        QVERIFY(initial.preferences &&
                initial.preferences->logRetention == DesktopLogRetention::Days7);
        auto expected = *initial.preferences;
        std::uint64_t request = 0;
        for (auto value : {DesktopLogRetention::Hours24, DesktopLogRetention::Days7,
                           DesktopLogRetention::Days30, DesktopLogRetention::Off}) {
            DesktopCommand command{instance, RequestId{++request},
                                   UpdateDesktopPreferences{expected.preferenceRevision, value}};
            QVERIFY(session::submit(sdk, command).accepted());
            QTRY_VERIFY_WITH_TIMEOUT(
                session::result(sdk, instance, request).status == RequestStatus::succeeded, 3000);
            expected.logRetention = value;
            ++expected.preferenceRevision;
            auto snapshot = session::snapshot(sdk);
            QVERIFY(snapshot.preferences == expected &&
                    snapshot.catalogRevision == initial.catalogRevision &&
                    snapshot.runtimeRevision == initial.runtimeRevision);
            QVERIFY(memory.current.values.logRetention == static_cast<LogRetention>(value) &&
                    memory.current.values.probeMethod == ProbeMethod::Http &&
                    memory.current.values.vpnReminder &&
                    memory.current.values.profileUpdate == UpdateFrequency::Weekly);
        }
        memory.mismatch = true;
        DesktopCommand failed{
            instance, RequestId{++request},
            UpdateDesktopPreferences{expected.preferenceRevision, DesktopLogRetention::Days7}};
        QVERIFY(session::submit(sdk, failed).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(
            session::result(sdk, instance, request).status == RequestStatus::failed, 3000);
        QVERIFY(session::snapshot(sdk).preferences == expected);
        QCOMPARE(memory.saves.load(), 5);
    }

    void switchWritesPreserveAllOtherPreferencesAndSessionFacts() {
        auto store = std::make_unique<PreferenceMemory>();
        auto& memory = *store;
        auto& values = memory.current.values;
        values.vpnReminder = true;
        values.gentlePolicy = false;
        values.excludeRoute = true;
        values.subscriptionUpdate = UpdateFrequency::Weekly;
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {}, std::move(store));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        DesktopPreferences expected{5,
                                    DesktopLanguage::SimplifiedChinese,
                                    DesktopUpdateFrequency::Manual,
                                    DesktopUpdateFrequency::Weekly,
                                    DesktopUpdateFrequency::Manual,
                                    true,
                                    false,
                                    true,
                                    DesktopLogRetention::Days7,
                                    DesktopProbeMethod::Http};
        QVERIFY(initial.preferences == expected);
        std::uint64_t request = 0;
        for (const auto change : {SetPreferenceSwitch{PreferenceSwitch::VpnReminder, false},
                                  SetPreferenceSwitch{PreferenceSwitch::GentlePolicy, true},
                                  SetPreferenceSwitch{PreferenceSwitch::ExcludeRoute, false}}) {
            DesktopCommand command{instance, RequestId{++request},
                                   UpdateDesktopPreferences{expected.preferenceRevision, change}};
            QVERIFY(session::submit(sdk, command).accepted());
            QTRY_VERIFY_WITH_TIMEOUT(
                session::result(sdk, instance, request).status == RequestStatus::succeeded, 3000);
            expected.vpnReminder = false;
            expected.gentlePolicy = request >= 2;
            expected.excludeRoute = request < 3;
            ++expected.preferenceRevision;
            const auto snapshot = session::snapshot(sdk);
            QVERIFY(snapshot.preferences == expected);
            QVERIFY(snapshot.catalogRevision == initial.catalogRevision &&
                    snapshot.runtimeRevision == initial.runtimeRevision &&
                    snapshot.proxyLeaseState == initial.proxyLeaseState &&
                    snapshot.connectionState == initial.connectionState);
            QVERIFY(values.probeMethod == ProbeMethod::Http &&
                    values.logRetention == LogRetention::Days7 &&
                    values.subscriptionUpdate == UpdateFrequency::Weekly);
        }
        QCOMPARE(memory.saves.load(), 3);
    }

    void eachUpdateFrequencyChangesOnlyTheRequestedField() {
        using Frequency = DesktopUpdateFrequency;
        auto store = std::make_unique<PreferenceMemory>();
        auto& memory = *store;
        memory.current.values.subscriptionUpdate = UpdateFrequency::Hours6;
        memory.current.values.regionDatabaseUpdate = UpdateFrequency::Daily;
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {}, std::move(store));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        DesktopPreferences expected{5, DesktopLanguage::SimplifiedChinese, Frequency::Manual,
                                    Frequency::Hours6, Frequency::Daily};
        expected.logRetention = DesktopLogRetention::Days7;
        expected.probeMethod = DesktopProbeMethod::Http;
        QVERIFY(initial.preferences == expected);
        std::uint64_t request = 0;
        auto change = [&](UpdateTarget target, Frequency frequency) {
            return session::submit(
                sdk, {instance, RequestId{++request},
                      UpdateDesktopPreferences{expected.preferenceRevision,
                                               SetUpdateFrequency{target, frequency}}});
        };
        for (auto target :
             {UpdateTarget::Profiles, UpdateTarget::Subscriptions, UpdateTarget::RegionDatabase}) {
            for (auto value :
                 {Frequency::Weekly, Frequency::Daily, Frequency::Hours6, Frequency::Manual}) {
                QVERIFY(change(target, value).accepted());
                QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, instance, request).status ==
                                             RequestStatus::succeeded,
                                         3000);
                auto& field = target == UpdateTarget::Profiles ? expected.profileUpdate
                              : target == UpdateTarget::Subscriptions
                                  ? expected.subscriptionUpdate
                                  : expected.regionDatabaseUpdate;
                field = value;
                ++expected.preferenceRevision;
                const auto result = session::snapshot(sdk);
                QVERIFY(result.preferences == expected &&
                        result.catalogRevision == initial.catalogRevision &&
                        result.runtimeRevision == initial.runtimeRevision);
                QVERIFY(memory.current.values.probeMethod == ProbeMethod::Http &&
                        memory.current.values.logRetention == LogRetention::Days7);
            }
        }
        memory.mismatch = true;
        QVERIFY(change(UpdateTarget::Profiles, Frequency::Weekly).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(
            session::result(sdk, instance, request).status == RequestStatus::failed, 3000);
        QVERIFY(session::snapshot(sdk).preferences == expected);
        QCOMPARE(memory.saves.load(), 13);
    }

    void slowLanguageSaveDoesNotBlockStopOrReplayTheWrite() {
        auto store = std::make_unique<PreferenceMemory>();
        auto& gate = *store;
        gate.pause = true;
        DesktopRequests sdk([] { return true; }, session::catalog(),
                            [](const auto&) { return true; }, {}, {}, std::move(store));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        QVERIFY(initial.preferences && initial.preferences->preferenceRevision == 5 &&
                initial.preferences->language == DesktopLanguage::SimplifiedChinese);
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        QVERIFY(session::afterStart(sdk).connectionEnabled);
        DesktopCommand change{instance, RequestId{2},
                              UpdateDesktopPreferences{5, DesktopLanguage::English}};
        QVERIFY(session::submit(sdk, change).accepted());
        session::await(gate.entered);
        QVERIFY(session::submit(sdk, change).accepted());
        auto conflict = change;
        conflict.requestId = RequestId{3};
        QVERIFY(!session::submit(sdk, conflict).accepted());
        const auto pending = session::result(sdk, instance, 2);
        QVERIFY(pending.validPending() && !pending.cancellable &&
                pending.operationKind == OperationKind::updateDesktopPreferences);
        QVERIFY(session::submit(sdk, session::stop(instance, 4)).accepted());
        const auto stopped = session::snapshot(sdk);
        QVERIFY(!stopped.connectionEnabled && stopped.preferences == initial.preferences);
        gate.resume.set_value();
        QTRY_VERIFY_WITH_TIMEOUT(
            session::result(sdk, instance, 2).status == RequestStatus::succeeded, 3000);
        const auto saved = session::snapshot(sdk);
        QVERIFY(saved.preferences && saved.preferences->language == DesktopLanguage::English &&
                saved.preferences->preferenceRevision == 6 && !saved.connectionEnabled);
        QVERIFY(saved.catalogRevision == initial.catalogRevision &&
                saved.runtimeRevision == initial.runtimeRevision &&
                saved.selectedNodeId == initial.selectedNodeId && saved.pendingRequestIds.empty());
        QVERIFY(gate.current.values.probeMethod == ProbeMethod::Http &&
                gate.current.values.logRetention == LogRetention::Days7);
        QVERIFY(session::submit(sdk, change).accepted());
        change.requestId = RequestId{5};
        auto rejected = session::submit(sdk, change);
        QVERIFY(rejected.error && rejected.error->code == "STATE.CONFLICT");
        QCOMPARE(gate.saves.load(), 1);
    }

    void languageReadbackMismatchKeepsPreviousConfirmationAndAllowsNewRequest() {
        auto store = std::make_unique<PreferenceMemory>();
        auto& memory = *store;
        memory.mismatch = true;
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {}, std::move(store));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        DesktopCommand change{instance, RequestId{1},
                              UpdateDesktopPreferences{5, DesktopLanguage::Default}};
        QVERIFY(session::submit(sdk, change).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, instance, 1).status == RequestStatus::failed,
                                 3000);
        const auto failure = session::result(sdk, instance, 1);
        QVERIFY(failure.error && failure.error->retryable && failure.error->action == "retry");
        QVERIFY(session::snapshot(sdk).preferences == initial.preferences);
        memory.mismatch = false;
        change.requestId = RequestId{2};
        QVERIFY(session::submit(sdk, change).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(
            session::result(sdk, instance, 2).status == RequestStatus::succeeded, 3000);
        const auto final = session::snapshot(sdk);
        QVERIFY(final.preferences && final.preferences->preferenceRevision == 6 &&
                final.preferences->language == DesktopLanguage::Default);
        QCOMPARE(memory.saves.load(), 2);
    }

    void languageVerificationDoesNotReplayTheFailedRequest_data() {
        QTest::addColumn<bool>("external");
        QTest::newRow("lost write confirmation") << false;
        QTest::newRow("newer value from another instance") << true;
    }

    void languageVerificationDoesNotReplayTheFailedRequest() {
        QFETCH(bool, external);
        auto store = std::make_unique<PreferenceMemory>();
        auto& memory = *store;
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {}, std::move(store));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        if (external) {
            memory.current.preferenceRevision = 8;
            memory.current.values.language = Language::Default;
        } else {
            memory.loseReadback = true;
        }
        DesktopCommand change{instance, RequestId{1},
                              UpdateDesktopPreferences{5, DesktopLanguage::English}};
        QVERIFY(session::submit(sdk, change).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, instance, 1).status == RequestStatus::failed,
                                 3000);
        const auto original = session::result(sdk, instance, 1);
        QVERIFY(original.error && original.eventSequence == 1);
        QVERIFY(original.error->code == (external ? "STATE.CONFLICT" : "SERVICE.UNAVAILABLE"));
        const auto recovered = session::snapshot(sdk);
        const std::uint64_t revision = external ? 8 : 6;
        const auto language = external ? DesktopLanguage::Default : DesktopLanguage::English;
        QVERIFY(recovered.preferences && recovered.preferences->preferenceRevision == revision &&
                recovered.preferences->language == language && recovered.eventSequence == 2);
        QVERIFY(recovered.catalogRevision == initial.catalogRevision &&
                recovered.runtimeRevision == initial.runtimeRevision);
        QVERIFY(session::submit(sdk, change).accepted());
        QCOMPARE(memory.saves.load(), external ? 0 : 1);
        // 新版本仅用于下一次显式操作，重投旧请求既不重写，也不变更其失败终态。
        change.requestId = RequestId{2};
        change.payload = UpdateDesktopPreferences{revision, DesktopLanguage::SimplifiedChinese};
        QVERIFY(session::submit(sdk, change).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(
            session::result(sdk, instance, 2).status == RequestStatus::succeeded, 3000);
        const auto final = session::snapshot(sdk);
        QVERIFY(final.preferences && final.preferences->preferenceRevision == revision + 1 &&
                final.preferences->language == DesktopLanguage::SimplifiedChinese);
        QVERIFY(session::result(sdk, instance, 1).status == RequestStatus::failed);
        QCOMPARE(memory.saves.load(), external ? 1 : 2);
    }

    void shutdownCancelsOnlyLanguageWritesStillInTheQueue_data() {
        QTest::addColumn<bool>("queued");
        QTest::newRow("queued behind catalog") << true;
        QTest::newRow("already saving") << false;
    }

    void shutdownCancelsOnlyLanguageWritesStillInTheQueue() {
        QFETCH(bool, queued);
        std::promise<void> stopping, ready;
        auto catalog = std::make_unique<BlockedStore>();
        auto& catalogGate = *catalog;
        auto preferences = std::make_unique<PreferenceMemory>();
        auto& languageGate = *preferences;
        languageGate.pause = !queued;
        DesktopRequests sdk(
            [&] {
                stopping.set_value();
                return true;
            },
            std::make_unique<OfflineCatalog>(std::move(catalog)), {}, {}, {},
            std::move(preferences));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        if (queued) {
            QVERIFY(session::submit(sdk, {instance, RequestId{1},
                                          SetNodeFavorite{NodeId{2}, true, initial.catalogRevision,
                                                          initial.runtimeRevision}})
                        .accepted());
            session::await(catalogGate.entered);
        }
        QVERIFY(session::submit(sdk, {instance, RequestId{2},
                                      UpdateDesktopPreferences{5, DesktopLanguage::English}})
                    .accepted());
        if (!queued)
            session::await(languageGate.entered);
        const auto pending = session::result(sdk, instance, 2);
        QVERIFY(pending.validPending() && pending.cancellable == queued);
        auto released = ready.get_future();
        sdk.beginDesktopShutdown([&] { ready.set_value(); });
        session::await(stopping);
        QVERIFY(released.wait_for(0s) == std::future_status::timeout);
        (queued ? catalogGate.resume : languageGate.resume).set_value();
        QVERIFY(released.wait_for(3s) == std::future_status::ready);
        const auto result = session::result(sdk, instance, 2);
        QVERIFY(result.status == (queued ? RequestStatus::cancelled : RequestStatus::succeeded));
        const auto final = session::snapshot(sdk);
        QVERIFY(final.pendingRequestIds.empty() && final.preferences);
        QVERIFY(final.preferences->preferenceRevision == (queued ? 5u : 6u));
        QCOMPARE(languageGate.saves.load(), queued ? 0 : 1);
    }

    void unreadablePreferencesDoNotHideTheCatalogOrPermitAnOverwrite() {
        auto store = std::make_unique<PreferenceMemory>();
        auto& memory = *store;
        memory.readable = false;
        std::atomic_int calls{};
        ProbeService probes{ProbeMethod::Tcp, [&](const ProbeTask& task, std::stop_token) {
                                ++calls;
                                return LatencyResult{task.identity, LatencyStatus::Success, 8};
                            }};
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, std::move(probes),
                            std::move(store));
        const auto initial = session::snapshot(sdk);
        QVERIFY(initial.catalogAvailable && !initial.preferences && !initial.measurementAvailable);
        const auto receipt =
            session::submit(sdk, {initial.sdkInstanceId, RequestId{1},
                                  UpdateDesktopPreferences{5, DesktopLanguage::English}});
        QVERIFY(!receipt.accepted());
        const auto test = session::submit(
            sdk, {initial.sdkInstanceId, RequestId{2},
                  TestNodeLatency{{NodeId{2}}, BatchId{8}, initial.catalogRevision}});
        QVERIFY(!test.accepted() && test.error && test.error->code == "SERVICE.UNAVAILABLE");
        QCOMPARE(calls.load(), 0);
        QCOMPARE(memory.saves.load(), 0);
    }

    void latencyRejectsUnknownTargetsAndDoesNotStartAConnection() {
        int calls = 0;
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {},
                            {ProbeMethod::Http, [&](const ProbeTask& task, std::stop_token) {
                                 ++calls;
                                 return LatencyResult{
                                     task.identity, LatencyStatus::Unavailable, {}};
                             }});
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        DesktopCommand probe{instance, RequestId{400},
                             TestNodeLatency{{NodeId{3}}, BatchId{9}, CatalogRevision{2}}};
        QVERIFY(!session::submit(sdk, probe).accepted());
        probe.requestId = RequestId{401};
        auto& test = std::get<TestNodeLatency>(probe.payload);
        test.nodeIds = {NodeId{2}, NodeId{2}};
        QVERIFY(!session::submit(sdk, probe).accepted());
        probe.requestId = RequestId{402};
        test.nodeIds.pop_back();
        test.catalogRevision = CatalogRevision{1};
        QVERIFY(!session::submit(sdk, probe).accepted());
        QCOMPARE(calls, 0);
        probe.requestId = RequestId{403};
        test.catalogRevision = CatalogRevision{2};
        QVERIFY(session::submit(sdk, probe).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(
            session::result(sdk, instance, 403).status == RequestStatus::succeeded, 3000);
        const auto final = session::snapshot(sdk);
        QVERIFY(!final.connectionEnabled &&
                final.nodeGroups.front().nodes.front().measurementFailure ==
                    MeasurementFailure::unavailable);
        QVERIFY(session::submit(sdk, probe).accepted());
        QCOMPARE(calls, 1);
    }

    void priorityStopCannotTurnQueuedOnlineSelectionIntoOfflineSelection() {
        PausedQueue queue;
        std::promise<CommandReceipt> selectReply, stopReply;
        DesktopRequests sdk([] { return true; }, session::catalog(),
                            [](const auto&) { return true; });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        const auto state = session::afterStart(sdk);
        QVERIFY(state.connectionEnabled);
        auto pause = queue.pause(sdk);
        const auto pausedInstance = session::await(queue.entered);
        const SelectNode select{NodeId{2}, state.catalogRevision, state.runtimeRevision};
        sdk.submitCommand({pausedInstance, RequestId{2}, select},
                          [&](CommandReceipt reply) { selectReply.set_value(std::move(reply)); });
        sdk.submitCommand(session::stop(instance, 3),
                          [&](CommandReceipt reply) { stopReply.set_value(std::move(reply)); });
        queue.resume.set_value();
        QVERIFY(session::await(stopReply).accepted());
        const auto earlier = session::await(selectReply);
        QVERIFY(!earlier.accepted() && earlier.error &&
                earlier.error->code ==
                    stableCode(nuclearboat::foundation::ErrorCode::StaleRuntime));
        const auto stopped = session::snapshot(sdk);
        QVERIFY(!stopped.connectionEnabled && stopped.selectedNodeId == state.selectedNodeId &&
                stopped.runtimeRevision == state.runtimeRevision);
        QVERIFY(session::submit(sdk, {instance, RequestId{4}, select}).accepted());
    }

    void rejectedStopCannotSupersedeAnOlderStartAndFailedExecutorSettles() {
        PausedQueue queue;
        std::atomic_int starts{}, stops{};
        std::promise<CommandReceipt> startReply, stopReply;
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [&](const auto&) {
                ++starts;
                return false;
            });
        auto barrier = queue.pause(sdk);
        const auto instance = session::await(queue.entered);
        sdk.submitCommand(session::start(instance, 1),
                          [&](CommandReceipt reply) { startReply.set_value(std::move(reply)); });
        sdk.submitCommand(session::stop(SdkInstanceId{instance.value + 1}, 2),
                          [&](CommandReceipt reply) { stopReply.set_value(std::move(reply)); });
        queue.resume.set_value();
        QVERIFY(!session::await(stopReply).accepted());
        QVERIFY(session::await(startReply).accepted());
        const auto state = session::afterStart(sdk);
        QCOMPARE(starts.load(), 1);
        QCOMPARE(stops.load(), 0);
        QVERIFY(state.pendingRequestIds.empty() && state.eventSequence == 1);
        QVERIFY(!state.connectionEnabled && !state.activeNodeId &&
                state.connectionState == ConnectionState::off);
        const auto failure = session::result(sdk, instance, 1);
        QVERIFY(failure.status == RequestStatus::failed && failure.error &&
                failure.error->code == "SERVICE.UNAVAILABLE");
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        QCOMPARE(starts.load(), 1);
    }

    void currentExitBeforeWorkerReceiptRejectsLateSuccess() {
        std::promise<void> started, resume;
        std::atomic_uint stops{};
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [&](const SessionStartRequest&) {
                started.set_value();
                resume.get_future().wait_for(4s);
                return SessionStartReceipt::verified(45);
            },
            {}, {}, {}, SessionExecution::worker);
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        (void)session::submit(sdk, session::start(instance, 91));
        QVERIFY(started.get_future().wait_for(2s) == std::future_status::ready);
        sdk.reportSessionExit(RuntimeGeneration{45}, SessionExit::core);
        sdk.reportSessionExit(RuntimeGeneration{42}, SessionExit::guard);
        QVERIFY(!session::snapshot(sdk).connectionEnabled);
        resume.set_value();
        QTRY_VERIFY(session::result(sdk, instance, 91).status != RequestStatus::pending);
        QVERIFY(session::result(sdk, instance, 91).status == RequestStatus::failed);
        QVERIFY(stops == 1 && !session::snapshot(sdk).runtimeGeneration);
    }

    void workerCannotOutliveStopOrShutdown_data() {
        QTest::addColumn<bool>("closing");
        QTest::newRow("stop") << false;
        QTest::newRow("close") << true;
    }

    void workerCannotOutliveStopOrShutdown() {
        QFETCH(bool, closing);
        std::promise<void> started, cancelled, resume, ready;
        std::atomic_uint stops{};
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [&](const SessionStartRequest& request) {
                std::stop_callback interrupt(request.stop, [&] { cancelled.set_value(); });
                started.set_value();
                resume.get_future().wait_for(4s);
                return true;
            },
            {}, {}, {}, SessionExecution::worker);
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        (void)session::submit(sdk, session::start(instance, 91));
        QVERIFY(started.get_future().wait_for(2s) == std::future_status::ready);
        auto done = ready.get_future();
        if (closing)
            sdk.beginDesktopShutdown([&] { ready.set_value(); });
        else
            (void)session::submit(sdk, session::stop(instance, 92));
        QVERIFY(cancelled.get_future().wait_for(2s) == std::future_status::ready);
        QVERIFY(!stops && !session::snapshot(sdk).activeNodeId);
        QVERIFY(done.wait_for(0ms) == std::future_status::timeout);
        resume.set_value();
        if (closing)
            QVERIFY(done.wait_for(2s) == std::future_status::ready);
        else
            QTRY_VERIFY(session::result(sdk, instance, 92).status == RequestStatus::succeeded);
        QVERIFY(session::result(sdk, instance, 91).status == RequestStatus::cancelled);
        QVERIFY(stops == 1 && !session::snapshot(sdk).runtimeGeneration);
    }

    void priorityStopDuringReceiptCancelsAcceptedStartBeforeExecution() {
        std::atomic_int starts{}, stops{};
        std::promise<CommandReceipt> stopped;
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [&](const auto&) {
                ++starts;
                return true;
            });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        sdk.submitCommand(session::start(instance, 1), [&](CommandReceipt reply) {
            if (!reply.accepted()) {
                stopped.set_value(std::move(reply));
                return;
            }
            sdk.submitCommand(session::stop(instance, 2),
                              [&](CommandReceipt value) { stopped.set_value(std::move(value)); });
        });
        QVERIFY(session::await(stopped).accepted());
        const auto state = session::afterStart(sdk);
        QVERIFY(state.pendingRequestIds.empty() && state.eventSequence == 2);
        QVERIFY(session::result(sdk, instance, 1).status == RequestStatus::cancelled);
        QVERIFY(session::result(sdk, instance, 2).status == RequestStatus::succeeded);
        QCOMPARE(starts.load(), 0);
        QCOMPARE(stops.load(), 1);
    }

    void exportCancellationWaitsForActiveAndQueuedAuthorizationsToSettle() {
        auto writer = std::make_shared<BlockedExport>();
        auto catalog =
            std::make_unique<OfflineCatalog>(std::make_unique<BlockedStore>(), nullptr, writer);
        DesktopRequests sdk([] { return true; }, std::move(catalog));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        DesktopCommand active{id, RequestId{1},
                              ExportNodeList{ExportToken{7}, before.catalogRevision}};
        QVERIFY(session::submit(sdk, active).accepted());
        const auto target = session::await(writer->entered);
        QVERIFY(target.token.value == 7 && target.instance == id.value);
        QVERIFY(session::submit(sdk, active).accepted());
        const auto working = session::result(sdk, id, 1);
        QVERIFY(working.validPending() && working.cancellable &&
                working.operationKind == OperationKind::exportNodeList && !working.nodeListExport);
        const ExportNodeList next{ExportToken{8}, before.catalogRevision};
        QVERIFY(session::submit(sdk, {id, RequestId{2}, next}).accepted());
        QVERIFY(session::submit(sdk, {id, RequestId{3}, CancelRequest{RequestId{2}}}).accepted());
        QVERIFY(session::submit(sdk, {id, RequestId{4}, CancelRequest{RequestId{1}}}).accepted());
        session::await(writer->interrupted);
        QCOMPARE(writer->calls.load(), 1);
        QVERIFY(!session::result(sdk, id, 1).cancellable);
        QVERIFY(!session::result(sdk, id, 2).cancellable);
        QCOMPARE(session::snapshot(sdk).pendingRequestIds.size(), 4u);
        writer->resume.set_value();
        QTRY_VERIFY_WITH_TIMEOUT(session::snapshot(sdk).pendingRequestIds.empty(), 3000);
        QCOMPARE(writer->calls.load(), 2);
        for (auto request : {1, 2, 3, 4}) {
            const auto final = session::result(sdk, id, request);
            QVERIFY(final.validTerminal() && !final.nodeListExport);
            QCOMPARE(final.status,
                     request <= 2 ? RequestStatus::cancelled : RequestStatus::succeeded);
        }
        const auto after = session::snapshot(sdk);
        QVERIFY(after.eventSequence == before.eventSequence + 4 &&
                after.catalogRevision == before.catalogRevision && after.catalogAvailable);
    }

    void shutdownWaitsForTheReplacementReceiptAndHonorsCommittedOutput() {
        for (const bool replaced : {false, true}) {
            std::promise<void> ready;
            auto writer = std::make_shared<BlockedExport>();
            writer->replaced = replaced;
            auto catalog =
                std::make_unique<OfflineCatalog>(std::make_unique<BlockedStore>(), nullptr, writer);
            DesktopRequests sdk([] { return true; }, std::move(catalog));
            const auto before = session::snapshot(sdk);
            const auto id = before.sdkInstanceId;
            QVERIFY(session::submit(sdk, {id, RequestId{1},
                                          ExportNodeList{ExportToken{7}, before.catalogRevision}})
                        .accepted());
            (void)session::await(writer->entered);
            if (replaced)
                QVERIFY(session::submit(sdk, {id, RequestId{2}, CancelRequest{RequestId{1}}})
                            .accepted());
            auto done = ready.get_future();
            sdk.beginDesktopShutdown([&] { ready.set_value(); });
            session::await(writer->interrupted);
            QVERIFY(done.wait_for(0s) != std::future_status::ready);
            QVERIFY(session::result(sdk, id, 1).validPending());
            writer->resume.set_value();
            QVERIFY(done.wait_for(3s) == std::future_status::ready);
            const auto final = session::result(sdk, id, 1);
            QVERIFY(final.validTerminal());
            if (replaced) {
                QVERIFY(final.status == RequestStatus::succeeded && final.nodeListExport &&
                        final.nodeListExport->count == 1 && final.nodeListExport->bytes == 57);
                const auto cancellation = session::result(sdk, id, 2);
                QVERIFY(cancellation.status == RequestStatus::failed && cancellation.error &&
                        cancellation.error->code == "STATE.CONFLICT");
            } else {
                QVERIFY(final.status == RequestStatus::cancelled && !final.nodeListExport);
            }
            QCOMPARE(writer->calls.load(), 1);
            const auto after = session::snapshot(sdk);
            QVERIFY(after.pendingRequestIds.empty() && after.catalogAvailable &&
                    after.catalogRevision == before.catalogRevision &&
                    after.selectedNodeId == before.selectedNodeId);
        }
    }

    void demoReceptionNeedsNoFileReaderAndOnlyChangesTheIsolatedGroup() {
        PausedQueue queue;
        std::atomic_int delivered{};
        auto store = std::make_unique<BlockedStore>();
        auto& gate = *store;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        PreviewImport query{QueryId{7}, id};
        query.source = DemoListSample{};
        auto blocked = queue.pause(sdk);
        QVERIFY(session::await(queue.entered) == id);
        auto cancelled = sdk.runQuery(query, [&](PreviewReply) { ++delivered; });
        cancelled.cancel();
        queue.resume.set_value();
        auto preview = [&](std::uint64_t number, NodeListConflictPolicy policy) {
            query.queryId = QueryId{number};
            query.source = DemoListSample{policy};
            return session::read<ImportPreview>(sdk, query);
        };
        const auto first = preview(2, NodeListConflictPolicy::skip);
        QVERIFY(first.validDemoNodeList() && first.demoList->added == 2);
        QCOMPARE(delivered.load(), 0);
        CommitImport commit{first.demoList->token, before.catalogRevision, before.runtimeRevision};
        auto refused = session::submit(sdk, {id, RequestId{1}, commit});
        QVERIFY(!refused.accepted() && refused.error && refused.error->code == "INPUT.INVALID");
        commit.demoList = true;
        QVERIFY(session::submit(sdk, {id, RequestId{2}, commit}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 2).status == RequestStatus::succeeded,
                                 3000);
        const auto again = preview(3, NodeListConflictPolicy::skip);
        QVERIFY(again.validDemoNodeList() && again.demoList->skipped == 2);
        const auto replace = preview(4, NodeListConflictPolicy::overwriteProtocol);
        QVERIFY(replace.validDemoNodeList() && replace.demoList->overwritten == 2);
        const auto rename = preview(5, NodeListConflictPolicy::autoRename);
        QVERIFY(rename.validDemoNodeList() && rename.demoList->renamed == 2);
        commit.token = rename.demoList->token;
        QVERIFY(session::submit(sdk, {id, RequestId{3}, commit}).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 3).status == RequestStatus::succeeded,
                                 3000);
        const auto after = session::snapshot(sdk);
        QVERIFY(after.eventSequence == before.eventSequence + 2 &&
                after.catalogRevision == before.catalogRevision &&
                after.runtimeRevision == before.runtimeRevision &&
                after.selectedNodeId == before.selectedNodeId && !after.activeNodeId &&
                after.nodeGroups.size() == 1 && after.nodeGroups.front().nodes.size() == 1 &&
                after.nodeGroups.front().nodes.front().displayName == "A");
        QCOMPARE(gate.writes.load(), 0);
    }

    void demoImportsUseIsolatedPoliciesAndOneShotConfirmation() {
        struct Reader final : LocalFileReader {
            SourceContent readFile(AuthorizedFileRead, std::stop_token) override {
                return std::string{
                    R"([{"name":"A","protocol":"HTTP"},{"name":"A","protocol":"VLESS"}])"};
            }
        };
        auto store = std::make_unique<BlockedStore>();
        auto& gate = *store;
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::move(store), std::make_shared<Reader>()));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        auto preview = [&](std::uint64_t number, NodeListConflictPolicy policy) {
            auto input = fileRequest(id, number, number);
            std::get<NodeListFile>(*input.source).conflictPolicy = policy;
            return session::read<ImportPreview>(sdk, input);
        };
        const auto skip = preview(1, NodeListConflictPolicy::skip);
        const auto replace = preview(2, NodeListConflictPolicy::overwriteProtocol);
        const auto rename = preview(3, NodeListConflictPolicy::autoRename);
        QVERIFY(skip.validDemoNodeList() && skip.demoList->added == 1 &&
                skip.demoList->skipped == 1);
        QVERIFY(replace.validDemoNodeList() && replace.demoList->added == 1 &&
                replace.demoList->overwritten == 1);
        QVERIFY(rename.validDemoNodeList() && rename.demoList->added == 2 &&
                rename.demoList->renamed == 1);
        auto commit = [&](std::uint64_t request, const ImportPreview& demo) {
            return session::submit(sdk, {id, RequestId{request},
                                         CommitImport{demo.demoList->token, before.catalogRevision,
                                                      before.runtimeRevision, true}});
        };
        auto state = [&](std::uint64_t request) {
            return session::result(sdk, id, request).status;
        };
        QVERIFY(session::submit(sdk, {id, RequestId{1}, ReleaseImportPreview{skip.demoList->token}})
                    .accepted());
        QTRY_VERIFY_WITH_TIMEOUT(state(1) == RequestStatus::succeeded, 3000);
        QVERIFY(commit(2, skip).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(state(2) == RequestStatus::failed, 3000);
        QVERIFY(commit(3, replace).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(state(3) == RequestStatus::succeeded, 3000);
        QVERIFY(commit(3, replace).accepted());
        QVERIFY(commit(4, replace).accepted());
        QVERIFY(commit(5, rename).accepted());
        QTRY_VERIFY_WITH_TIMEOUT(
            state(4) == RequestStatus::failed && state(5) == RequestStatus::failed, 3000);
        const auto current = preview(4, NodeListConflictPolicy::skip);
        QVERIFY(current.validDemoNodeList() && current.demoList->skipped == 2);
        const auto after = session::snapshot(sdk);
        QCOMPARE(after.eventSequence, before.eventSequence + 5);
        QVERIFY(after.catalogRevision == before.catalogRevision &&
                after.runtimeRevision == before.runtimeRevision &&
                after.selectedNodeId == before.selectedNodeId && !after.activeNodeId &&
                after.pendingRequestIds.empty() && after.nodeGroups.size() == 1 &&
                after.nodeGroups.front().nodes.size() == 1 &&
                after.nodeGroups.front().nodes.front().protocolSummary == "HTTP");
        QCOMPARE(gate.writes.load(), 0);
    }

    void cancellingQueuedDemoCommitReleasesBeforeTheNextRequest() {
        struct Reader final : LocalFileReader {
            std::promise<void> entered;
            std::promise<void> resume;
            SourceContent readFile(AuthorizedFileRead request, std::stop_token) override {
                if (request.token.value == 9) {
                    entered.set_value();
                    resume.get_future().wait_for(5s);
                }
                return std::string{R"([{"name":"A","protocol":"HTTP"}])"};
            }
        };
        auto files = std::make_shared<Reader>();
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::make_unique<BlockedStore>(), files));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        auto value = session::read<ImportPreview>(sdk, fileRequest(id, 1));
        QVERIFY(value.validDemoNodeList());
        auto barrier = sdk.runQuery(fileRequest(id, 2, 9), [](PreviewReply) {});
        session::await(files->entered);
        const CommitImport commit{value.demoList->token, before.catalogRevision,
                                  before.runtimeRevision, true};
        QVERIFY(session::submit(sdk, {id, RequestId{1}, commit}).accepted());
        QVERIFY(session::result(sdk, id, 1).cancellable);
        QVERIFY(session::submit(sdk, {id, RequestId{2}, CancelRequest{RequestId{1}}}).accepted());
        QVERIFY(session::submit(sdk, {id, RequestId{3}, commit}).accepted());
        barrier.cancel();
        files->resume.set_value();
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 3).status == RequestStatus::failed, 3000);
        QVERIFY(session::result(sdk, id, 1).status == RequestStatus::cancelled);
        QVERIFY(session::result(sdk, id, 2).status == RequestStatus::succeeded);
        auto original = session::read<ImportPreview>(sdk, fileRequest(id, 3, 10));
        QVERIFY(original.validDemoNodeList() && original.demoList->added == 1);
    }

    void failedPreviewDeliveryDiscardsTheDemoTokenBeforeQueuedCommit() {
        std::promise<PreviewToken> issued;
        auto files = std::make_shared<BlockedFile>();
        files->resume.set_value();
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::make_unique<BlockedStore>(), files));
        const auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        auto handle = sdk.runQuery(fileRequest(id, 1), [&](PreviewReply reply) {
            issued.set_value(std::get<ImportPreview>(reply.result).demoList.value().token);
            throw std::runtime_error("receiver unavailable");
        });
        const auto token = session::await(issued);
        QVERIFY(session::submit(sdk, {id, RequestId{2},
                                      CommitImport{token, before.catalogRevision,
                                                   before.runtimeRevision, true}})
                    .accepted());
        QTRY_VERIFY_WITH_TIMEOUT(session::result(sdk, id, 2).status == RequestStatus::failed, 3000);
        const auto failure = session::result(sdk, id, 2);
        QVERIFY(failure.error && failure.error->code == "CATALOG.STALE");
    }

    void filePreviewIsSingleUseAndCannotCommitRealNodesOrChangeSelection() {
        std::promise<PreviewReply> first;
        std::promise<PreviewReply> second;
        auto files = std::make_shared<BlockedFile>();
        auto store = std::make_unique<BlockedStore>();
        auto& gate = *store;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store), files));
        auto before = session::snapshot(sdk);
        const auto id = before.sdkInstanceId;
        const auto reject = [&](PreviewImport query) {
            auto promise = std::make_shared<std::promise<PreviewReply>>();
            auto waiting = sdk.runQuery(std::move(query), [promise](PreviewReply result) {
                promise->set_value(std::move(result));
            });
            return std::get<PublicError>(session::await(*promise).result).code;
        };
        auto request = fileRequest(id, 1);
        request.remark = "mixed";
        QVERIFY(reject(request) == "INPUT.INVALID");
        request = fileRequest(id, 2);
        std::get<NodeListFile>(*request.source).conflictPolicy =
            static_cast<NodeListConflictPolicy>(99);
        QVERIFY(reject(request) == "INPUT.INVALID");
        const auto wrong = SdkInstanceId{id.value == 1 ? 2u : 1u};
        QVERIFY(reject(fileRequest(wrong, 5)) == "REQUEST.INSTANCE_CHANGED");
        QCOMPARE(files->reads.load(), 0);
        auto handle = sdk.runQuery(
            fileRequest(id, 3), [&](PreviewReply result) { first.set_value(std::move(result)); });
        const auto grant = session::await(files->entered);
        QVERIFY(grant.instance == id.value && grant.token.value == 8 &&
                grant.purpose == ImportFilePurpose::NodeList);
        auto repeated = sdk.runQuery(
            fileRequest(id, 4), [&](PreviewReply result) { second.set_value(std::move(result)); });
        // 同一授权二次请求排队时，决策线程仍可读快照。
        QVERIFY(session::snapshot(sdk).eventSequence == before.eventSequence);
        QCOMPARE(files->reads.load(), 1);
        files->resume.set_value();
        const auto reply = session::await(first);
        QVERIFY(reply.queryId == QueryId{3} && reply.sdkInstanceId == id);
        const auto demo = std::get<ImportPreview>(reply.result);
        QVERIFY(demo.validDemoNodeList() && demo.demoNodeCount == 1);
        const auto failure = std::get<PublicError>(session::await(second).result);
        QVERIFY(failure.valid() && !failure.requestId && failure.code == "INPUT.INVALID" &&
                failure.stage == "preview" && failure.action == "reload");
        const auto rejected = session::submit(
            sdk,
            {id, RequestId{1},
             CommitImport{demo.demoList->token, before.catalogRevision, before.runtimeRevision}});
        QVERIFY(!rejected.accepted() && rejected.error && rejected.error->code == "INPUT.INVALID");
        const auto after = session::snapshot(sdk);
        QVERIFY(after.eventSequence == before.eventSequence &&
                after.catalogRevision == before.catalogRevision &&
                after.runtimeRevision == before.runtimeRevision &&
                after.selectedNodeId == before.selectedNodeId && after.pendingRequestIds.empty() &&
                after.recentRequestResults.empty());
        QCOMPARE(gate.writes.load(), 0);
    }

    void cancelledFilePreviewsConsumeTheGrantsAndSuppressLateResults() {
        std::atomic_int delivered{};
        auto files = std::make_shared<BlockedFile>();
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::make_unique<BlockedStore>(), files));
        const auto id = session::snapshot(sdk).sdkInstanceId;
        auto receive = [&](PreviewReply) { ++delivered; };
        auto active = sdk.runQuery(fileRequest(id, 1), receive);
        (void)session::await(files->entered);
        auto queued = sdk.runQuery(fileRequest(id, 2, 9), receive);
        queued.cancel();
        active.cancel();
        active.cancel();
        session::await(files->stopped);
        files->resume.set_value();
        // 同一工作线程上的手动预览提供栅栏，不靠延时判断回调是否到达。
        const auto manual = session::read<ImportPreview>(
            sdk, PreviewImport{QueryId{3}, id, "other.invalid", 80, "A"});
        QVERIFY(manual.token.valid() && manual.name == "A" && !manual.demoNodeCount);
        QCOMPARE(files->reads.load(), 2);
        QVERIFY(files->queuedCancelled.load());
        QCOMPARE(delivered.load(), 0);
    }

    void shutdownInterruptsFileReadBeforeApprovingExit_data() {
        QTest::addColumn<bool>("profile");
        QTest::newRow("node list") << false;
        QTest::newRow("routing profile") << true;
    }

    void shutdownInterruptsFileReadBeforeApprovingExit() {
        QFETCH(bool, profile);
        std::promise<PreviewReply> reply;
        std::promise<void> ready;
        auto files = std::make_shared<BlockedFile>();
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::make_unique<BlockedStore>(), files));
        const auto id = session::snapshot(sdk).sdkInstanceId;
        auto handle = sdk.runQuery(profile ? profileRequest(id, 1) : fileRequest(id, 1),
                                   [&](PreviewReply value) { reply.set_value(std::move(value)); });
        const auto request = session::await(files->entered);
        QCOMPARE(request.purpose,
                 profile ? ImportFilePurpose::RoutingProfile : ImportFilePurpose::NodeList);
        sdk.beginDesktopShutdown([&] { ready.set_value(); });
        session::await(files->stopped);
        auto done = ready.get_future();
        QVERIFY(done.wait_for(0s) != std::future_status::ready);
        files->resume.set_value();
        QVERIFY(std::get<PublicError>(session::await(reply).result).code == "REQUEST.CLOSING");
        QVERIFY(done.wait_for(3s) == std::future_status::ready);
    }

    void unavailablePayloadCannotReachTheOfflineCatalog() {
        std::promise<SnapshotReply> initial;
        std::promise<CommandReceipt> refused;
        std::promise<PreviewReply> preview;
        std::promise<SnapshotReply> final;
        auto store = std::make_unique<BlockedStore>();
        auto& gate = *store;
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(store)));
        auto first = sdk.runQuery(GetDesktopSnapshot{QueryId{1}}, [&](SnapshotReply value) {
            initial.set_value(std::move(value));
        });
        auto bind = initial.get_future();
        QVERIFY(bind.wait_for(2s) == std::future_status::ready);
        const auto snapshot = std::get<DesktopSnapshot>(bind.get().result);
        const auto instance = snapshot.sdkInstanceId;
        sdk.submitCommand({instance, RequestId{4},
                           RefreshAllNodeSubscriptions{BatchId{2}, snapshot.catalogRevision,
                                                       snapshot.runtimeRevision}},
                          [&](CommandReceipt value) { refused.set_value(std::move(value)); });
        PreviewImport request{QueryId{3}, instance};
        request.source = NodeListFile{ReadToken{8}};
        auto waiting =
            sdk.runQuery(request, [&](PreviewReply value) { preview.set_value(std::move(value)); });
        auto last = sdk.runQuery(GetDesktopSnapshot{QueryId{4}},
                                 [&](SnapshotReply value) { final.set_value(std::move(value)); });
        auto end = final.get_future();
        QVERIFY(end.wait_for(2s) == std::future_status::ready);
        auto reply = refused.get_future();
        auto candidate = preview.get_future();
        QVERIFY(reply.wait_for(2s) == std::future_status::ready);
        QVERIFY(candidate.wait_for(2s) == std::future_status::ready);
        const auto receipt = reply.get();
        QVERIFY(!receipt.accepted() && receipt.error &&
                receipt.error->code == "FEATURE.UNSUPPORTED");
        QVERIFY(std::get<PublicError>(candidate.get().result).code == "FEATURE.UNSUPPORTED");
        const auto after = std::get<DesktopSnapshot>(end.get().result);
        QVERIFY(after.pendingRequestIds.empty() && after.recentRequestResults.empty());
        QCOMPARE(after.eventSequence, snapshot.eventSequence);
        QCOMPARE(gate.writes.load(), 0);
    }

    void storagePressureReservesCancellationAndDoesNotConsumeRejectedId() {
        std::promise<SnapshotReply> initial;
        std::promise<CommandReceipt> overflow;
        std::promise<SnapshotReply> afterCancel;
        std::promise<CommandReceipt> retried;
        std::promise<void> closing;
        std::promise<void> ready;
        std::atomic_int accepted{};
        auto store = std::make_unique<BlockedStore>();
        auto& gate = *store;
        DesktopRequests sdk(
            [&] {
                closing.set_value();
                return true;
            },
            std::make_unique<OfflineCatalog>(std::move(store)));
        auto first = sdk.runQuery(GetDesktopSnapshot{QueryId{1}}, [&](SnapshotReply reply) {
            initial.set_value(std::move(reply));
        });
        auto state = initial.get_future();
        QVERIFY(state.wait_for(3s) == std::future_status::ready);
        const auto original = std::get<DesktopSnapshot>(state.get().result);
        const auto instance = original.sdkInstanceId;
        const SetNodeFavorite add{NodeId{2}, true, original.catalogRevision,
                                  original.runtimeRevision};
        const auto receive = [&](CommandReceipt receipt) {
            if (receipt.accepted()) {
                ++accepted;
            }
        };
        sdk.submitCommand({instance, RequestId{1}, add}, receive);
        QVERIFY(gate.entered.get_future().wait_for(3s) == std::future_status::ready);
        for (std::uint64_t id = 2; id <= 64; ++id) {
            sdk.submitCommand({instance, RequestId{id}, add}, receive);
        }
        const DesktopCommand extra{instance, RequestId{65}, add};
        sdk.submitCommand(extra, [&](CommandReceipt receipt) { overflow.set_value(receipt); });
        auto refused = overflow.get_future();
        QVERIFY(refused.wait_for(2s) == std::future_status::ready);
        const auto busy = refused.get();
        QVERIFY(busy.error && busy.error->code == "REQUEST.BUSY" && busy.error->retryable);
        QVERIFY(busy.error->valid() && busy.error->action == "retry" &&
                busy.error->stage == "queue" && busy.error->requestId == extra.requestId);
        sdk.submitCommand({instance, RequestId{66}, CancelRequest{RequestId{64}}}, receive);
        auto barrier = sdk.runQuery(GetDesktopSnapshot{QueryId{2}}, [&](SnapshotReply reply) {
            afterCancel.set_value(std::move(reply));
        });
        auto current = afterCancel.get_future();
        QVERIFY(current.wait_for(2s) == std::future_status::ready);
        QCOMPARE(std::get<DesktopSnapshot>(current.get().result).pendingRequestIds.size(), 63u);
        QCOMPARE(accepted.load(), 65);
        sdk.submitCommand(extra, [&](CommandReceipt receipt) { retried.set_value(receipt); });
        auto retry = retried.get_future();
        QVERIFY(retry.wait_for(2s) == std::future_status::ready && retry.get().accepted());
        sdk.beginDesktopShutdown([&] { ready.set_value(); });
        QVERIFY(closing.get_future().wait_for(2s) == std::future_status::ready);
        gate.resume.set_value();
        QVERIFY(ready.get_future().wait_for(3s) == std::future_status::ready);
        QCOMPARE(gate.writes.load(), 1);
    }

    void boundedPreflightsDrainWithoutWritesOnShutdown() {
        struct Store final : LocalCatalogStore {
            std::optional<LocalCatalog> readCatalog() override {
                return LocalCatalog{
                    {3, 2}, {{2, "a.invalid", 80, "A"}, {3, "b.invalid", 80, "B"}}, 2};
            }
            CommitState saveCatalog(const CatalogWrite&, const LocalCatalog&) override {
                return CommitState::NotCommitted;
            }
            std::optional<CommitReceipt> inspectCommit(std::string_view) const override {
                return {};
            }
        };
        struct Port final : OnlineSelectionPort {
            std::atomic_uint waiting{}, writes{};
            OnlineRouteFacts inspectSelection(std::stop_token) override {
                return {1, 2, true, true};
            }
            bool preflightSelection(const OnlineSelection&, std::stop_token stop) override {
                std::promise<void> interrupted;
                std::stop_callback signal(stop, [&] { interrupted.set_value(); });
                ++waiting;
                interrupted.get_future().wait_for(4s);
                --waiting;
                return true;
            }
            bool writeSelection(const OnlineSelection&, std::stop_token) override {
                ++writes;
                return false;
            }
        } port;
        auto catalog = std::make_unique<OfflineCatalog>(std::make_unique<Store>(), nullptr, nullptr,
                                                        nullptr, &port);
        std::promise<void> drained;
        DesktopRequests sdk([] { return true; }, std::move(catalog),
                            [](const auto&) { return true; });
        const auto state = session::snapshot(sdk);
        QVERIFY(state.catalogAvailable);
        const auto instance = state.sdkInstanceId;
        DesktopCommand start{
            instance, RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, state.catalogRevision, state.runtimeRevision}};
        QVERIFY(session::submit(sdk, start).accepted());
        QVERIFY(session::afterStart(sdk).connectionEnabled);
        const auto select = [&](unsigned id) {
            return session::submit(
                sdk, {instance, RequestId{id},
                      SelectNode{NodeId{3}, state.catalogRevision, state.runtimeRevision}});
        };
        for (unsigned id = 2; id <= 5; ++id)
            QVERIFY(select(id).accepted());
        QTRY_COMPARE(port.waiting.load(), 4u);
        QVERIFY(!select(6).accepted());
        QVERIFY(session::snapshot(sdk).activeNodeId == NodeId{2});
        sdk.beginDesktopShutdown([&] { drained.set_value(); });
        QVERIFY(drained.get_future().wait_for(3s) == std::future_status::ready);
        QVERIFY(!port.waiting && !port.writes);
        QVERIFY(session::snapshot(sdk).pendingRequestIds.empty());
    }

    void releaseRetryCannotStopAHealthyOrNewSession() {
        std::atomic_uint releases{};
        DesktopRequests sdk([&] { return ++releases > 1; }, session::catalog(),
                            [](const SessionStartRequest&) { return true; });
        auto instance = session::snapshot(sdk).sdkInstanceId;
        const auto retry = [&](std::uint64_t id) {
            return session::submit(sdk, {instance, RequestId{id}, RetryProxyRelease{}});
        };
        QVERIFY(!retry(1).accepted());
        QVERIFY(session::submit(sdk, session::start(instance, 2)).accepted());
        QTRY_VERIFY(session::snapshot(sdk).connectionEnabled);
        QVERIFY(!retry(3).accepted());
        QVERIFY(session::snapshot(sdk).connectionEnabled && releases == 0);
        QVERIFY(session::submit(sdk, session::stop(instance, 4)).accepted());
        QVERIFY(session::snapshot(sdk).connectionState == ConnectionState::fault);
        QVERIFY(retry(5).accepted());
        QVERIFY(session::result(sdk, instance, 5).status == RequestStatus::succeeded);
        QVERIFY(session::submit(sdk, session::start(instance, 6)).accepted());
        QTRY_VERIFY(session::snapshot(sdk).connectionEnabled);
        QVERIFY(retry(5).accepted());
        QVERIFY(!retry(7).accepted());
        QVERIFY(session::snapshot(sdk).connectionEnabled && releases == 2);
        QVERIFY(session::submit(sdk, session::stop(instance, 8)).accepted());
        QVERIFY(session::snapshot(sdk).connectionState == ConnectionState::off);
    }

    void retryStopRechecksUnsettledShutdownWithoutRepeatingWrite_data() {
        QTest::addColumn<bool>("releaseOnly");
        QTest::newRow("stop") << false;
        QTest::newRow("release-only") << true;
    }

    void retryStopRechecksUnsettledShutdownWithoutRepeatingWrite() {
        QFETCH(bool, releaseOnly);
        std::promise<SnapshotReply> initial;
        std::promise<SnapshotReply> finalState;
        std::promise<void> stopped;
        std::promise<void> ready;
        std::atomic_int stops{};
        std::atomic_int notices{};
        auto store = std::make_unique<BlockedStore>();
        auto& gate = *store;
        gate.loseReceipt = true;
        DesktopRequests sdk(
            [&] {
                if (++stops == 1) {
                    stopped.set_value();
                }
                return true;
            },
            std::make_unique<OfflineCatalog>(std::move(store)));
        auto first = sdk.runQuery(GetDesktopSnapshot{QueryId{1}}, [&](SnapshotReply reply) {
            initial.set_value(std::move(reply));
        });
        auto state = initial.get_future();
        QVERIFY(state.wait_for(3s) == std::future_status::ready);
        auto original = std::get<DesktopSnapshot>(state.get().result);
        const auto instance = original.sdkInstanceId;
        sdk.submitCommand(
            {instance, RequestId{1},
             SetNodeFavorite{NodeId{2}, true, original.catalogRevision, original.runtimeRevision}},
            [](CommandReceipt) {});
        QVERIFY(gate.entered.get_future().wait_for(3s) == std::future_status::ready);
        auto result = ready.get_future();
        sdk.beginDesktopShutdown([&] {
            ++notices;
            ready.set_value();
        });
        QVERIFY(stopped.get_future().wait_for(3s) == std::future_status::ready);
        gate.resume.set_value();
        // 提交时第一次只读核查和退出时第二次核查均未明。停止成功也不能授权退出。
        QVERIFY(gate.checkedForExit.get_future().wait_for(3s) == std::future_status::ready);
        QVERIFY(result.wait_for(0s) != std::future_status::ready);
        sdk.beginDesktopShutdown([&] { ++notices; });
        sdk.submitCommand({instance, RequestId{2},
                           releaseOnly ? CommandPayload{RetryProxyRelease{}}
                                       : CommandPayload{SetConnectionEnabled{false}}},
                          [](CommandReceipt) {});
        QVERIFY(result.wait_for(3s) == std::future_status::ready);
        auto last = sdk.runQuery(GetDesktopSnapshot{QueryId{2}}, [&](SnapshotReply reply) {
            finalState.set_value(std::move(reply));
        });
        auto complete = finalState.get_future();
        QVERIFY(complete.wait_for(3s) == std::future_status::ready);
        auto snapshot = std::get<DesktopSnapshot>(complete.get().result);
        QCOMPARE(stops.load(), releaseOnly ? 1 : 2);
        QCOMPARE(notices.load(), 1);
        QCOMPARE(gate.writes.load(), 1);
        QCOMPARE(gate.checks.load(), 3);
        QVERIFY(snapshot.catalogAvailable && snapshot.pendingRequestIds.empty());
        QVERIFY(snapshot.nodeGroups.at(0).nodes.at(0).favorite);
        QCOMPARE(snapshot.recentRequestResults.size(), 2u);
        auto failed = snapshot.recentRequestResults.at(0);
        QVERIFY(failed.requestId == RequestId{1} && failed.status == RequestStatus::failed);
        QVERIFY(failed.error && failed.error->code == "RUNTIME.UNCONFIRMED");
        QVERIFY(snapshot.recentRequestResults.at(1).status == RequestStatus::succeeded);
    }

    void blockedStorageKeepsQueriesAndStopResponsiveButDelaysExit() {
        std::promise<SnapshotReply> initial;
        std::promise<SnapshotReply> during;
        std::promise<SnapshotReply> after;
        std::promise<RequestResultReply> queued;
        std::promise<std::thread::id> stopped;
        std::promise<void> ready;
        std::atomic_int accepted{};
        std::atomic_int missedCancel{};
        std::atomic_int stops{};
        auto store = std::make_unique<BlockedStore>();
        auto& gate = *store;
        DesktopRequests sdk(
            [&] {
                if (++stops == 1) {
                    stopped.set_value(std::this_thread::get_id());
                }
                return true;
            },
            std::make_unique<OfflineCatalog>(std::move(store)));
        auto first = sdk.runQuery(GetDesktopSnapshot{QueryId{1}}, [&](SnapshotReply reply) {
            initial.set_value(std::move(reply));
        });
        auto state = initial.get_future();
        QVERIFY(state.wait_for(3s) == std::future_status::ready);
        auto original = std::get<DesktopSnapshot>(state.get().result);
        const auto instance = original.sdkInstanceId;
        QVERIFY(original.catalogAvailable && original.selectedNodeId == NodeId{2});
        const auto receive = [&](CommandReceipt receipt) {
            if (receipt.accepted()) {
                ++accepted;
            }
        };
        sdk.submitCommand(
            {instance, RequestId{1},
             SetNodeFavorite{NodeId{2}, true, original.catalogRevision, original.runtimeRevision}},
            receive);
        auto writing = gate.entered.get_future();
        QVERIFY(writing.wait_for(3s) == std::future_status::ready);
        sdk.submitCommand({instance, RequestId{2},
                           ClearAllNodes{original.catalogRevision,
                                         original.runtimeRevision,
                                         {{},
                                          original.catalogRevision,
                                          original.runtimeRevision,
                                          {},
                                          original.selectedNodeId}}},
                          receive);
        auto lookup =
            sdk.runQuery(GetRequestResult{QueryId{2}, instance, RequestId{2}},
                         [&](RequestResultReply reply) { queued.set_value(std::move(reply)); });
        auto receipt = queued.get_future();
        QVERIFY(receipt.wait_for(2s) == std::future_status::ready);
        auto pending = std::get<RequestResult>(receipt.get().result);
        QVERIFY(pending.operationKind == OperationKind::clearAllNodes && pending.cancellable);
        sdk.submitCommand({instance, RequestId{3}, CancelRequest{RequestId{2}}}, receive);
        auto cancelled = sdk.runQuery(PreviewImport{QueryId{3}, instance, "test.invalid", 80, "B"},
                                      [&](PreviewReply) { ++missedCancel; });
        cancelled.cancel();
        sdk.submitCommand({instance, RequestId{4}, SetConnectionEnabled{false}}, receive);
        auto stop = stopped.get_future();
        QVERIFY(stop.wait_for(2s) == std::future_status::ready);
        QVERIFY(writing.get() != stop.get());
        auto second = sdk.runQuery(GetDesktopSnapshot{QueryId{4}}, [&](SnapshotReply reply) {
            during.set_value(std::move(reply));
        });
        auto inflight = during.get_future();
        QVERIFY(inflight.wait_for(2s) == std::future_status::ready);
        const auto active = std::get<DesktopSnapshot>(inflight.get().result);
        QCOMPARE(active.pendingRequestIds.size(), 1u);
        QVERIFY(active.pendingRequestIds.at(0) == RequestId{1});
        QVERIFY(!active.nodeGroups.at(0).nodes.at(0).favorite);
        auto done = ready.get_future();
        sdk.beginDesktopShutdown([&] { ready.set_value(); });
        auto last = sdk.runQuery(GetDesktopSnapshot{QueryId{5}},
                                 [&](SnapshotReply reply) { after.set_value(std::move(reply)); });
        auto barrier = after.get_future();
        QVERIFY(barrier.wait_for(2s) == std::future_status::ready);
        QCOMPARE(stops.load(), 2);
        QVERIFY(done.wait_for(0s) != std::future_status::ready);
        gate.resume.set_value();
        QVERIFY(done.wait_for(3s) == std::future_status::ready);
        QCOMPARE(accepted.load(), 4);
        QCOMPARE(gate.writes.load(), 1);
        QCOMPARE(missedCancel.load(), 0);
        QCOMPARE(active.recentRequestResults.size(), 3u);
        for (const auto& result : active.recentRequestResults) {
            QVERIFY(result.status == (result.requestId == RequestId{2} ? RequestStatus::cancelled
                                                                       : RequestStatus::succeeded));
        }
    }

    void absentCatalogRejectsPreviewAndMutations() {
        std::promise<SnapshotReply> initial;
        std::promise<PreviewReply> queried;
        std::promise<CommandReceipt> written;
        DesktopRequests sdk([] { return true; });
        auto first = sdk.runQuery(GetDesktopSnapshot{QueryId{1}}, [&](SnapshotReply reply) {
            initial.set_value(std::move(reply));
        });
        auto state = initial.get_future();
        QVERIFY(state.wait_for(3s) == std::future_status::ready);
        const auto snapshot = std::get<DesktopSnapshot>(state.get().result);
        QVERIFY(!snapshot.catalogAvailable);
        auto preview =
            sdk.runQuery(PreviewImport{QueryId{2}, snapshot.sdkInstanceId, "test.invalid", 80, "A"},
                         [&](PreviewReply reply) { queried.set_value(std::move(reply)); });
        sdk.submitCommand({snapshot.sdkInstanceId, RequestId{1},
                           ClearAllNodes{CatalogRevision{1},
                                         RuntimeRevision{1},
                                         {{}, CatalogRevision{1}, RuntimeRevision{1}}}},
                          [&](CommandReceipt reply) { written.set_value(std::move(reply)); });
        auto read = queried.get_future();
        auto write = written.get_future();
        QVERIFY(read.wait_for(3s) == std::future_status::ready);
        QVERIFY(write.wait_for(3s) == std::future_status::ready);
        const auto rejected = write.get();
        QVERIFY(rejected.error && rejected.error->code == "FEATURE.UNSUPPORTED");
        QVERIFY(std::get<PublicError>(read.get().result).code == "FEATURE.UNSUPPORTED");
    }

    void duplicateStopsShareOneSlotAndReplyToEveryCaller() {
        PausedQueue queue;
        int stops = 0;
        int same = 0;
        int fresh = 0;
        std::promise<SnapshotReply> after;
        DesktopRequests sdk([&] {
            ++stops;
            return true;
        });
        auto barrier = queue.pause(sdk);
        auto started = queue.entered.get_future();
        QVERIFY(started.wait_for(3s) == std::future_status::ready);
        const auto instance = started.get();
        DesktopCommand stop{instance, RequestId{1}, SetConnectionEnabled{false}};
        for (int i = 0; i < 65; ++i) {
            sdk.submitCommand(stop, [&](CommandReceipt receipt) {
                if (receipt.accepted() && receipt.requestId == RequestId{1}) {
                    ++same;
                }
            });
        }
        sdk.submitCommand({instance, RequestId{2}, SetConnectionEnabled{false}},
                          [&](CommandReceipt receipt) {
                              if (receipt.accepted()) {
                                  ++fresh;
                              }
                          });
        auto handle = sdk.runQuery(GetDesktopSnapshot{QueryId{2}},
                                   [&](SnapshotReply reply) { after.set_value(std::move(reply)); });
        queue.resume.set_value();
        auto published = after.get_future();
        QVERIFY(published.wait_for(3s) == std::future_status::ready);
        QCOMPARE(std::get<DesktopSnapshot>(published.get().result).eventSequence, 2u);
        QCOMPARE(same, 65);
        QCOMPARE(fresh, 1);
        QCOMPARE(stops, 2);
    }

    void boundedReadsAndRejectionsStillAllowReentrantStop() {
        PausedQueue queue;
        std::vector<QueryHandle> handles;
        std::atomic_int busy{};
        std::atomic_int snapshots{};
        std::atomic_int stops{};
        std::promise<void> ready;
        DesktopRequests sdk([&] {
            ++stops;
            return true;
        });
        auto barrier = queue.pause(sdk);
        auto started = queue.entered.get_future();
        QVERIFY(started.wait_for(3s) == std::future_status::ready);
        const auto instance = started.get();
        for (std::uint64_t id = 2; id <= 322; ++id) {
            handles.push_back(
                sdk.runQuery(GetDesktopSnapshot{QueryId{id}}, [&, id](SnapshotReply reply) {
                    if (auto* error = std::get_if<PublicError>(&reply.result)) {
                        if (error->code == "REQUEST.BUSY") {
                            ++busy;
                        }
                        if (id == 322) {
                            // 异步拒绝槽也用尽，最后一次拒绝在调用线程上且无锁。
                            sdk.submitCommand({instance, RequestId{1}, SetConnectionEnabled{false}},
                                              [](CommandReceipt) {});
                        }
                    } else {
                        ++snapshots;
                    }
                }));
        }
        QCOMPARE(busy.load(), 1);
        sdk.beginDesktopShutdown([&] { ready.set_value(); });
        queue.resume.set_value();
        QVERIFY(ready.get_future().wait_for(3s) == std::future_status::ready);
        QCOMPARE(busy.load(), 257);
        QCOMPARE(snapshots.load(), 64);
        QCOMPARE(stops.load(), 2);
    }

    void prioritizesStopAndRejectsStaleAndExcessStarts() {
        PausedQueue queue;
        int stops = 0;
        int starts = 0;
        int stale = 0;
        int busy = 0;
        bool accepted = false;
        bool cancelledDelivered = false;
        std::promise<SnapshotReply> after;
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [&](const auto&) {
                ++starts;
                return true;
            });
        auto barrier = queue.pause(sdk);
        auto started = queue.entered.get_future();
        QVERIFY(started.wait_for(3s) == std::future_status::ready);
        const auto instance = started.get();
        for (std::uint64_t i = 1; i <= 65; ++i) {
            SetConnectionEnabled start{true, NodeId{2}, CatalogRevision{2}, RuntimeRevision{2}};
            sdk.submitCommand({instance, RequestId{i}, start}, [&](CommandReceipt receipt) {
                if (receipt.error && receipt.error->code == "RUNTIME.STALE") {
                    ++stale;
                } else if (receipt.error && receipt.error->code == "REQUEST.BUSY") {
                    ++busy;
                }
            });
        }
        sdk.submitCommand({instance, RequestId{66}, SetConnectionEnabled{false}},
                          [&](CommandReceipt receipt) { accepted = receipt.accepted(); });
        auto cancelled = sdk.runQuery(GetDesktopSnapshot{QueryId{2}},
                                      [&](SnapshotReply) { cancelledDelivered = true; });
        cancelled.cancel();
        auto last = sdk.runQuery(GetDesktopSnapshot{QueryId{3}},
                                 [&](SnapshotReply reply) { after.set_value(std::move(reply)); });
        queue.resume.set_value();
        auto published = after.get_future();
        QVERIFY(published.wait_for(3s) == std::future_status::ready);
        QCOMPARE(std::get<DesktopSnapshot>(published.get().result).eventSequence, 1u);
        QVERIFY(accepted && !cancelledDelivered);
        QCOMPARE(stops, 1);
        const auto old = session::submit(sdk, session::start(instance, 1));
        QVERIFY(old.error && old.error->code == "RUNTIME.STALE");
        QCOMPARE(starts, 0);
        QVERIFY(session::submit(sdk, session::start(instance, 67)).accepted());
        QVERIFY(session::afterStart(sdk).connectionEnabled);
        QVERIFY(session::submit(sdk, session::stop(instance, 66)).accepted());
        QVERIFY(session::snapshot(sdk).connectionEnabled);
        QCOMPARE(starts, 1);
        QCOMPARE(stops, 1);
        QCOMPARE(stale, 64);
        QCOMPARE(busy, 1);
    }

    void shutdownWaitsForEarlierReceiptsAndOnlyStopsOnce() {
        PausedQueue queue;
        int stops = 0;
        bool rejected = false;
        std::promise<bool> ready;
        DesktopRequests sdk([&] {
            ++stops;
            return true;
        });
        auto barrier = queue.pause(sdk);
        auto started = queue.entered.get_future();
        QVERIFY(started.wait_for(3s) == std::future_status::ready);
        sdk.submitCommand({started.get(), RequestId{1},
                           SelectNode{NodeId{1}, CatalogRevision{1}, RuntimeRevision{1}}},
                          [&](CommandReceipt receipt) {
                              rejected = receipt.error && receipt.error->code == "REQUEST.CLOSING";
                          });
        sdk.beginDesktopShutdown([&] { ready.set_value(rejected); });
        sdk.beginDesktopShutdown([&] { ready.set_value(false); });
        queue.resume.set_value();
        auto result = ready.get_future();
        QVERIFY(result.wait_for(3s) == std::future_status::ready);
        QVERIFY(result.get());
        QCOMPARE(stops, 1);
    }

    void noReadyUntilSessionConfirms() {
        std::atomic_bool ready{};
        std::promise<SnapshotReply> query;
        DesktopRequests sdk([] { return false; });
        sdk.beginDesktopShutdown([&] { ready = true; });
        auto handle =
            sdk.runQuery(GetDesktopSnapshot{QueryId{3}, {2, 0}},
                         [&](SnapshotReply result) { query.set_value(std::move(result)); });
        auto reply = query.get_future();
        QVERIFY(reply.wait_for(3s) == std::future_status::ready);
        QVERIFY(std::get<PublicError>(reply.get().result).valid());
        QVERIFY(!ready);
    }
};

QTEST_APPLESS_MAIN(DesktopRequestsTest)
#include "desktop-requests.unit-tests.moc"
