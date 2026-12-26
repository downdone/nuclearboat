// I6-1 至 I6-8 · 准备可并行，写入按受理顺序，退出先撤销出口。
// D28.3 的采样及换线使用受控观察值，不启动外部进程或访问系统设置。
#include "../../support/controlled-session-runtime.hpp"
#include "../../support/controlled-traffic-source.hpp"
#include "../../support/session-commands.hpp"
#include "../../support/uncertain-catalog-store.hpp"
#include "activity-history.hpp"
#include "desktop-preferences.hpp"
#include "hourly-traffic-history.hpp"
#include "network-metrics.hpp"
#include "offline-catalog.hpp"
#include "session-admission.hpp"
#include <algorithm>
#include <atomic>
#include <barrier>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <QtTest/QTest>

using namespace nuclearboat::sdk::application;

namespace session = nuclearboat::tests::session;

namespace {
// 可靠流冻结了先撤销、再归还的两个发布点。最终快照不能单独证明先后顺序。
class SessionEvents {
public:
    void append(nuclearboat::contract::DesktopEvent event) {
        std::lock_guard lock(mutex_);
        events_.push_back(std::move(event));
        changed_.notify_one();
    }
    bool waitFor(std::size_t count) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, std::chrono::seconds(3),
                                 [&] { return events_.size() >= count; });
    }
    std::vector<nuclearboat::contract::DesktopEvent> read() {
        std::lock_guard lock(mutex_);
        return events_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<nuclearboat::contract::DesktopEvent> events_;
};

struct BatchReader final : RemoteSourceReader {
    std::atomic_int reads{};
    bool refreshing{};
    bool rejectOriginal{};
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token) override {
        ++reads;
        if (rejectOriginal &&
            (source.url != "https://fixture.invalid/new" || source.userAgent != "agent"))
            return RemoteReadFailure::Unavailable;
        auto result =
            std::string{"proxies:\n- {name: B, type: http, server: two.invalid, port: 81}\n"
                        "- {name: C, type: socks5, server: three.invalid, port: 82}\n"};
        if (refreshing)
            result += "- {name: A2, type: http, server: one.invalid, port: 80}\n";
        return result;
    }
};

// 只阻塞目录线程。可选在写入期间或首次发布中断后的只读核查期间暂停。
struct PausedCatalog final : LocalCatalogStore {
    bool pauseWrite{};
    bool loseReceipt{}, committed{true}, unrelatedReceipt{};
    std::atomic_int writes{}, seals{}, opened{};
    mutable std::atomic_int reads{};
    mutable std::promise<void> inspecting;
    mutable std::promise<void> resume;
    std::optional<CatalogWrite> saved;
    mutable std::vector<std::string> checks;
    LocalCatalog data{{12, 7}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 80, "B"}}, 2};

    void pause() const {
        inspecting.set_value();
        (void)resume.get_future().wait_for(std::chrono::seconds(5));
    }
    std::optional<LocalCatalog> readCatalog() override { return data; }
    bool withSubscriptionSource(const LocalSubscription& subscription,
                                const SubscriptionSourceReceiver& read) override {
        ++opened;
        if (subscription.protectedSource != ProtectedAuthentication{7})
            return false;
        read("https://fixture.invalid/list", "agent", "", 500);
        return true;
    }
    std::optional<ProtectedAuthentication>
    protectSubscriptionSource(std::uint64_t, std::string_view, std::string_view, std::string_view,
                              std::uint32_t) override {
        ++seals;
        return ProtectedAuthentication{21};
    }
    CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& next) override {
        saved = write;
        if (++writes == 1 && pauseWrite)
            pause();
        if (committed)
            data = next;
        return loseReceipt ? CommitState::Unknown
                           : (committed ? CommitState::Committed : CommitState::NotCommitted);
    }
    std::optional<CommitReceipt> inspectCommit(std::string_view changeId) const override {
        checks.emplace_back(changeId);
        if (!saved || changeId != saved->changeId)
            return {};
        const auto check = ++reads;
        if (loseReceipt && check == 1) {
            if (unrelatedReceipt) {
                auto other = *saved;
                other.changeId += "-other";
                return CommitReceipt{other, committed ? CommitState::NotCommitted
                                                      : CommitState::Committed};
            }
            return {};
        }
        if (check == (loseReceipt ? 2 : 1) && !pauseWrite)
            pause();
        return CommitReceipt{*saved,
                             committed ? CommitState::Committed : CommitState::NotCommitted};
    }
};
} // namespace

class ApplicationTests : public QObject {
    Q_OBJECT
private slots:
    void samplingWaitSleepsUntilDemandAndCancelsAfterRelease() {
        using namespace std::chrono_literals;
        nuclearboat::tests::ControlledTrafficSource source;
        const auto wait = [&](std::stop_token stop, std::promise<void> started,
                              std::promise<bool> result) {
            started.set_value();
            result.set_value(source.waitForSample(stop, 5ms));
        };
        std::promise<void> started;
        std::promise<bool> result;
        auto waiting = started.get_future();
        auto sampled = result.get_future();
        std::jthread worker(wait, std::move(started), std::move(result));
        QVERIFY(waiting.wait_for(2s) == std::future_status::ready);
        QVERIFY(sampled.wait_for(30ms) == std::future_status::timeout);
        const auto release = source.subscribe(1, [](TimedTrafficSample) {});
        QVERIFY(release);
        QVERIFY(sampled.wait_for(2s) == std::future_status::ready);
        QVERIFY(sampled.get());
        release();
        QCOMPARE(source.active.load(), 0u);
        QCOMPARE(source.releases.load(), 1u);

        std::promise<void> resumed;
        std::promise<bool> after;
        auto idle = resumed.get_future();
        auto cancelled = after.get_future();
        std::jthread sleeper(wait, std::move(resumed), std::move(after));
        QVERIFY(idle.wait_for(2s) == std::future_status::ready);
        QVERIFY(cancelled.wait_for(30ms) == std::future_status::timeout);
        QVERIFY(sleeper.request_stop());
        QVERIFY(cancelled.wait_for(2s) == std::future_status::ready);
        QVERIFY(!cancelled.get());
    }

    void idleTelemetryHasNoDemandForEightVirtualHours() {
        using namespace nuclearboat::contract;
        auto source = std::make_shared<nuclearboat::tests::ControlledTrafficSource>();
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        std::vector<ConnectionRateSample> received;
        // 此处故意不装配 M29 小时记录。在线记录本身就是独立需求，不能视作空闲。
        DesktopRequests sdk(
            [&] { return verified.stop(); }, session::catalog(),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {}, {},
            SessionExecution::immediate, source);
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        const auto running = session::afterStart(sdk);
        QVERIFY(running.runtimeGeneration && running.connectionEnabled);
        const auto generation = *running.runtimeGeneration;
        const auto receive = [&](ConnectionRateSample rate) { received.push_back(rate); };
        auto demand = sdk.subscribeToTelemetry({instance, generation}, receive);
        const auto late = source->snapshot();
        QVERIFY(late);
        QCOMPARE(source->push({generation.value, 1, 10, 20, 0}), 1u);
        demand.release();
        QCOMPARE(source->active.load(), 0u);
        QCOMPARE(source->releases.load(), 1u);
        const auto wakeups = source->wakeups.load();
        const auto deliveries = source->deliveries.load();
        constexpr std::uint64_t seconds = 8 * 60 * 60;
        std::uint64_t unexpected{};
        for (std::uint64_t tick = 1; tick <= seconds; ++tick) {
            unexpected += source->push({generation.value, tick + 1, 10, 20, tick * 1000});
        }
        late({generation.value, seconds + 2, 30, 40, seconds * 1000 + 1});
        qInfo() << "D28.3 idle virtual-seconds" << seconds << "samples" << unexpected
                << "source-wakeups" << source->wakeups.load() - wakeups << "deliveries"
                << source->deliveries.load() - deliveries;
        QCOMPARE(unexpected, 0u);
        QCOMPARE(source->wakeups.load(), wakeups);
        QCOMPARE(source->deliveries.load(), deliveries);
        QCOMPARE(source->subscriptions.load(), 1u);
        QCOMPARE(received.size(), 1u);
        QCOMPARE(session::snapshot(sdk).eventSequence, running.eventSequence);
        auto again = sdk.subscribeToTelemetry({instance, generation}, receive);
        QCOMPARE(source->push({generation.value, seconds + 3, 50, 60, seconds * 1000 + 2}), 1u);
        QVERIFY(received.size() == 2 && !received.back().rates);
        QVERIFY(session::submit(sdk, session::stop(instance, 2)).accepted());
        QVERIFY(session::snapshot(sdk).connectionState == ConnectionState::off);
        QCOMPARE(source->active.load(), 0u);
        QCOMPARE(source->releases.load(), 2u);
        QCOMPARE(source->push({generation.value, seconds + 4, 60, 70, seconds * 1000 + 3}), 0u);
        QVERIFY(runtime.idle());
    }

    void onlineSwitchEnduranceAndVerifiedRelease() {
        using namespace nuclearboat::contract;
        using Clock = std::chrono::steady_clock;
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, nullptr, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const DesktopCommand start{
            instance, RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, start).accepted());
        const auto running = session::afterStart(sdk);
        QVERIFY(running.onlineSelectionAvailable && running.runtimeGeneration &&
                running.selectedNodeId == NodeId{2} && running.activeNodeId == NodeId{2});
        auto events = std::make_shared<SessionEvents>();
        auto subscription = sdk.subscribeToDesktopEvents(
            {instance, running.eventSequence},
            [events](DesktopEvent event) { events->append(std::move(event)); });
        constexpr unsigned rounds = 50;
        std::vector<qint64> elapsed;
        unsigned failed{}, cancelled{};
        const auto firstRequest = runtime.openRequest();
        for (unsigned round = 1; round <= rounds; ++round) {
            const NodeId target{round % 2 ? 3u : 2u};
            const auto prior = target.value == 2 ? 3u : 2u;
            const auto previous = runtime.openRequest();
            const RequestId id{1 + round};
            const auto revision = running.runtimeRevision.value + round - 1;
            const DesktopCommand change{
                instance, id,
                SelectNode{target, running.catalogRevision, RuntimeRevision{revision}}};
            // 不轮询快照。计时到唯一终态的订阅通知，查询、读回核对和打印均在计时区间外。
            const auto begin = Clock::now();
            const auto accepted = session::submit(sdk, change).accepted();
            const auto delivered = accepted && events->waitFor(round);
            elapsed.push_back(
                std::chrono::ceil<std::chrono::microseconds>(Clock::now() - begin).count());
            const auto history = events->read();
            const auto* result = delivered && history.size() == round
                                     ? std::get_if<RequestResult>(&history.back().payload)
                                     : nullptr;
            const auto after = session::snapshot(sdk);
            const auto actual = runtime.request();
            const bool ok =
                result && result->requestId == id && result->validTerminal() &&
                result->operationKind == OperationKind::selectNode &&
                result->targetNodeId == target && result->status == RequestStatus::succeeded &&
                result->eventSequence == running.eventSequence + round &&
                after.eventSequence == result->eventSequence && after.pendingRequestIds.empty() &&
                after.catalogRevision == running.catalogRevision &&
                after.runtimeRevision.value == revision + 1 &&
                after.runtimeGeneration == running.runtimeGeneration && after.connectionEnabled &&
                after.proxyLeaseState == ProxyLeaseState::held && after.selectedNodeId == target &&
                after.activeNodeId == target && runtime.selectedNode.load() == target.value &&
                actual == target.value && previous.request() == prior &&
                runtime.selectionWrites.load() == round && runtime.stops.load() == 0 &&
                evidence.writes.load() == static_cast<int>(round) && evidence.saved &&
                evidence.saved->expected == CatalogVersions{12, revision} &&
                evidence.saved->proposed == CatalogVersions{12, revision + 1} &&
                evidence.data.versions == evidence.saved->proposed &&
                evidence.data.selected == target.value;
            const bool aborted = result && result->status == RequestStatus::cancelled;
            cancelled += aborted;
            failed += !ok && !aborted;
            qInfo() << "D28.3 switch round" << round << "us" << elapsed.back() << "target"
                    << target.value << "selected" << runtime.selectedNode.load() << "exit" << actual
                    << "commits" << evidence.writes.load() << "ok" << ok << "cancelled" << aborted;
            if (!ok)
                break;
        }
        std::ranges::sort(elapsed);
        const auto percentile = [&](std::size_t percent) {
            return elapsed[(elapsed.size() * percent + 99) / 100 - 1];
        };
        qInfo() << "D28.3 switch count" << elapsed.size() << "p50-us" << percentile(50) << "p95-us"
                << percentile(95) << "peak-us" << elapsed.back() << "failed" << failed
                << "cancelled" << cancelled;
        QVERIFY(session::submit(sdk, session::stop(instance, rounds + 2)).accepted());
        const auto stopped = session::snapshot(sdk);
        qInfo() << "D28.3 release restores" << runtime.restores.load() << "permits"
                << runtime.permitDeliveries.load() << "stops" << runtime.stops.load()
                << "guards-checked" << runtime.guardChecks.load() << "idle" << runtime.idle();
        QVERIFY(!stopped.connectionEnabled && stopped.connectionState == ConnectionState::off &&
                stopped.proxyLeaseState == ProxyLeaseState::none && !stopped.activeNodeId &&
                !stopped.runtimeGeneration && runtime.idle());
        QCOMPARE(firstRequest.request(), 0u);
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QCOMPARE(runtime.restores.load(), 1u);
        QCOMPARE(runtime.permitDeliveries.load(), 1u);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.guardChecks.load(), 1u);
        QCOMPARE(failed, 0u);
        QCOMPARE(cancelled, 0u);
        QCOMPARE(elapsed.size(), rounds);
        QCOMPARE(runtime.finishedPreflights.load(), rounds);
        QVERIFY(stopped.selectedNodeId == NodeId{2});
        QVERIFY(events->waitFor(rounds + 1));
        QCOMPARE(events->read().size(), rounds + 1);
        QVERIFY(percentile(95) <= 1'000'000);
    }

    void hourlyDemandSharesSamplesWithDetailsAndTerminatesWithGeneration() {
        using namespace nuclearboat::contract;
        struct Sink final : TrafficStore {
            std::optional<TrafficWrite> last;
            unsigned count{};
            std::optional<std::uint64_t> beginStream() override { return 1; }
            bool accumulate(const TrafficWrite& write) override {
                if (!last || *last != write)
                    ++count;
                last = write;
                return false;
            }
            std::optional<std::vector<TrafficHour>> readHours(std::uint64_t,
                                                              std::uint64_t) override {
                return {};
            }
        };
        auto store = std::make_shared<Sink>();
        auto source = std::make_shared<nuclearboat::tests::ControlledTrafficSource>();
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        DesktopRequests sdk(
            [&] { return verified.stop(); }, session::catalog(),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {}, {},
            SessionExecution::immediate, source, {}, {}, {}, {},
            std::make_shared<HourlyTrafficHistory>(store, [] { return 3600000; }));
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        QCOMPARE(source->active.load(), 0u);
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        const auto running = session::afterStart(sdk);
        QVERIFY(running.runtimeGeneration);
        const auto generation = *running.runtimeGeneration;
        auto stale = source->snapshot();
        QCOMPARE(source->push({generation.value, 1, 100, 20, 100}), 1u);
        auto detail = sdk.subscribeToTelemetry({instance, generation}, [](auto) {});
        QCOMPARE(source->push({generation.value, 2, 150, 30, 1100}), 2u);
        detail = {};
        QCOMPARE(store->count, 1u);
        QCOMPARE(store->last->hour.uploadBytes, 50u);
        QCOMPARE(source->push({generation.value, 2, 150, 30, 1100}), 1u);
        QCOMPARE(store->count, 1u);
        QVERIFY(session::submit(sdk, session::stop(instance, 2)).accepted());
        QTRY_COMPARE(source->active.load(), 0u);
        stale({generation.value, 3, 160, 50, 2100});
        QCOMPARE(store->count, 1u);
        QCOMPARE(source->push({generation.value, 3, 160, 50, 2100}), 0u);
    }

    void networkResumeWaitsForCommittedRefreshAndUsesNewRevision_data() {
        QTest::addColumn<int>("missed");
        QTest::newRow("normal") << 0;
        QTest::newRow("rebuild") << 1;
        QTest::newRow("verify") << 2;
    }

    void networkResumeWaitsForCommittedRefreshAndUsesNewRevision() {
        QFETCH(int, missed);
        using namespace nuclearboat::contract;
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data = {
            {2, 2}, {{2, "one.invalid", 80, "A", true}}, 2, {}, {{2, "Existing", 123, {7}}}};
        evidence.data.nodes.front().subscriptionId = 2;
        evidence.pauseWrite = true;
        auto reader = std::make_shared<BatchReader>();
        reader->refreshing = true;
        std::atomic_uint64_t startedWith{};
        DesktopRequests sdk([&] { return verified.stop(); },
                            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr,
                                                             reader, &runtime, &runtime),
                            [&](const SessionStartRequest& request) {
                                startedWith = request.catalogRevision;
                                return verified.start(request);
                            },
                            [&](CatalogPublicationStage stage) {
                                if (stage == CatalogPublicationStage::beforePublish && missed-- > 0)
                                    throw std::runtime_error("publication interrupted");
                            });
        const auto id = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(id, 1)).accepted());
        auto start = session::afterStart(sdk);
        QVERIFY(start.runtimeGeneration);
        const RefreshNodeSubscription refresh{SubscriptionId{2}, start.catalogRevision,
                                              start.runtimeRevision};
        QVERIFY(session::submit(sdk, {id, RequestId{2}, refresh}).accepted());
        session::await(evidence.inspecting);
        sdk.reportNetworkStatus({NetworkState::Offline, 10});
        sdk.reportNetworkStatus({NetworkState::Online, 11});
        QCOMPARE(session::afterStart(sdk).runtimeGeneration, start.runtimeGeneration);
        QCOMPARE(runtime.stops.load(), 0u);
        evidence.resume.set_value();
        QTRY_VERIFY(runtime.acquisitions.load() == 2);
        const auto final = session::afterStart(sdk);
        QVERIFY(final.connectionState == ConnectionState::on && final.activeNodeId == NodeId{2});
        QVERIFY(final.catalogRevision.value == 3 && startedWith == 3 && evidence.writes == 1);
        QVERIFY(final.runtimeGeneration > start.runtimeGeneration && runtime.stops == 1);
        QVERIFY(session::submit(sdk, session::stop(id, 3)).accepted());
        QTRY_VERIFY(runtime.idle());
    }

    void networkLossRejectsRefreshAndDiscardsLateSource() {
        using namespace nuclearboat::contract;
        struct SlowReader final : RemoteSourceReader {
            std::promise<void> entered, interrupted, gate;
            std::atomic_int calls{};
            RemoteReadResult readRemote(const RemoteSource&, std::stop_token stop) override {
                ++calls;
                std::stop_callback cancel(stop, [&] { interrupted.set_value(); });
                entered.set_value();
                gate.get_future().wait_for(std::chrono::seconds(5));
                return std::string{
                    "proxies:\n- {name: A2, type: http, server: one.invalid, port: 80}\n"};
            }
        };
        auto reader = std::make_shared<SlowReader>();
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data = {
            {2, 2}, {{2, "one.invalid", 80, "A", true}}, 2, {}, {{2, "Existing", 123, {7}}}};
        evidence.data.nodes.front().subscriptionId = 2;
        DesktopRequests sdk([] { return true; }, std::make_unique<OfflineCatalog>(
                                                     std::move(store), nullptr, nullptr, reader));
        const auto initial = session::snapshot(sdk);
        const auto id = initial.sdkInstanceId;
        const RefreshNodeSubscription refresh{SubscriptionId{2}, initial.catalogRevision,
                                              initial.runtimeRevision};
        QVERIFY(session::submit(sdk, {id, RequestId{1}, refresh}).accepted());
        session::await(reader->entered);
        sdk.reportNetworkStatus({NetworkState::Offline, 10});
        session::await(reader->interrupted);
        QVERIFY(!session::submit(sdk, {id, RequestId{2}, refresh}).accepted());
        sdk.reportNetworkStatus({NetworkState::Online, 11});
        reader->gate.set_value();
        QTRY_VERIFY(session::snapshot(sdk).pendingRequestIds.empty());
        QCOMPARE(session::result(sdk, id, 1).status, RequestStatus::cancelled);
        const auto final = session::snapshot(sdk);
        QVERIFY(final.catalogRevision == initial.catalogRevision &&
                final.nodeGroups.front().updatedAtUtc == 123 && reader->calls == 1 &&
                !evidence.writes);
    }

    void fallbackKeepsItsActualExitAcrossUncertainAppendAndRefreshReceipts() {
        using nuclearboat::foundation::ErrorCode;
        for (const bool refresh : {false, true}) {
            for (const bool committed : {false, true}) {
                nuclearboat::tests::ControlledSessionRuntime runtime;
                runtime.initialMembers = {2, 3, 4};
                VerifiedSession verified(runtime);
                auto store = std::make_unique<PausedCatalog>();
                auto& saved = *store;
                saved.data = {{4, 2},
                              {{2, "one.invalid", 80, "A"},
                               {3, "exit.invalid", 81, "Exit"},
                               {4, "two.invalid", 81, "Old"}},
                              2,
                              {},
                              {{4, "Work", 123, {7}}}};
                saved.data.nodes.back().subscriptionId = 4;
                saved.data.fallbackEnabled = true;
                saved.loseReceipt = saved.unrelatedReceipt = true;
                saved.committed = committed;
                saved.resume.set_value();
                auto reader = std::make_shared<BatchReader>();
                OfflineCatalog catalog(std::move(store), {}, {}, reader, &runtime, &runtime);
                const auto before = std::get<OfflineSnapshot>(catalog.load());
                QVERIFY(verified.start({1, 9, 2, 4, 2}));
                const auto original = runtime.openRequest();
                QVERIFY(catalog.applyFallback({9, 4, 2, 2, 3}, {}));
                const auto exit = runtime.openRequest();
                const auto update = [&]() -> OfflineResult {
                    if (refresh)
                        return catalog.refreshSubscription(4, {4, 2}, 9, {}, {});
                    const auto preview = std::get<HttpPreview>(
                        catalog.preview("added.invalid", 83, "Added", {}, {}, {}, {},
                                        LocalPasswordProtocol::Http, {}, false, 9));
                    return catalog.commitOnline(preview.token, {4, 2}, 9, {});
                };
                QCOMPARE(std::get<ErrorCode>(update()), ErrorCode::Unconfirmed);
                QVERIFY(!catalog.settled() && saved.writes.load() == 1 && saved.saved &&
                        runtime.loadedRevision.load() == 5 && runtime.reloadWrites.load() == 1 &&
                        runtime.request() == 3 && runtime.selectedNode.load() == 2);
                QVERIFY(!catalog.applyFallback({9, 4, 2, 3, 2}, {}));

                // 不同 changeId 的相反回执不能决定是否撤回，原回执只读核对一次。
                const auto settled = std::get<OfflineSnapshot>(catalog.reconcile());
                const auto facts = runtime.inspectReload({});
                const auto version = committed ? 5u : 4u;
                QVERIFY(settled.verifiedCommit ==
                            (committed ? CommitState::Committed : CommitState::NotCommitted) &&
                        settled.catalogRevision == version && settled.runtimeRevision == 2 &&
                        settled.selected == before.selected && settled.fallbackEnabled &&
                        settled.nodes.size() == (committed ? 4u : 3u));
                QVERIFY(saved.checks.size() == 2 && saved.checks.front() == saved.saved->changeId &&
                        saved.checks.back() == saved.saved->changeId && saved.writes.load() == 1 &&
                        saved.data.versions.catalogRevision == version &&
                        reader->reads.load() == static_cast<int>(refresh));
                QVERIFY(runtime.reloadWrites.load() == (committed ? 1u : 2u) &&
                        runtime.selectionWrites.load() == 1 && facts.catalogRevision == version &&
                        facts.runtimeRevision == 2 && facts.binding.generation == 9 &&
                        facts.selectedId == 2 && facts.activeNodeId == 3 &&
                        facts.probeNodeId == 3 && facts.memberIds.size() == settled.nodes.size() &&
                        runtime.request() == 3 && original.request() == 2 && exit.request() == 3 &&
                        runtime.acquisitions.load() == 1 && !runtime.restores.load());
                QVERIFY(verified.stop() && runtime.idle());
            }
        }
    }

    void languageAndMethodChangesPreserveAnOutstandingImportPreview() {
        using namespace nuclearboat::contract;
        struct Catalog final : LocalCatalogStore {
            LocalCatalog data;
            bool loaded{};
            std::optional<LocalCatalog> readCatalog() override {
                loaded = true;
                return data;
            }
            CommitState saveCatalog(const CatalogWrite&, const LocalCatalog& next) override {
                data = next;
                return CommitState::Committed;
            }
            std::optional<CommitReceipt> inspectCommit(std::string_view) const override {
                return {};
            }
        };
        struct Preferences final : PreferenceStore {
            explicit Preferences(const Catalog& owner) : catalog(owner) {}
            const Catalog& catalog;
            PreferenceSnapshot data{1, {}};
            std::optional<PreferenceSnapshot> readPreferences() override {
                if (!catalog.loaded)
                    return {};
                return data;
            }
            std::optional<PreferenceSnapshot>
            savePreferences(std::uint64_t revision, const PreferenceSnapshot& next) override {
                if (revision != data.preferenceRevision)
                    return {};
                data = next;
                return data;
            }
        };
        auto catalog = std::make_unique<Catalog>();
        auto preferences = std::make_unique<Preferences>(*catalog);
        DesktopRequests sdk([] { return true; },
                            std::make_unique<OfflineCatalog>(std::move(catalog)), {}, {}, {},
                            std::move(preferences));
        const auto before = session::snapshot(sdk);
        const auto instance = before.sdkInstanceId;
        QVERIFY(before.preferences && before.preferences->preferenceRevision == 1);
        const auto preview = session::read<ImportPreview>(
            sdk, PreviewImport{QueryId{1}, instance, "test.invalid", 80, "User node"});
        QVERIFY(session::submit(sdk, {instance, RequestId{1},
                                      UpdateDesktopPreferences{1, DesktopLanguage::English}})
                    .accepted());
        QTRY_VERIFY(session::result(sdk, instance, 1).status == RequestStatus::succeeded);
        const auto changed = session::snapshot(sdk);
        QVERIFY(changed.preferences && changed.preferences->preferenceRevision == 2 &&
                changed.preferences->language == DesktopLanguage::English);
        QVERIFY(changed.runtimeRevision == before.runtimeRevision &&
                changed.catalogRevision == before.catalogRevision && changed.nodeGroups.empty());
        // 新方法与目录版本分离，在途批次沿用旧方法。原令牌仍可以核销。
        QVERIFY(session::submit(sdk, {instance, RequestId{2},
                                      UpdateDesktopPreferences{2, DesktopProbeMethod::Icmp}})
                    .accepted());
        QTRY_VERIFY(session::result(sdk, instance, 2).status == RequestStatus::succeeded);
        const auto chosen = session::snapshot(sdk);
        QVERIFY(chosen.preferences && chosen.preferences->preferenceRevision == 3 &&
                chosen.preferences->language == DesktopLanguage::English &&
                chosen.preferences->probeMethod == DesktopProbeMethod::Icmp);
        QVERIFY(session::submit(sdk, {instance, RequestId{3},
                                      CommitImport{preview.token, before.catalogRevision,
                                                   before.runtimeRevision}})
                    .accepted());
        QTRY_VERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        const auto after = session::snapshot(sdk);
        QVERIFY(after.preferences == chosen.preferences && after.eventSequence == 3);
        QVERIFY(after.nodeGroups.size() == 1 && after.nodeGroups.front().nodes.size() == 1 &&
                after.nodeGroups.front().nodes.front().displayName == preview.name);
    }

    void cancellingByRequestIdSeparatesMeasurementAndRefreshBatches_data() {
        QTest::addColumn<bool>("cancelRefresh");
        QTest::newRow("cancel-refresh") << true;
        QTest::newRow("cancel-measurement") << false;
    }

    void cancellingByRequestIdSeparatesMeasurementAndRefreshBatches() {
        using namespace nuclearboat::contract;
        QFETCH(bool, cancelRefresh);
        struct Gate {
            std::mutex mutex;
            std::condition_variable_any ready;
            std::atomic_int entered{}, interrupted{};
            bool released{};
            void wait(std::stop_token stop) {
                std::unique_lock lock(mutex);
                ++entered;
                ready.wait_for(lock, stop, std::chrono::seconds(8), [&] { return released; });
                if (stop.stop_requested())
                    ++interrupted;
            }
            void release() {
                std::lock_guard lock(mutex);
                released = true;
                ready.notify_all();
            }
        } probes;
        struct Reader final : RemoteSourceReader {
            Gate sources;
            RemoteReadResult readRemote(const RemoteSource&, std::stop_token stop) override {
                sources.wait(stop);
                if (stop.stop_requested())
                    return RemoteReadFailure::Cancelled;
                return sources.entered.load() == 1
                           ? std::string{"proxies:\n- {name: A2, type: http, server: one.invalid, "
                                         "port: 80}\n"}
                           : std::string{"proxies:\n- {name: B2, type: http, server: two.invalid, "
                                         "port: 81}\n"};
            }
        };
        auto reader = std::make_shared<Reader>();
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data = {{3, 2},
                         {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 81, "B"}},
                         2,
                         {},
                         {{2, "First", 123, {7}}, {3, "Second", 124, {7}}}};
        for (auto& node : evidence.data.nodes)
            node.subscriptionId = node.id;
        ProbeService measure{ProbeMethod::Tcp,
                             [&](const ProbeTask& task, std::stop_token stop) {
                                 probes.wait(stop);
                                 return LatencyResult{task.identity, LatencyStatus::Success, 27};
                             },
                             std::chrono::seconds(10)};
        DesktopRequests sdk(
            [] { return true; },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, reader), {}, {},
            std::move(measure));
        struct Release {
            Gate& measurements;
            Gate& sources;
            ~Release() {
                measurements.release();
                sources.release();
            }
        } release{probes, reader->sources};
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        // 故意复用 batchId。取消命令只能按目标请求 ID 选择在途操作。
        const BatchId batch{11};
        QVERIFY(session::submit(
                    sdk, {instance, RequestId{1},
                          TestNodeLatency{{NodeId{2}, NodeId{3}}, batch, initial.catalogRevision}})
                    .accepted());
        QTRY_COMPARE(probes.entered.load(), 2);
        QVERIFY(session::submit(sdk, {instance, RequestId{2},
                                      RefreshAllNodeSubscriptions{batch, initial.catalogRevision,
                                                                  initial.runtimeRevision}})
                    .accepted());
        QTRY_COMPARE(reader->sources.entered.load(), 1);
        const auto pending = session::snapshot(sdk);
        QCOMPARE(pending.pendingRequestIds.size(), 2u);
        const auto measurement = session::result(sdk, instance, 1);
        const auto refresh = session::result(sdk, instance, 2);
        QVERIFY(measurement.validPending() && refresh.validPending() &&
                measurement.batchId == batch && refresh.batchId == batch &&
                measurement.cancellable && refresh.cancellable &&
                measurement.operationKind == OperationKind::testNodeLatency &&
                refresh.operationKind == OperationKind::refreshAllNodeSubscriptions);
        const auto target = cancelRefresh ? 2u : 1u;
        const auto retained = cancelRefresh ? 1u : 2u;
        QVERIFY(session::submit(sdk, {instance, RequestId{3}, CancelRequest{RequestId{target}}})
                    .accepted());
        QTRY_VERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        const auto cancelled = session::result(sdk, instance, target);
        QVERIFY(cancelled.status == RequestStatus::cancelled &&
                cancelled.eventSequence < session::result(sdk, instance, 3).eventSequence);
        const auto survivor = session::result(sdk, instance, retained);
        QVERIFY(survivor.validPending() && survivor.cancellable);
        QTRY_COMPARE(probes.interrupted.load(), cancelRefresh ? 0 : 2);
        QCOMPARE(reader->sources.interrupted.load(), cancelRefresh ? 1 : 0);
        QCOMPARE(evidence.writes.load(), 0);
        probes.release();
        reader->sources.release();
        QTRY_VERIFY(session::result(sdk, instance, retained).status == RequestStatus::succeeded);
        const auto final = session::snapshot(sdk);
        QVERIFY(final.pendingRequestIds.empty() && !final.connectionEnabled &&
                final.runtimeRevision == initial.runtimeRevision &&
                final.selectedNodeId == NodeId{2});
        QCOMPARE(final.catalogRevision.value, cancelRefresh ? 3u : 5u);
        QCOMPARE(evidence.writes.load(), cancelRefresh ? 0 : 2);
        QCOMPARE(reader->sources.entered.load(), cancelRefresh ? 1 : 2);
        const auto results = session::result(sdk, instance, 2).refreshResults;
        QCOMPARE(results.size(), 2u);
        QVERIFY(results[0].refreshStatus ==
                    (cancelRefresh ? RefreshStatus::cancelled : RefreshStatus::succeeded) &&
                results[1].refreshStatus ==
                    (cancelRefresh ? RefreshStatus::skipped : RefreshStatus::succeeded));
        for (const auto& group : final.nodeGroups) {
            const auto& node = group.nodes.front();
            QVERIFY(!node.measurementFailure);
            if (cancelRefresh)
                QVERIFY(node.latencyMilliseconds == 27);
            else
                QVERIFY(!node.latencyMilliseconds && group.updatedAtUtc > 124);
        }
    }

    void offlineRefreshRejectsLateMeasurementOfTheRetainedNode() {
        using namespace nuclearboat::contract;
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data = {
            {2, 2}, {{2, "one.invalid", 80, "A", true}}, 2, {}, {{2, "Existing", 123, {7}}}};
        evidence.data.nodes.front().subscriptionId = 2;
        auto reader = std::make_shared<BatchReader>();
        reader->refreshing = true;
        std::promise<bool> started, drained;
        std::promise<void> release;
        const auto gate = release.get_future().share();
        std::atomic_bool returned{}, cancelled{};
        ProbeService probe{ProbeMethod::Tcp, [&](const ProbeTask& task, std::stop_token stop) {
                               started.set_value(
                                   task.identity.catalogRevision == 2 && task.target.nodeId == 2 &&
                                   task.target.host == "one.invalid" && task.target.port == 80);
                               // 模拟已进入系统调用的探针。撤销后也可能晚到一次成功响应。
                               (void)gate.wait_until(task.deadline);
                               cancelled = stop.stop_requested();
                               returned = true;
                               return LatencyResult{task.identity, LatencyStatus::Success, 47};
                           }};
        DesktopRequests sdk(
            [] { return true; },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, reader), {}, {},
            std::move(probe));
        // 断言提前退出时，先销毁 promise 唤醒工作者，再释放 SDK。
        auto resume = std::move(release);
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        QVERIFY(!initial.connectionEnabled && initial.measurementAvailable);
        QVERIFY(session::submit(sdk,
                                {instance, RequestId{1},
                                 TestNodeLatency{{NodeId{2}}, BatchId{1}, initial.catalogRevision}})
                    .accepted());
        QVERIFY(session::await(started));
        QVERIFY(session::submit(sdk,
                                {instance, RequestId{2},
                                 RefreshNodeSubscription{SubscriptionId{2}, initial.catalogRevision,
                                                         initial.runtimeRevision}})
                    .accepted());
        QTRY_VERIFY(session::snapshot(sdk).pendingRequestIds.empty());
        const auto refreshed = session::snapshot(sdk);
        const auto saved = session::result(sdk, instance, 2);
        const auto obsolete = session::result(sdk, instance, 1);
        QVERIFY(!returned.load() && saved.status == RequestStatus::succeeded &&
                obsolete.status == RequestStatus::cancelled &&
                saved.eventSequence < obsolete.eventSequence);
        QVERIFY(refreshed.catalogRevision == CatalogRevision{3} &&
                refreshed.runtimeRevision == initial.runtimeRevision &&
                refreshed.selectedNodeId == NodeId{2} && !refreshed.connectionEnabled);
        const auto& group = refreshed.nodeGroups.front();
        QVERIFY(group.updatedAtUtc > 123 && group.nodes.size() == 3 &&
                group.nodes.front().nodeId == NodeId{2} &&
                group.nodes.front().displayName == "A2" && group.nodes.front().favorite);
        resume.set_value();
        // 退出栅栏须等工作者归还，排除先读快照、迟到样本尚未处理的假阳性。
        sdk.beginDesktopShutdown([&] { drained.set_value(returned.load() && cancelled.load()); });
        QVERIFY(session::await(drained));
        const auto final = session::snapshot(sdk);
        QCOMPARE(final.eventSequence, refreshed.eventSequence);
        QVERIFY(final.catalogRevision == refreshed.catalogRevision && !final.connectionEnabled &&
                final.nodeGroups.front().updatedAtUtc == group.updatedAtUtc);
        for (const auto& node : final.nodeGroups.front().nodes)
            QVERIFY(!node.latencyMilliseconds && !node.measurementFailure);
        QCOMPARE(evidence.writes.load(), 1);
        QCOMPARE(reader->reads.load(), 1);
    }

    void shutdownWaitsForCancelledMeasurementToReleaseItsResources() {
        using namespace nuclearboat::contract;
        using namespace std::chrono_literals;
        std::promise<bool> started, released;
        std::atomic_bool finished{};
        DesktopRequests sdk([] { return true; }, session::catalog(), {}, {},
                            {ProbeMethod::Http, [&](const ProbeTask& task, std::stop_token stop) {
                                 started.set_value(true);
                                 while (!stop.stop_requested() &&
                                        std::chrono::steady_clock::now() < task.deadline)
                                     std::this_thread::sleep_for(1ms);
                                 finished = stop.stop_requested();
                                 return LatencyResult{task.identity, LatencyStatus::Success, 25};
                             }});
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, {instance, RequestId{32},
                                      TestNodeLatency{{NodeId{2}}, BatchId{3}, CatalogRevision{2}}})
                    .accepted());
        QVERIFY(session::await(started));
        sdk.beginDesktopShutdown([&] { released.set_value(finished.load()); });
        QVERIFY(session::await(released));
        const auto final = session::snapshot(sdk);
        QVERIFY(final.eventSequence == 1 &&
                final.recentRequestResults.back().status == RequestStatus::cancelled);
        QVERIFY(!final.nodeGroups.front().nodes.front().latencyMilliseconds);
    }

    void publicationFailure_data() {
        QTest::addColumn<int>("failBefore");
        QTest::newRow("before") << 1;
        QTest::newRow("after") << 0;
        QTest::newRow("exhausted") << 2;
    }

    void publicationFailure() {
        using namespace nuclearboat::contract;
        using namespace std::chrono_literals;
        QFETCH(int, failBefore);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        std::atomic_int stops{}, attempts{}, starts{};
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            std::make_unique<OfflineCatalog>(std::move(store)),
            [&](const SessionStartRequest&) {
                ++starts;
                return false;
            },
            [&](CatalogPublicationStage point) {
                if (point == CatalogPublicationStage::beforePublish) {
                    if (++attempts <= failBefore)
                        throw std::runtime_error("interrupt before");
                } else if (!failBefore) {
                    throw std::runtime_error("lost ack");
                }
            });
        const auto original = session::snapshot(sdk);
        const auto instance = original.sdkInstanceId;
        const DesktopCommand select{instance, RequestId{1},
                                    SelectNode{NodeId{3}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, select).accepted());
        if (failBefore) {
            QVERIFY(evidence.inspecting.get_future().wait_for(3s) == std::future_status::ready);
            const auto waiting = session::snapshot(sdk);
            QVERIFY(waiting.selectedNodeId == NodeId{2} && waiting.eventSequence == 0);
            auto pending = session::result(sdk, instance, 1);
            QVERIFY(pending.status == RequestStatus::pending && !pending.cancellable);
            QVERIFY(!session::submit(sdk, {instance, RequestId{2}, select.payload}).accepted());
            QVERIFY(session::submit(sdk, session::stop(instance, 3)).accepted());
            QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
            QCOMPARE(stops.load(), 1);
            evidence.resume.set_value();
        }
        QTRY_VERIFY(session::snapshot(sdk).selectedNodeId == NodeId{3});
        const auto published = session::snapshot(sdk);
        QVERIFY(published.catalogAvailable && published.pendingRequestIds.empty());
        QVERIFY(!published.activeNodeId && !published.connectionEnabled &&
                !published.runtimeGeneration);
        QCOMPARE(published.catalogRevision.value, 12u);
        QCOMPARE(published.runtimeRevision.value, 8u);
        QCOMPARE(published.eventSequence, static_cast<std::uint64_t>(1 + failBefore));
        const auto target = session::result(sdk, instance, 1);
        if (failBefore == 2) {
            QVERIFY(target.status == RequestStatus::failed && target.error &&
                    target.error->code == "RUNTIME.UNCONFIRMED");
            QVERIFY(published.catalogVerification &&
                    published.catalogVerification->status == CatalogCommitStatus::committed);
        } else {
            QVERIFY(target.status == RequestStatus::succeeded &&
                    target.eventSequence == published.eventSequence);
        }
        QVERIFY(session::submit(sdk, select).accepted());
        QCOMPARE(session::snapshot(sdk).eventSequence, published.eventSequence);
        QCOMPARE(evidence.writes.load(), 1);
        QCOMPARE(evidence.reads.load(), failBefore);
        QCOMPARE(starts.load(), 0);
        QVERIFY(
            session::submit(sdk, {instance, RequestId{4},
                                  SelectNode{NodeId{2}, CatalogRevision{12}, RuntimeRevision{8}}})
                .accepted());
        QTRY_VERIFY(session::snapshot(sdk).selectedNodeId == NodeId{2});
        QCOMPARE(evidence.writes.load(), 2);
    }

    void defaultProfileNeedsAnIndependentConfirmedRestore_data() {
        QTest::addColumn<bool>("lost");
        QTest::addColumn<bool>("committed");
        QTest::newRow("repair-before-publication") << false << true;
        QTest::newRow("unknown-committed") << true << true;
        QTest::newRow("unknown-not-committed") << true << false;
    }

    void defaultProfileNeedsAnIndependentConfirmedRestore() {
        using namespace nuclearboat::contract;
        QFETCH(bool, lost);
        QFETCH(bool, committed);
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data = {{4, 2},
                         {{2, "one.invalid", 80, "A", true}},
                         2,
                         {{3, "Work.conf", "DOMAIN,edge.invalid,DIRECT\nMATCH,PROXY", 123},
                          {4, "Home.conf", "MATCH,REJECT", 234}}};
        evidence.loseReceipt = evidence.unrelatedReceipt = lost;
        evidence.committed = committed;
        std::atomic_int attempts{};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, nullptr, &runtime,
                                             &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); },
            [&](CatalogPublicationStage stage) {
                if (!lost && stage == CatalogPublicationStage::beforePublish && ++attempts == 1)
                    throw std::runtime_error("interrupt default publication");
            });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        auto start = session::start(instance, 1);
        std::get<SetConnectionEnabled>(start.payload).catalogRevision = CatalogRevision{4};
        QVERIFY(session::submit(sdk, start).accepted());
        const auto initial = session::afterStart(sdk);
        QVERIFY(initial.connectionEnabled && runtime.routeFor("edge.invalid") == "PROXY");
        const DesktopCommand set{
            instance, RequestId{2},
            SetDefaultRoutingProfile{3, initial.catalogRevision, initial.runtimeRevision}};
        QVERIFY(session::submit(sdk, set).accepted());
        session::await(evidence.inspecting);
        const auto blocked = session::snapshot(sdk);
        QVERIFY(blocked.activeRoutingProfileId == 1 && blocked.defaultRoutingProfileId == 1 &&
                blocked.catalogRevision == initial.catalogRevision &&
                blocked.runtimeRevision == initial.runtimeRevision && evidence.saved &&
                (evidence.saved->proposed == CatalogVersions{5, 2}));
        if (lost)
            QVERIFY(!blocked.catalogAvailable && blocked.catalogVerification &&
                    blocked.catalogVerification->status == CatalogCommitStatus::checking);
        evidence.resume.set_value();
        QTRY_VERIFY(session::snapshot(sdk).catalogAvailable &&
                    session::snapshot(sdk).pendingRequestIds.empty());
        const auto changed = session::snapshot(sdk);
        const auto original = session::result(sdk, instance, 2);
        QVERIFY(original.operationKind == OperationKind::setDefaultRoutingProfile &&
                original.targetProfileId == 3 &&
                original.status == (lost ? RequestStatus::failed : RequestStatus::succeeded));
        QCOMPARE(changed.defaultRoutingProfileId, committed ? 3u : 1u);
        QCOMPARE(changed.catalogRevision.value, committed ? 5u : 4u);
        QVERIFY(changed.activeRoutingProfileId == 1 &&
                changed.runtimeRevision == initial.runtimeRevision &&
                changed.routingProfiles == initial.routingProfiles &&
                changed.activeNodeId == NodeId{2} &&
                changed.runtimeGeneration == initial.runtimeGeneration &&
                evidence.data.defaultProfileId == changed.defaultRoutingProfileId &&
                evidence.writes.load() == 1 && !runtime.reloadWrites.load() &&
                !runtime.reloadReads.load() && runtime.loadedRevision.load() == 4 &&
                runtime.routeFor("edge.invalid") == "PROXY");
        QCOMPARE(evidence.checks.size(), lost ? 2u : 1u);
        for (const auto& id : evidence.checks)
            QVERIFY(id == evidence.saved->changeId);
        QVERIFY(session::submit(sdk, set).accepted());
        QCOMPARE(session::result(sdk, instance, 2).eventSequence, original.eventSequence);
        if (committed) {
            evidence.loseReceipt = false;
            const auto restore = [&](std::uint64_t request, std::uint64_t profile,
                                     CatalogRevision revision) {
                return session::submit(sdk, {instance, RequestId{request},
                                             ActivateRoutingProfile{profile, revision,
                                                                    initial.runtimeRevision, true}})
                    .accepted();
            };
            QVERIFY(!restore(3, 3, initial.catalogRevision));
            QVERIFY(!restore(4, 4, changed.catalogRevision));
            QVERIFY(!runtime.reloadWrites.load() && evidence.writes.load() == 1);
            runtime.failRouteProbe = true;
            QVERIFY(restore(5, 3, changed.catalogRevision));
            QTRY_VERIFY(session::result(sdk, instance, 5).status == RequestStatus::failed);
            const auto rejected = session::snapshot(sdk);
            QVERIFY(rejected.defaultRoutingProfileId == 3 && rejected.activeRoutingProfileId == 1 &&
                    runtime.loadedRevision.load() == 4 &&
                    runtime.routeFor("edge.invalid") == "PROXY" &&
                    runtime.reloadWrites.load() == 2 && evidence.writes.load() == 1);
            QVERIFY(restore(6, 3, changed.catalogRevision));
            QTRY_VERIFY(session::result(sdk, instance, 6).status == RequestStatus::succeeded);
            const auto restored = session::snapshot(sdk);
            QVERIFY(restored.defaultRoutingProfileId == 3 && restored.activeRoutingProfileId == 3 &&
                    restored.runtimeRevision.value == 3 &&
                    restored.catalogRevision == changed.catalogRevision &&
                    restored.routingProfiles == initial.routingProfiles &&
                    evidence.writes.load() == 2 && runtime.reloadWrites.load() == 3 &&
                    runtime.loadedRevision.load() == 5 &&
                    runtime.routeFor("edge.invalid") == "DIRECT");
        }
        QVERIFY(session::submit(sdk, session::stop(instance, 7)).accepted());
        QTRY_VERIFY(runtime.idle());
    }

    void activatingProfileAndAppendingOnlineRetainOneConfirmedService() {
        using namespace nuclearboat::contract;
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data = {{3, 2},
                         {{2, "one.invalid", 80, "A", true}},
                         2,
                         {{3, "Work.conf", "DOMAIN,edge.invalid,DIRECT\r\nMATCH,PROXY\n", 123}}};
        std::atomic_int publications{};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, nullptr, &runtime,
                                             &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); },
            [&](CatalogPublicationStage stage) {
                if (stage == CatalogPublicationStage::afterPublish && ++publications == 1)
                    throw std::runtime_error("interrupt after activation was published");
            });
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        const auto details = session::read<RoutingProfileDetails>(
            sdk, GetRoutingProfile{QueryId{90}, instance, 3, initial.catalogRevision});
        QVERIFY((details.rules ==
                 std::vector<std::string>{"DOMAIN,edge.invalid,DIRECT", "MATCH,PROXY"}));
        auto start = session::start(instance, 1);
        std::get<SetConnectionEnabled>(start.payload).catalogRevision = initial.catalogRevision;
        QVERIFY(session::submit(sdk, start).accepted());
        const auto running = session::afterStart(sdk);
        QVERIFY(running.connectionEnabled && runtime.routeFor("edge.invalid") == "PROXY");
        const DesktopCommand activate{
            instance, RequestId{2},
            ActivateRoutingProfile{3, running.catalogRevision, running.runtimeRevision}};
        QVERIFY(session::submit(sdk, activate).accepted());
        QTRY_VERIFY(session::result(sdk, instance, 2).status == RequestStatus::succeeded);
        const auto original = session::result(sdk, instance, 2);
        const auto active = session::snapshot(sdk);
        QVERIFY(active.activeRoutingProfileId == 3 && active.defaultRoutingProfileId == 1 &&
                active.catalogRevision == running.catalogRevision &&
                active.runtimeRevision.value == 3 && active.activeNodeId == running.activeNodeId &&
                active.selectedNodeId == running.selectedNodeId &&
                runtime.routeFor("edge.invalid") == "DIRECT" &&
                runtime.routeFor("other.invalid") == "PROXY");
        QVERIFY(session::submit(sdk, activate).accepted());
        QCOMPARE(session::result(sdk, instance, 2).eventSequence, original.eventSequence);
        QVERIFY(evidence.writes.load() == 1 && !evidence.reads.load() && publications.load() == 1);
        const auto preview = session::read<ImportPreview>(
            sdk, PreviewImport{QueryId{91}, instance, "two.invalid", 81, "B"});
        QVERIFY(session::submit(sdk, {instance, RequestId{3},
                                      CommitImport{preview.token, active.catalogRevision,
                                                   active.runtimeRevision}})
                    .accepted());
        QTRY_VERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        const auto appended = session::snapshot(sdk);
        QVERIFY(appended.activeRoutingProfileId == 3 && appended.defaultRoutingProfileId == 1 &&
                appended.runtimeRevision == active.runtimeRevision &&
                appended.catalogRevision.value == 4 &&
                appended.runtimeGeneration == running.runtimeGeneration &&
                appended.routingProfiles == initial.routingProfiles &&
                evidence.data.activeProfileId == 3 &&
                runtime.routeFor("edge.invalid") == "DIRECT" && runtime.loadedMembers.load() == 2 &&
                runtime.reloadWrites.load() == 2 && runtime.acquisitions.load() == 1 &&
                publications.load() == 2 && evidence.writes.load() == 2);
        QVERIFY(session::submit(sdk, session::stop(instance, 4)).accepted());
        QTRY_VERIFY(runtime.idle());
    }

    void onlineHttpReloadReleasesOnlyAfterRuntimeWriteAndCommitAreResolved_data() {
        QTest::addColumn<bool>("readback");
        QTest::addColumn<bool>("writing");
        QTest::addColumn<bool>("lost");
        QTest::addColumn<bool>("committed");
        QTest::addColumn<bool>("stopping");
        QTest::addColumn<bool>("subscription");
        QTest::addColumn<bool>("cancelling");
        QTest::addColumn<bool>("refresh");
        QTest::addColumn<bool>("activation");
        QTest::addColumn<bool>("mode");
        for (int kind : {0, 1, 2, 3, 4}) {
            const bool subscription = kind == 1 || kind == 2;
            const bool refresh = kind == 2;
            const bool activation = kind == 3;
            const bool mode = kind == 4;
            const char* prefix = mode           ? "mode-"
                                 : activation   ? "activation-"
                                 : refresh      ? "refresh-"
                                 : subscription ? "subscription-"
                                                : "";
            const auto row = [=](const char* name, bool readback, bool writing, bool lost,
                                 bool committed, bool stopping, bool cancelling = false) {
                QTest::addRow("%s%s", prefix, name)
                    << readback << writing << lost << committed << stopping << subscription
                    << cancelling << refresh << activation << mode;
            };
            row("stop-before-readback", true, false, false, false, true);
            row("stop-in-commit", false, true, false, true, true);
            row("stop-before-publication", false, false, false, true, true);
            row("lost-committed", false, false, true, true, false);
            row("lost-not-committed", false, false, true, false, false);
            row("stop-lost-committed", false, false, true, true, true);
            row("stop-lost-not-committed", false, false, true, false, true);
            if (subscription || activation || mode) {
                row("cancel-before-readback", true, false, false, false, false, true);
                row("cancel-in-commit", false, true, false, true, false, true);
            }
        }
    }

    void onlineHttpReloadReleasesOnlyAfterRuntimeWriteAndCommitAreResolved() {
        using namespace nuclearboat::contract;
        QFETCH(bool, readback);
        QFETCH(bool, writing);
        QFETCH(bool, lost);
        QFETCH(bool, committed);
        QFETCH(bool, stopping);
        QFETCH(bool, subscription);
        QFETCH(bool, cancelling);
        QFETCH(bool, refresh);
        QFETCH(bool, activation);
        QFETCH(bool, mode);
        const bool runtimeChange = activation || mode;
        const bool beforePublication = !readback && !writing && !lost;
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.pauseReloadReadback = readback;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data = {{2, 2}, {{2, "one.invalid", 80, "A"}}, 2};
        auto reader = std::make_shared<BatchReader>();
        reader->refreshing = refresh;
        if (runtimeChange) {
            evidence.data.versions.catalogRevision = 3;
            evidence.data.profiles = {
                {3, "Work.conf", "DOMAIN,edge.invalid,DIRECT\nMATCH,PROXY", 123}};
            if (mode) {
                evidence.data.activeProfileId = 3;
                runtime.initialProfileId = 3;
                runtime.initialRoutingRules = evidence.data.profiles.front().rules;
            }
        }
        if (subscription) {
            evidence.data.nodes.front().subscriptionId = 2;
            evidence.data.nodes.front().favorite = refresh;
            evidence.data.subscriptions = {{2, "Existing", 123, {7}}};
        }
        evidence.pauseWrite = writing;
        evidence.loseReceipt = lost;
        evidence.committed = committed;
        std::atomic_int attempts{}, publications{};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr,
                                             subscription ? reader : nullptr, &runtime, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); },
            [&](CatalogPublicationStage point) {
                if (point == CatalogPublicationStage::afterPublish)
                    ++publications;
                else if (++attempts == 1 && beforePublication)
                    throw std::runtime_error("interrupt before reload publication");
            });
        const auto loaded = session::snapshot(sdk);
        const auto instance = loaded.sdkInstanceId;
        auto start = session::start(instance, 1);
        std::get<SetConnectionEnabled>(start.payload).catalogRevision = loaded.catalogRevision;
        QVERIFY(session::submit(sdk, start).accepted());
        const auto initial = session::afterStart(sdk);
        QVERIFY(initial.connectionEnabled && initial.runtimeGeneration);
        const auto old = runtime.openRequest();
        DesktopCommand change{instance, RequestId{2},
                              RefreshNodeSubscription{SubscriptionId{2}, initial.catalogRevision,
                                                      initial.runtimeRevision}};
        if (mode) {
            QVERIFY(initial.routeMode == RouteMode::profile &&
                    initial.activeRoutingProfileId == 3 &&
                    runtime.routeFor("edge.invalid") == "DIRECT" &&
                    !runtime.requestFor("edge.invalid"));
            change.payload =
                SetRouteMode{RouteMode::proxy, initial.catalogRevision, initial.runtimeRevision};
        } else if (activation) {
            QVERIFY(initial.activeRoutingProfileId == 1 &&
                    runtime.routeFor("edge.invalid") == "PROXY");
            change.payload =
                ActivateRoutingProfile{3, initial.catalogRevision, initial.runtimeRevision};
        } else if (!refresh) {
            PreviewImport query{QueryId{88}, instance};
            if (subscription)
                query.source =
                    SubscriptionSource{"Next", "https://fixture.invalid/list", "agent", ""};
            else
                query = PreviewImport{QueryId{88}, instance, "two.invalid", 81, "B"};
            const auto preview = session::read<ImportPreview>(sdk, query);
            QVERIFY(!subscription ||
                    (preview.validSubscription() && preview.subscription->nodeCount == 2));
            const auto token = subscription ? preview.subscription->token : preview.token;
            change.payload = CommitImport{
                token,       initial.catalogRevision, initial.runtimeRevision, false, false,
                subscription};
        }
        QVERIFY(session::submit(sdk, change).accepted());
        if (readback) {
            QTRY_VERIFY(runtime.reloadWaiting.load());
        } else {
            session::await(evidence.inspecting);
        }
        const auto waiting = session::snapshot(sdk);
        QVERIFY(waiting.catalogRevision == initial.catalogRevision &&
                waiting.runtimeRevision == initial.runtimeRevision &&
                waiting.activeNodeId == NodeId{2} && waiting.selectedNodeId == NodeId{2} &&
                waiting.runtimeGeneration == initial.runtimeGeneration);
        QCOMPARE(runtime.reloadWrites.load(), 1u);
        QCOMPARE(runtime.loadedMembers.load(), runtimeChange ? 1u : subscription ? 3u : 2u);
        if (mode)
            QVERIFY(waiting.routeMode == RouteMode::profile &&
                    waiting.activeRoutingProfileId == 3 &&
                    runtime.routeMode.load() == ControlMode::Global &&
                    runtime.requestFor("edge.invalid") == 2);
        if (activation)
            QVERIFY(waiting.activeRoutingProfileId == 1 && runtime.activeProfileId.load() == 3 &&
                    runtime.routeFor("edge.invalid") == "DIRECT");
        QCOMPARE(runtime.request(), 2u);
        QCOMPARE(old.request(), 2u);
        QCOMPARE(evidence.writes.load(), readback ? 0 : 1);
        QCOMPARE(publications.load(), 0);
        if (lost) {
            QVERIFY(!waiting.catalogAvailable && waiting.catalogVerification &&
                    waiting.catalogVerification->status == CatalogCommitStatus::checking);
            const auto failure = session::result(sdk, instance, 2);
            QVERIFY(failure.status == RequestStatus::failed && failure.error &&
                    failure.error->code == "RUNTIME.UNCONFIRMED");
        }
        if (cancelling)
            QVERIFY(session::submit(sdk, {instance, RequestId{4}, CancelRequest{RequestId{2}}})
                        .accepted());
        if (stopping) {
            QVERIFY(session::submit(sdk, session::stop(instance, 3)).accepted());
            // 仅发布恢复不再持有控制写资格。落盘和可能补偿的核查仍须交回资格。
            if (writing || lost) {
                QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::pending);
                QCOMPARE(runtime.stops.load(), 0u);
            }
            if (beforePublication)
                QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        }
        if (!readback)
            evidence.resume.set_value();
        QTRY_VERIFY(session::snapshot(sdk).pendingRequestIds.empty() &&
                    session::snapshot(sdk).catalogAvailable);
        const auto settled = session::snapshot(sdk);
        const auto original = session::result(sdk, instance, 2);
        const auto status = readback ? RequestStatus::cancelled
                                     : (lost ? RequestStatus::failed : RequestStatus::succeeded);
        QVERIFY(original.status == status);
        QVERIFY(settled.selectedNodeId == NodeId{2});
        QCOMPARE(settled.runtimeRevision.value, runtimeChange && committed ? 3u : 2u);
        QCOMPARE(settled.catalogRevision.value, runtimeChange || committed ? 3u : 2u);
        QCOMPARE(settled.nodeGroups.size(), subscription && !refresh && committed ? 2u : 1u);
        if (runtimeChange) {
            if (mode) {
                QVERIFY(original.operationKind == OperationKind::setRouteMode &&
                        original.targetRouteMode == RouteMode::proxy && !original.targetProfileId &&
                        settled.routeMode == (committed ? RouteMode::proxy : RouteMode::profile) &&
                        evidence.data.routeMode ==
                            (committed ? ControlMode::Global : ControlMode::Rule));
            } else
                QVERIFY(original.operationKind == OperationKind::activateRoutingProfile &&
                        original.targetProfileId == 3);
            QVERIFY(settled.routingProfiles == initial.routingProfiles &&
                    settled.defaultRoutingProfileId == 1 &&
                    settled.activeRoutingProfileId == (mode || committed ? 3u : 1u) &&
                    evidence.data.activeProfileId == settled.activeRoutingProfileId);
            if (!readback) {
                QVERIFY(evidence.saved && !evidence.saved->changeId.empty() &&
                        (evidence.saved->expected == CatalogVersions{3, 2}) &&
                        (evidence.saved->proposed == CatalogVersions{3, 3}));
                for (const auto& checked : evidence.checks)
                    QVERIFY(checked == evidence.saved->changeId);
            }
        } else if (refresh) {
            const auto& group = settled.nodeGroups.front();
            QVERIFY(group.groupId == GroupId{2} && group.displayName == "Existing");
            QCOMPARE(group.nodes.size(), committed ? 3u : 1u);
            QVERIFY(group.nodes.front().favorite && group.nodes.front().nodeId == NodeId{2} &&
                    group.nodes.front().displayName == (committed ? "A2" : "A"));
            QCOMPARE(group.updatedAtUtc, evidence.data.subscriptions.front().updatedAtUtc);
            QCOMPARE(group.updatedAtUtc > 123, committed);
            QVERIFY(original.targetSubscriptionId == SubscriptionId{2} &&
                    original.refreshResults.size() == 1 &&
                    original.refreshResults.front().subscriptionId == SubscriptionId{2});
        } else if (subscription) {
            const auto& first = settled.nodeGroups.front();
            QVERIFY(first.groupId == GroupId{2} && first.updatedAtUtc == 123 &&
                    first.displayName == "Existing");
            if (committed) {
                const auto& last = settled.nodeGroups.back();
                QVERIFY(last.groupId == GroupId{3} && last.displayName == "Next" &&
                        last.nodes.size() == 2 && last.updatedAtUtc &&
                        last.updatedAtUtc == evidence.data.subscriptions.back().updatedAtUtc);
            }
        } else
            QCOMPARE(settled.nodeGroups.front().nodes.size(), committed ? 2u : 1u);
        if (cancelling) {
            const auto cancellation = session::result(sdk, instance, 4);
            QVERIFY(cancellation.status ==
                    (committed ? RequestStatus::failed : RequestStatus::succeeded));
            QVERIFY(cancellation.eventSequence > original.eventSequence);
        }
        QCOMPARE(evidence.writes.load(), readback ? 0 : 1);
        QCOMPARE(runtime.reloadWrites.load(), !committed && !stopping ? 2u : 1u);
        QCOMPARE(publications.load(), committed && !lost ? 1 : 0);
        if (lost) {
            QVERIFY(settled.catalogVerification &&
                    settled.catalogVerification->status ==
                        (committed ? CatalogCommitStatus::committed
                                   : CatalogCommitStatus::notCommitted));
            QCOMPARE(evidence.reads.load(), 2);
        }
        QVERIFY(session::submit(sdk, change).accepted());
        QVERIFY(session::result(sdk, instance, 2).eventSequence == original.eventSequence);
        QCOMPARE(runtime.reloadPreflights.load(), 1u);
        QCOMPARE(reader->reads.load(), subscription ? 1 : 0);
        QCOMPARE(evidence.seals.load(), subscription && !refresh ? 1 : 0);
        QCOMPARE(evidence.opened.load(), refresh ? 1 : 0);
        if (!stopping) {
            QCOMPARE(runtime.request(), 2u);
            QCOMPARE(old.request(), 2u);
            QCOMPARE(runtime.loadedMembers.load(),
                     !runtimeChange && committed ? (subscription ? 3u : 2u) : 1u);
            QCOMPARE(runtime.loadedRevision.load(), runtimeChange || committed ? 3u : 2u);
            if (mode)
                QVERIFY(runtime.routeMode.load() == evidence.data.routeMode &&
                        runtime.requestFor("edge.invalid") == (committed ? 2u : 0u));
            if (activation)
                QVERIFY(runtime.routeFor("edge.invalid") == (committed ? "DIRECT" : "PROXY"));
            QVERIFY(session::submit(sdk, session::stop(instance, 3)).accepted());
        }
        QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        const auto offline = session::snapshot(sdk);
        QVERIFY(!offline.runtimeGeneration && !offline.activeNodeId && !offline.connectionEnabled);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QCOMPARE(old.request(), 0u);
        QVERIFY(runtime.idle());
        if (mode) {
            // 断开已清除执行者模式。重新连接必须按 M27 确认后的模式重新启动。
            start.requestId = RequestId{5};
            std::get<SetConnectionEnabled>(start.payload).runtimeRevision = offline.runtimeRevision;
            QVERIFY(session::submit(sdk, start).accepted());
            const auto resumed = session::afterStart(sdk);
            QVERIFY(resumed.connectionEnabled &&
                    resumed.runtimeGeneration != initial.runtimeGeneration &&
                    resumed.routeMode == settled.routeMode &&
                    runtime.routeMode.load() == evidence.data.routeMode &&
                    runtime.requestFor("edge.invalid") == (committed ? 2u : 0u));
            QVERIFY(session::submit(sdk, session::stop(instance, 6)).accepted());
            QVERIFY(session::result(sdk, instance, 6).status == RequestStatus::succeeded &&
                    runtime.idle());
        }
    }

    void deleteSubscriptionReconcilesOnceWithoutRestartingTheSession_data() {
        QTest::addColumn<bool>("selected");
        QTest::addColumn<bool>("committed");
        QTest::newRow("selected-committed") << true << true;
        QTest::newRow("selected-refused") << true << false;
        QTest::newRow("unrelated-committed") << false << true;
        QTest::newRow("unrelated-refused") << false << false;
    }

    void deleteSubscriptionReconcilesOnceWithoutRestartingTheSession() {
        using namespace nuclearboat::contract;
        QFETCH(bool, selected);
        QFETCH(bool, committed);
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.loseReceipt = evidence.unrelatedReceipt = true;
        evidence.committed = committed;
        evidence.data.versions = {3, 2};
        evidence.data.subscriptions = {{2, "Selected", 123, {7}}, {3, "Other", 124, {7}}};
        evidence.data.nodes.front().subscriptionId = 2;
        evidence.data.nodes.back().subscriptionId = 3;
        const auto before = evidence.data;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, nullptr, &runtime,
                                             &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto loaded = session::snapshot(sdk);
        const auto instance = loaded.sdkInstanceId;
        auto start = session::start(instance, 1);
        std::get<SetConnectionEnabled>(start.payload).catalogRevision = loaded.catalogRevision;
        QVERIFY(session::submit(sdk, start).accepted());
        const auto initial = session::afterStart(sdk);
        QVERIFY(initial.connectionEnabled && initial.runtimeGeneration);
        const SubscriptionId group{selected ? 2u : 3u};
        const NodeRemovalConfirmation proof{group,
                                            initial.catalogRevision,
                                            initial.runtimeRevision,
                                            initial.runtimeGeneration,
                                            initial.selectedNodeId,
                                            initial.activeNodeId};
        const DesktopCommand remove{
            instance, RequestId{2},
            DeleteNodeSubscription{group, initial.catalogRevision, initial.runtimeRevision, proof}};
        QVERIFY(session::submit(sdk, remove).accepted());
        session::await(evidence.inspecting);
        const auto waiting = session::snapshot(sdk);
        const auto original = session::result(sdk, instance, 2);
        QVERIFY(!waiting.catalogAvailable && waiting.catalogVerification &&
                waiting.catalogVerification->status == CatalogCommitStatus::checking);
        QVERIFY(original.status == RequestStatus::failed && original.error &&
                original.error->code == "RUNTIME.UNCONFIRMED");
        QCOMPARE(runtime.stops.load(), selected ? 1u : 0u);
        QCOMPARE(runtime.reloadWrites.load(), selected ? 0u : 1u);
        QCOMPARE(runtime.request(), selected ? 0u : 2u);
        evidence.resume.set_value();
        QTRY_VERIFY(session::snapshot(sdk).catalogAvailable);
        const auto settled = session::snapshot(sdk);
        QVERIFY(settled.catalogVerification && settled.catalogVerification->status ==
                                                   (committed ? CatalogCommitStatus::committed
                                                              : CatalogCommitStatus::notCommitted));
        QCOMPARE(settled.catalogRevision.value, committed ? 4u : 3u);
        QCOMPARE(settled.runtimeRevision.value, selected && committed ? 3u : 2u);
        QCOMPARE(settled.nodeGroups.size(), committed ? 1u : 2u);
        if (committed)
            QVERIFY(settled.nodeGroups.front().subscriptionId ==
                    SubscriptionId{selected ? 3u : 2u});
        else
            QVERIFY(evidence.data == before);
        if (selected) {
            QVERIFY(!settled.connectionEnabled && !settled.runtimeGeneration &&
                    !settled.activeNodeId && runtime.idle());
            QVERIFY(committed ? !settled.selectedNodeId : settled.selectedNodeId == NodeId{2});
        } else {
            QVERIFY(settled.connectionEnabled &&
                    settled.runtimeGeneration == initial.runtimeGeneration &&
                    settled.selectedNodeId == NodeId{2} && settled.activeNodeId == NodeId{2});
            QCOMPARE(runtime.loadedMembers.load(), committed ? 1u : 2u);
            QCOMPARE(runtime.reloadWrites.load(), committed ? 1u : 2u);
            QVERIFY(session::submit(sdk, session::stop(instance, 3)).accepted());
            QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        }
        QVERIFY(session::submit(sdk, remove).accepted());
        QVERIFY(session::result(sdk, instance, 2).eventSequence == original.eventSequence);
        QVERIFY(runtime.idle() && runtime.acquisitions.load() == 1 && runtime.stops.load() == 1);
        QVERIFY(evidence.writes.load() == 1 && evidence.saved && evidence.checks.size() == 2 &&
                !evidence.opened.load() && !evidence.seals.load());
        for (const auto& checked : evidence.checks)
            QVERIFY(checked == evidence.saved->changeId);
    }

    void refreshDisconnectUsesOnlyItsOwnReceiptAndWaitsForSafeRelease_data() {
        QTest::addColumn<bool>("committed");
        QTest::addColumn<bool>("lost");
        QTest::addColumn<bool>("stopping");
        QTest::addColumn<int>("publicationFailures");
        QTest::addColumn<bool>("replacement");
        for (bool replacement : {false, true}) {
            const auto row = [&](const char* name, bool committed, bool lost, bool stopping,
                                 int publicationFailures) {
                QTest::addRow("%s%s", replacement ? "replace-" : "", name)
                    << committed << lost << stopping << publicationFailures << replacement;
            };
            row("refused-restore-service", false, false, false, 0);
            row("refused-after-stop", false, false, true, 0);
            row("lost-foreign-receipt-committed", true, true, true, 0);
            row("lost-foreign-receipt-not-committed", false, true, true, 0);
            row("committed-repair-publication", true, false, true, 1);
            row("committed-repair-exhausted", true, false, true, 2);
        }
    }

    void refreshDisconnectUsesOnlyItsOwnReceiptAndWaitsForSafeRelease() {
        using namespace nuclearboat::contract;
        QFETCH(bool, committed);
        QFETCH(bool, lost);
        QFETCH(bool, stopping);
        QFETCH(int, publicationFailures);
        QFETCH(bool, replacement);
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data = {
            {2, 2}, {{2, "one.invalid", 80, "A", true}}, 2, {}, {{2, "Existing", 123, {7}}}};
        evidence.data.nodes.front().subscriptionId = 2;
        const auto previous = evidence.data;
        evidence.pauseWrite = !lost && !publicationFailures;
        evidence.loseReceipt = lost;
        evidence.unrelatedReceipt = lost;
        evidence.committed = committed;
        auto reader = std::make_shared<BatchReader>();
        reader->refreshing = true;
        reader->rejectOriginal = replacement;
        std::atomic_int attempts{};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, reader, &runtime,
                                             &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); },
            [&](CatalogPublicationStage stage) {
                if (stage == CatalogPublicationStage::beforePublish &&
                    ++attempts <= publicationFailures)
                    throw std::runtime_error("interrupt refresh publication");
            });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        const auto initial = session::afterStart(sdk);
        QVERIFY(initial.connectionEnabled && initial.runtimeGeneration);
        const auto old = runtime.openRequest();
        DesktopCommand change{instance, RequestId{2},
                              RefreshNodeSubscription{SubscriptionId{2}, initial.catalogRevision,
                                                      initial.runtimeRevision}};
        if (replacement) {
            // 先让旧址失败，只有新地址的预览可以读取成功。确认后核查不能再次读取。
            auto failed = change;
            failed.requestId = RequestId{6};
            QVERIFY(session::submit(sdk, failed).accepted());
            QTRY_VERIFY(session::result(sdk, instance, 6).status == RequestStatus::failed);
            QVERIFY(session::snapshot(sdk).nodeGroups.front().recoveryAction() ==
                    RecoveryAction::retry);
            PreviewImport query{QueryId{89}, instance};
            query.source =
                SubscriptionReplacement{SubscriptionId{2}, "https://fixture.invalid/new"};
            const auto preview = session::read<ImportPreview>(sdk, query);
            QVERIFY(preview.validSubscription() && preview.subscription->nodeCount == 3 &&
                    (preview.subscription->token.value >> 61) == 7);
            change.payload =
                ReplaceNodeSubscriptionSource{SubscriptionId{2}, preview.subscription->token,
                                              initial.catalogRevision, initial.runtimeRevision};
            QVERIFY(evidence.data == previous && !evidence.writes.load() &&
                    !runtime.reloadWrites.load() && reader->reads.load() == 2);
        }
        QVERIFY(session::submit(sdk, change).accepted());
        session::await(evidence.inspecting);
        const auto waiting = session::snapshot(sdk);
        QVERIFY(waiting.catalogRevision == initial.catalogRevision &&
                waiting.nodeGroups.front().updatedAtUtc == 123 &&
                waiting.runtimeGeneration == initial.runtimeGeneration);
        QVERIFY(evidence.saved && !evidence.saved->changeId.empty());
        const auto write = *evidence.saved;
        QVERIFY(
            (write.expected == CatalogVersions{2, 2} && write.proposed == CatalogVersions{3, 2}));
        QCOMPARE(runtime.loadedRevision.load(), 3u);
        QCOMPARE(runtime.loadedMembers.load(), 3u);
        QCOMPARE(runtime.reloadWrites.load(), 1u);
        QCOMPARE(runtime.request(), 2u);
        if (lost) {
            // 首次给出的反向结论属于其他变更，不能用于回滚或发布。
            QVERIFY(!waiting.catalogAvailable && waiting.catalogVerification &&
                    waiting.catalogVerification->status == CatalogCommitStatus::checking);
            QCOMPARE(evidence.reads.load(), 2);
        }
        if (stopping) {
            runtime.reappearAtInspection = true;
            QVERIFY(session::submit(sdk, session::stop(instance, 3)).accepted());
            const auto stop = session::result(sdk, instance, 3);
            // 发布修复是只读阶段，允许先归还。事务和未知回执仍持有控制写资格。
            QVERIFY(stop.status ==
                    (publicationFailures ? RequestStatus::failed : RequestStatus::pending));
            QCOMPARE(runtime.restores.load(), publicationFailures ? 1u : 0u);
        }
        evidence.resume.set_value();
        QTRY_VERIFY(session::snapshot(sdk).pendingRequestIds.empty() &&
                    session::snapshot(sdk).catalogAvailable);
        const auto settled = session::snapshot(sdk);
        const auto original = session::result(sdk, instance, 2);
        const auto& group = settled.nodeGroups.front();
        if (lost || publicationFailures == 2) {
            QVERIFY(original.status == RequestStatus::failed && original.error &&
                    original.error->code == "RUNTIME.UNCONFIRMED");
            QVERIFY(settled.catalogVerification &&
                    settled.catalogVerification->status ==
                        (committed ? CatalogCommitStatus::committed
                                   : CatalogCommitStatus::notCommitted));
        } else if (!committed) {
            QVERIFY(original.status == RequestStatus::failed && original.error &&
                    original.error->code == "SERVICE.UNAVAILABLE" && !settled.catalogVerification);
        } else {
            QVERIFY(original.status == RequestStatus::succeeded);
        }
        QVERIFY(group.lastRefresh &&
                group.lastRefresh->refreshStatus ==
                    (committed ? RefreshStatus::succeeded : RefreshStatus::failed));
        QVERIFY(settled.selectedNodeId == NodeId{2} &&
                settled.runtimeRevision == initial.runtimeRevision);
        QCOMPARE(settled.catalogRevision.value, committed ? 3u : 2u);
        QCOMPARE(group.updatedAtUtc, evidence.data.subscriptions.front().updatedAtUtc);
        QCOMPARE(group.updatedAtUtc > 123, committed);
        QCOMPARE(group.nodes.size(), committed ? 3u : 1u);
        QVERIFY(group.nodes.front().favorite && group.nodes.front().nodeId == NodeId{2} &&
                group.nodes.front().displayName == (committed ? "A2" : "A"));
        if (!committed)
            QVERIFY(evidence.data == previous);
        if (replacement) {
            QVERIFY(original.operationKind == OperationKind::replaceNodeSubscriptionSource &&
                    original.targetSubscriptionId == SubscriptionId{2});
            QVERIFY(group.recoveryAction() ==
                    (committed ? RecoveryAction::none : RecoveryAction::retry));
            const auto& stored = evidence.data.subscriptions.front();
            QVERIFY(stored.id == 2 && stored.name == "Existing" &&
                    stored.protectedSource ==
                        (committed ? ProtectedAuthentication{21} : ProtectedAuthentication{7}));
            QCOMPARE(evidence.seals.load(), 1);
        }
        QCOMPARE(evidence.checks.size(), static_cast<std::size_t>(lost ? 2 : publicationFailures));
        for (const auto& checked : evidence.checks)
            QVERIFY(checked == write.changeId);
        QVERIFY(evidence.saved == write);
        if (!stopping) {
            QCOMPARE(runtime.loadedRevision.load(), 2u);
            QCOMPARE(runtime.loadedMembers.load(), 1u);
            QCOMPARE(runtime.request(), 2u);
            QCOMPARE(old.request(), 2u);
            QVERIFY(session::submit(sdk, session::stop(instance, 3)).accepted());
            QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        } else {
            const auto blocked = session::result(sdk, instance, 3);
            QVERIFY(blocked.status == RequestStatus::failed && blocked.error &&
                    blocked.error->code == "RUNTIME.UNCONFIRMED");
            QVERIFY(settled.connectionState == ConnectionState::fault &&
                    settled.proxyLeaseState == ProxyLeaseState::unknown &&
                    !settled.connectionEnabled);
            QVERIFY(runtime.endpointReferenced.load() && !runtime.held.load() &&
                    runtime.liveServices.load() == 1 && runtime.liveGuards.load() == 1 &&
                    runtime.httpPort.load() && runtime.controlPort.load());
            QCOMPARE(runtime.request(), 0u);
            QCOMPARE(old.request(), 0u);
            QCOMPARE(runtime.permitDeliveries.load(), 0u);
            QCOMPARE(runtime.loadedRevision.load(), 3u);
            QVERIFY(session::submit(sdk, {instance, RequestId{4}, RetryProxyRelease{}}).accepted());
            QVERIFY(session::result(sdk, instance, 4).status == RequestStatus::failed);
            QCOMPARE(runtime.stops.load(), 0u);
            runtime.endpointReferenced = false;
            QVERIFY(session::submit(sdk, {instance, RequestId{5}, RetryProxyRelease{}}).accepted());
            QVERIFY(session::result(sdk, instance, 5).status == RequestStatus::succeeded);
            QVERIFY(session::result(sdk, instance, 3).eventSequence == blocked.eventSequence);
        }
        QVERIFY(session::submit(sdk, change).accepted());
        QVERIFY(session::result(sdk, instance, 2).eventSequence == original.eventSequence);
        const auto offline = session::snapshot(sdk);
        QVERIFY(offline.connectionState == ConnectionState::off && !offline.runtimeGeneration &&
                !offline.activeNodeId && offline.proxyLeaseState == ProxyLeaseState::none &&
                offline.catalogRevision == settled.catalogRevision &&
                offline.nodeGroups.front().updatedAtUtc == group.updatedAtUtc);
        QCOMPARE(runtime.reloadWrites.load(), stopping ? 1u : 2u);
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QCOMPARE(runtime.permitDeliveries.load(), 1u);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(evidence.writes.load(), 1);
        QCOMPARE(reader->reads.load(), replacement ? 2 : 1);
        QVERIFY(runtime.idle());
    }

    void laterSelectionWaitsForCancelledRefreshToRestoreTheOriginalPlan() {
        using namespace nuclearboat::contract;
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        runtime.pauseReloadReadback = true;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data = {{2, 2},
                         {{2, "one.invalid", 80, "A", true}, {3, "two.invalid", 81, "B"}},
                         2,
                         {},
                         {{2, "Existing", 123, {7}}}};
        for (auto& node : evidence.data.nodes)
            node.subscriptionId = 2;
        auto reader = std::make_shared<BatchReader>();
        reader->refreshing = true;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, reader, &runtime,
                                             &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        const auto initial = session::afterStart(sdk);
        QVERIFY(initial.connectionEnabled && initial.runtimeGeneration);
        const auto old = runtime.openRequest();
        const DesktopCommand refresh{instance, RequestId{2},
                                     RefreshNodeSubscription{SubscriptionId{2},
                                                             initial.catalogRevision,
                                                             initial.runtimeRevision}};
        QVERIFY(session::submit(sdk, refresh).accepted());
        QTRY_VERIFY(runtime.reloadWaiting.load());
        QCOMPARE(runtime.loadedMembers.load(), 3u);
        QCOMPARE(evidence.writes.load(), 0);
        const DesktopCommand change{
            instance, RequestId{3},
            SelectNode{NodeId{3}, initial.catalogRevision, initial.runtimeRevision}};
        QVERIFY(session::submit(sdk, change).accepted());
        QTRY_VERIFY(session::snapshot(sdk).pendingRequestIds.empty());
        const auto first = session::result(sdk, instance, 2);
        const auto second = session::result(sdk, instance, 3);
        QVERIFY(first.status == RequestStatus::cancelled &&
                second.status == RequestStatus::succeeded &&
                first.eventSequence < second.eventSequence);
        const auto settled = session::snapshot(sdk);
        QVERIFY(settled.catalogRevision == initial.catalogRevision &&
                settled.runtimeRevision == RuntimeRevision{3} &&
                settled.runtimeGeneration == initial.runtimeGeneration &&
                settled.activeNodeId == NodeId{3} && settled.selectedNodeId == NodeId{3});
        const auto& group = settled.nodeGroups.front();
        QVERIFY(group.nodes.size() == 2 && group.updatedAtUtc == 123 &&
                group.nodes.front().displayName == "A" && group.nodes.front().favorite);
        QCOMPARE(runtime.loadedMembers.load(), 2u);
        QCOMPARE(runtime.reloadWrites.load(), 2u);
        QCOMPARE(runtime.selectionWrites.load(), 1u);
        QCOMPARE(runtime.request(), 3u);
        QCOMPARE(old.request(), 2u);
        QCOMPARE(evidence.writes.load(), 1);
        QCOMPARE(reader->reads.load(), 1);
        QVERIFY(session::submit(sdk, session::stop(instance, 4)).accepted());
        QTRY_VERIFY(runtime.idle());
    }

    void trafficDemandIsPerSubscriberAndNeverAdvancesReliableEvents() {
        using namespace nuclearboat::contract;
        auto source = std::make_shared<nuclearboat::tests::ControlledTrafficSource>();
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        std::vector<ConnectionRateSample> first, second;
        DesktopRequests sdk(
            [&] { return verified.stop(); }, session::catalog(),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {}, {},
            SessionExecution::immediate, source);
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        auto events = std::make_shared<SessionEvents>();
        auto reliable = sdk.subscribeToDesktopEvents(
            {instance, 0}, [events](DesktopEvent e) { events->append(std::move(e)); });
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        const auto running = session::afterStart(sdk);
        QVERIFY(running.runtimeGeneration);
        const auto generation = *running.runtimeGeneration;
        const auto id = generation.value;
        auto receive = [&](ConnectionRateSample sample) { first.push_back(sample); };
        auto wrongInstance =
            sdk.subscribeToTelemetry({SdkInstanceId{instance.value + 1}, generation}, receive);
        auto wrongGeneration =
            sdk.subscribeToTelemetry({instance, RuntimeGeneration{id + 1}}, receive);
        QCOMPARE(source->subscriptions.load(), 0u);
        QCOMPARE(source->push({id, 1, 0, 0, 0}), 0u);
        QCOMPARE(source->wakeups.load(), 0u);
        auto one = sdk.subscribeToTelemetry({instance, generation}, receive);
        const auto late = source->snapshot();
        QVERIFY(late);
        QCOMPARE(source->push({id, 2, 100, 200, 1000}), 1u);
        QVERIFY(first.size() == 1 && !first.back().rates);
        auto two = sdk.subscribeToTelemetry(
            {instance, generation}, [&](ConnectionRateSample sample) { second.push_back(sample); });
        QCOMPARE(source->active.load(), 2u);
        QCOMPARE(source->push({id, 3, 150, 300, 1500}), 2u);
        QVERIFY(first.size() == 2 && first.back().rates &&
                first.back().rates->uploadBytesPerSecond == 100 &&
                first.back().rates->downloadBytesPerSecond == 200);
        QVERIFY(second.size() == 1 && !second.back().rates);
        one.release();
        one.release();
        late({id, 4, 900, 900, 2000});
        QCOMPARE(first.size(), 2u);
        QCOMPARE(source->active.load(), 1u);
        QCOMPARE(source->push({id, 4, 150, 300, 2500}), 1u);
        QVERIFY(second.size() == 2 && second.back().rates &&
                !second.back().rates->uploadBytesPerSecond &&
                !second.back().rates->downloadBytesPerSecond);
        two.release();
        const auto demandWakeups = source->wakeups.load();
        QCOMPARE(demandWakeups, 3u);
        QCOMPARE(source->deliveries.load(), 4u);
        for (std::uint64_t i = 5; i < 105; ++i)
            QCOMPARE(source->push({id, i, 150, 300, i * 1000}), 0u);
        QCOMPARE(source->wakeups.load(), demandWakeups);
        QCOMPARE(source->releases.load(), 2u);
        QCOMPARE(session::snapshot(sdk).eventSequence, running.eventSequence);
        QVERIFY(session::submit(sdk, session::stop(instance, 2)).accepted());
        QTRY_COMPARE(events->read().size(), 2u);
        const auto stopped = events->read().back();
        QVERIFY(stopped.connectionState == ConnectionState::off &&
                std::get<RequestResult>(stopped.payload).requestId == RequestId{2});
        qInfo() << "D07.4 wakeups before, active, after" << 0 << demandWakeups
                << source->wakeups.load() - demandWakeups << "deliveries"
                << source->deliveries.load();
    }

    void obsoleteCountersCannotCrossServiceGenerationsOrShutdown() {
        using namespace nuclearboat::contract;
        auto source = std::make_shared<nuclearboat::tests::ControlledTrafficSource>();
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        std::vector<ConnectionRateSample> samples;
        DesktopRequests sdk(
            [&] { return verified.stop(); }, session::catalog(),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {}, {},
            SessionExecution::immediate, source);
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const auto receive = [&](ConnectionRateSample sample) { samples.push_back(sample); };
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        const auto running = session::afterStart(sdk);
        QVERIFY(running.runtimeGeneration);
        const auto old = *running.runtimeGeneration;
        auto prior = sdk.subscribeToTelemetry({instance, old}, receive);
        const auto late = source->snapshot();
        QVERIFY(late);
        QCOMPARE(source->push({old.value, 1, 1000, 2000, 0}), 1u);
        QVERIFY(session::submit(sdk, session::stop(instance, 2)).accepted());
        QVERIFY(session::snapshot(sdk).connectionState == ConnectionState::off);
        QCOMPARE(source->active.load(), 0u);
        QCOMPARE(source->releases.load(), 1u);
        QVERIFY(session::submit(sdk, session::start(instance, 3)).accepted());
        const auto restarted = session::afterStart(sdk);
        QVERIFY(restarted.runtimeGeneration && restarted.runtimeGeneration != old);
        const auto current = *restarted.runtimeGeneration;
        auto next = sdk.subscribeToTelemetry({instance, current}, receive);
        const auto raw = source->snapshot();
        QVERIFY(raw);
        late({old.value, 2, 9000, 9000, 1000});
        raw({old.value, 20, 9000, 9000, 20000});
        QCOMPARE(samples.size(), 1u);
        QCOMPARE(source->push({current.value, 1, 1, 1, 1000}), 1u);
        QVERIFY(samples.size() == 2 && !samples.back().rates);
        raw({current.value, 1, 500, 500, 1500});
        QCOMPARE(source->push({current.value, 2, 11, 21, 2000}), 1u);
        QVERIFY(samples.size() == 3 && samples.back().rates &&
                samples.back().runtimeGeneration == current &&
                samples.back().rates->uploadBytesPerSecond == 10 &&
                samples.back().rates->downloadBytesPerSecond == 20);
        auto released = std::make_shared<std::promise<unsigned>>();
        sdk.beginDesktopShutdown(
            [source, released] { released->set_value(source->active.load()); });
        QCOMPARE(session::await(*released), 0u);
        raw({current.value, 3, 21, 41, 3000});
        QCOMPARE(samples.size(), 3u);
        prior.release();
        next.release();
        QCOMPARE(source->releases.load(), 2u);
    }

    void reversedPreflightsCannotOvertakeTheFirstSelection_data() {
        QTest::addColumn<bool>("timeout");
        QTest::addColumn<bool>("lost");
        QTest::newRow("late-write") << false << false;
        QTest::newRow("first-timeout") << true << false;
        QTest::newRow("unknown-commit") << false << true;
    }

    void reversedPreflightsCannotOvertakeTheFirstSelection() {
        using namespace nuclearboat::contract;
        using Clock = std::chrono::steady_clock;
        QFETCH(bool, timeout);
        QFETCH(bool, lost);
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.pausePreflightNode = 3;
        runtime.pauseWriteNode = 3;
        if (timeout)
            runtime.timeoutNode = 3;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.loseReceipt = lost;
        evidence.data.nodes.push_back({4, "three.invalid", 80, "C"});
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, nullptr, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const DesktopCommand start{
            instance, RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, start).accepted());
        const auto initial = session::afterStart(sdk);
        QVERIFY(initial.connectionEnabled);
        const auto old = runtime.openRequest();
        const auto choose = [&](std::uint64_t id, std::uint64_t node, std::uint64_t revision) {
            return session::submit(
                sdk, {instance, RequestId{id},
                      SelectNode{NodeId{node}, CatalogRevision{12}, RuntimeRevision{revision}}});
        };
        auto events = std::make_shared<SessionEvents>();
        auto confirmed = std::make_shared<std::promise<Clock::time_point>>();
        auto subscription = sdk.subscribeToDesktopEvents(
            {instance, initial.eventSequence}, [events, confirmed](DesktopEvent event) {
                const auto* result = std::get_if<RequestResult>(&event.payload);
                const bool last = result && result->requestId == RequestId{3};
                events->append(std::move(event));
                if (last)
                    confirmed->set_value(Clock::now());
            });
        QVERIFY(choose(2, 3, 7).accepted());
        QTRY_COMPARE(runtime.preflightWaiting.load(), 1u);
        QVERIFY(choose(3, 4, 7).accepted());
        QTRY_COMPARE(runtime.finishedPreflights.load(), 1u);
        QCOMPARE(runtime.lastPreparedNode.load(), 4u);
        QCOMPARE(runtime.peakPreflights.load(), 2u);
        QCOMPARE(runtime.selectionWrites.load(), 0u);
        QCOMPARE(evidence.writes.load(), 0);
        QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::pending);
        auto releasedAt = Clock::now();
        runtime.resumePreflight();
        if (!timeout) {
            QTRY_COMPARE(runtime.writeWaiting.load(), 1u);
            QCOMPARE(runtime.selectionWrites.load(), 1u);
            QCOMPARE(evidence.writes.load(), 0);
            QCOMPARE(old.request(), 2u);
            QCOMPARE(runtime.request(), 3u);
            const auto pending = session::snapshot(sdk);
            QVERIFY(pending.selectedNodeId == NodeId{2} && pending.activeNodeId == NodeId{2} &&
                    pending.pendingRequestIds.size() == 2);
            releasedAt = Clock::now();
            runtime.resumeWrite();
        }
        if (lost) {
            session::await(evidence.inspecting);
            const auto uncertain = session::snapshot(sdk);
            QVERIFY(!uncertain.catalogAvailable && uncertain.catalogVerification &&
                    uncertain.catalogVerification->status == CatalogCommitStatus::checking);
            QVERIFY(!choose(4, 4, 7).accepted());
            QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::pending);
            QCOMPARE(runtime.selectionWrites.load(), 1u);
            QCOMPARE(evidence.writes.load(), 1);
            releasedAt = Clock::now();
            evidence.resume.set_value();
        }
        const auto delivered = session::await(*confirmed);
        const auto first = session::result(sdk, instance, 2);
        const auto second = session::result(sdk, instance, 3);
        QVERIFY(first.eventSequence && second.eventSequence &&
                *first.eventSequence < *second.eventSequence);
        if (timeout) {
            QVERIFY(first.status == RequestStatus::failed && first.error &&
                    first.error->code == "SERVICE.UNAVAILABLE");
            QVERIFY(second.status == RequestStatus::succeeded);
        } else {
            if (lost)
                QVERIFY(first.status == RequestStatus::failed && first.error &&
                        first.error->code == "RUNTIME.UNCONFIRMED");
            else
                QVERIFY(first.status == RequestStatus::succeeded);
            QVERIFY(second.status == RequestStatus::failed && second.error &&
                    second.error->code == "RUNTIME.STALE");
        }
        const auto history = events->read();
        QCOMPARE(history.size(), lost ? 3u : 2u);
        QVERIFY(std::get<RequestResult>(history.front().payload).requestId == RequestId{2});
        QVERIFY(std::get<RequestResult>(history.back().payload).requestId == RequestId{3});
        if (lost)
            QVERIFY(std::holds_alternative<RuntimeStateReconciled>(history[1].payload));
        const auto after = session::snapshot(sdk);
        const NodeId winner{timeout ? 4u : 3u};
        QVERIFY(after.selectedNodeId == winner && after.activeNodeId == winner &&
                after.runtimeRevision == RuntimeRevision{8} && after.pendingRequestIds.empty());
        QCOMPARE(runtime.preflights.load(), 2u);
        QCOMPARE(runtime.selectionWrites.load(), 1u);
        QCOMPARE(evidence.writes.load(), 1);
        QCOMPARE(runtime.request(), winner.value);
        QCOMPARE(old.request(), 2u);
        qInfo()
            << "D07.3 release-to-last-result-us"
            << std::chrono::duration_cast<std::chrono::microseconds>(delivered - releasedAt).count()
            << "control-writes" << runtime.selectionWrites.load() << "catalog-writes"
            << evidence.writes.load();
        QVERIFY(choose(3, 4, 7).accepted());
        QVERIFY(session::result(sdk, instance, 3).eventSequence == second.eventSequence);
        QCOMPARE(runtime.preflights.load(), 2u);
        if (!timeout) {
            QVERIFY(choose(5, 4, 8).accepted());
            QTRY_VERIFY(session::result(sdk, instance, 5).status == RequestStatus::succeeded);
            QCOMPARE(runtime.request(), 4u);
            QCOMPARE(old.request(), 2u);
            QCOMPARE(runtime.selectionWrites.load(), 2u);
            QCOMPARE(evidence.writes.load(), 2);
        }
        QVERIFY(session::submit(sdk, session::stop(instance, 6)).accepted());
        QVERIFY(session::snapshot(sdk).connectionState == ConnectionState::off);
        QVERIFY(runtime.idle());
    }

    void stopCancelsFourParallelPreflightsWithoutIssuingAnyWrite() {
        using namespace nuclearboat::contract;
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.pausePreflightNode = 3;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, nullptr, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const DesktopCommand start{
            instance, RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, start).accepted());
        QVERIFY(session::afterStart(sdk).connectionEnabled);
        const SelectNode target{NodeId{3}, CatalogRevision{12}, RuntimeRevision{7}};
        for (std::uint64_t id = 2; id <= 5; ++id)
            QVERIFY(session::submit(sdk, {instance, RequestId{id}, target}).accepted());
        QTRY_COMPARE(runtime.preflightWaiting.load(), 4u);
        QVERIFY(!session::submit(sdk, {instance, RequestId{6}, target}).accepted());
        QVERIFY(session::submit(sdk, session::stop(instance, 7)).accepted());
        QTRY_VERIFY(session::snapshot(sdk).pendingRequestIds.empty());
        QCOMPARE(runtime.peakPreflights.load(), 4u);
        QCOMPARE(runtime.finishedPreflights.load(), 4u);
        QCOMPARE(runtime.selectionWrites.load(), 0u);
        QCOMPARE(evidence.writes.load(), 0);
        QVERIFY(runtime.idle());
    }

    void directSelectionAndReturnRespectTheOriginalReceipt_data() {
        QTest::addColumn<bool>("returning");
        QTest::addColumn<bool>("committed");
        QTest::addColumn<bool>("stopping");
        for (bool returning : {false, true})
            for (bool committed : {false, true})
                for (bool stopping : {false, true})
                    QTest::addRow("%s-%s-%s", returning ? "return" : "select",
                                  committed ? "committed" : "rejected", stopping ? "stop" : "held")
                        << returning << committed << stopping;
    }

    void directSelectionAndReturnRespectTheOriginalReceipt() {
        using namespace nuclearboat::contract;
        QFETCH(bool, returning);
        QFETCH(bool, committed);
        QFETCH(bool, stopping);
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        runtime.timeoutNode = 3;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data.routeMode = ControlMode::Direct;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, nullptr, &runtime,
                                             &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const DesktopCommand start{
            instance, RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, start).accepted());
        const auto running = session::afterStart(sdk);
        QVERIFY(running.connectionEnabled && running.runtimeGeneration && !running.activeNodeId &&
                running.selectedNodeId == NodeId{2} && running.routeMode == RouteMode::direct &&
                runtime.held.load() && !runtime.requestFor("edge.invalid") &&
                !runtime.requests.load());
        const auto details = [&] {
            return session::read<ConnectionDetails>(
                sdk, GetConnectionDetails{QueryId{83}, instance, *running.runtimeGeneration});
        };
        const auto initial = details();
        QVERIFY(initial.routeMode == RouteMode::direct && initial.selectedNodeId == NodeId{2} &&
                !initial.activeNodeId && !initial.previousNodeId);
        const DesktopCommand choose{instance, RequestId{2},
                                    SelectNode{NodeId{3}, CatalogRevision{12}, RuntimeRevision{7}}};
        const auto proxy = [&](std::uint64_t id, std::uint64_t revision) {
            return DesktopCommand{
                instance, RequestId{id},
                SetRouteMode{RouteMode::proxy, CatalogRevision{12}, RuntimeRevision{revision}}};
        };
        if (returning) {
            QVERIFY(session::submit(sdk, choose).accepted());
            QTRY_VERIFY(session::result(sdk, instance, 2).status == RequestStatus::succeeded);
            const auto selected = details();
            QVERIFY(selected.selectedNodeId == NodeId{3} && !selected.activeNodeId &&
                    !selected.previousNodeId && selected.routeMode == RouteMode::direct &&
                    !runtime.preflights.load() && !runtime.selectionWrites.load() &&
                    !runtime.reloadWrites.load() && !runtime.requests.load());
            QVERIFY(session::submit(sdk, proxy(3, 8)).accepted());
            QTRY_VERIFY(session::result(sdk, instance, 3).status == RequestStatus::failed);
            QVERIFY(runtime.lastPreparedNode.load() == 3 && !runtime.reloadWrites.load() &&
                    !runtime.requests.load() && !details().activeNodeId &&
                    evidence.writes.load() == 1);
            runtime.timeoutNode = 0;
        }
        evidence.loseReceipt = evidence.unrelatedReceipt = true;
        evidence.committed = committed;
        const auto change = returning ? proxy(4, 8) : choose;
        QVERIFY(session::submit(sdk, change).accepted());
        session::await(evidence.inspecting);
        const auto blocked = session::snapshot(sdk);
        QVERIFY(!blocked.catalogAvailable && blocked.catalogVerification &&
                blocked.catalogVerification->status == CatalogCommitStatus::checking &&
                blocked.routeMode == RouteMode::direct && !blocked.activeNodeId &&
                blocked.selectedNodeId == (returning ? NodeId{3} : NodeId{2}) &&
                blocked.runtimeRevision.value == (returning ? 8u : 7u) && evidence.saved);
        QVERIFY((evidence.saved->expected == CatalogVersions{12, returning ? 8u : 7u}) &&
                (evidence.saved->proposed == CatalogVersions{12, returning ? 9u : 8u}));
        if (stopping)
            QVERIFY(session::submit(sdk, session::stop(instance, 5)).accepted());
        evidence.resume.set_value();
        QTRY_VERIFY(session::snapshot(sdk).catalogAvailable &&
                    session::snapshot(sdk).pendingRequestIds.empty());
        const auto settled = session::snapshot(sdk);
        const auto original = session::result(sdk, instance, change.requestId.value);
        const bool activated = returning && committed;
        const auto selected = (returning || committed) ? NodeId{3} : NodeId{2};
        QVERIFY(
            original.status == RequestStatus::failed && original.error &&
            original.error->code == "RUNTIME.UNCONFIRMED" && settled.catalogVerification &&
            settled.catalogVerification->status ==
                (committed ? CatalogCommitStatus::committed : CatalogCommitStatus::notCommitted));
        QVERIFY(settled.selectedNodeId == selected && settled.connectionEnabled == !stopping &&
                settled.catalogRevision == running.catalogRevision &&
                settled.runtimeRevision.value == 7u + returning + committed &&
                settled.routeMode == (activated ? RouteMode::proxy : RouteMode::direct) &&
                settled.activeNodeId.has_value() == (activated && !stopping));
        QCOMPARE(evidence.writes.load(), returning ? 2 : 1);
        QCOMPARE(evidence.checks.size(), 2u);
        for (const auto& id : evidence.checks)
            QVERIFY(id == evidence.saved->changeId);
        QVERIFY(session::submit(sdk, change).accepted());
        QCOMPARE(session::result(sdk, instance, change.requestId.value).eventSequence,
                 original.eventSequence);
        QVERIFY(!runtime.selectionWrites.load() && !runtime.preflights.load());
        QCOMPARE(runtime.reloadWrites.load(), returning ? (!committed && !stopping ? 2u : 1u) : 0u);
        if (!stopping) {
            if (!activated) {
                QVERIFY(runtime.routeFor("edge.invalid") == "DIRECT" &&
                        !runtime.requestFor("edge.invalid") && !runtime.activeNode.load() &&
                        runtime.held.load() && !runtime.requests.load());
                evidence.loseReceipt = false;
                evidence.committed = true;
                runtime.timeoutNode = 0;
                QVERIFY(session::submit(sdk, proxy(6, settled.runtimeRevision.value)).accepted());
                QTRY_VERIFY(session::result(sdk, instance, 6).status == RequestStatus::succeeded);
            }
            QVERIFY(runtime.lastPreparedNode.load() == selected.value &&
                    details().activeNodeId == selected &&
                    runtime.requestFor("edge.invalid") == selected.value &&
                    session::snapshot(sdk).runtimeGeneration == running.runtimeGeneration);
            QVERIFY(session::submit(sdk, session::stop(instance, 5)).accepted());
        }
        QTRY_VERIFY(runtime.idle());
    }

    void onlineSelectionPublishesOnlyAfterReadbackAndKeepsOldRequestsOnTheirExit() {
        using namespace nuclearboat::contract;
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.data.nodes.push_back({4, "three.invalid", 80, "C"});
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, nullptr, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const auto choose = [&](std::uint64_t id, std::uint64_t node, std::uint64_t revision) {
            return session::submit(
                sdk, {instance, RequestId{id},
                      SelectNode{NodeId{node}, CatalogRevision{12}, RuntimeRevision{revision}}});
        };
        const DesktopCommand start{
            instance, RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, start).accepted());
        const auto running = session::afterStart(sdk);
        QVERIFY(running.onlineSelectionAvailable && running.runtimeGeneration);
        const auto details = [&] {
            return session::read<ConnectionDetails>(
                sdk, GetConnectionDetails{QueryId{83}, instance, *running.runtimeGeneration});
        };
        const auto old = runtime.openRequest();
        runtime.timeoutNode = 3;
        QVERIFY(choose(2, 3, 7).accepted());
        QTRY_VERIFY(session::result(sdk, instance, 2).status == RequestStatus::failed);
        QVERIFY(!details().previousNodeId);
        QCOMPARE(runtime.request(), 2u);
        QCOMPARE(runtime.selectionWrites.load(), 0u);
        runtime.pauseSelectionReadback = true;
        QVERIFY(choose(3, 4, 7).accepted());
        QTRY_VERIFY(runtime.selectionWaiting.load());
        const auto pending = session::snapshot(sdk);
        QVERIFY(pending.selectedNodeId == NodeId{2} && pending.activeNodeId == NodeId{2});
        QCOMPARE(evidence.writes.load(), 0);
        QCOMPARE(old.request(), 2u);
        runtime.resumeSelection();
        QTRY_VERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        const auto switched = session::snapshot(sdk);
        QVERIFY(switched.selectedNodeId == NodeId{4} && switched.activeNodeId == NodeId{4} &&
                switched.runtimeGeneration == running.runtimeGeneration &&
                switched.runtimeRevision == RuntimeRevision{8});
        QVERIFY(details().previousNodeId == NodeId{2});
        QCOMPARE(runtime.request(), 4u);
        QCOMPARE(old.request(), 2u);
        QCOMPARE(evidence.writes.load(), 1);
        QVERIFY(!choose(4, 2, 7).accepted());
        QCOMPARE(runtime.selectionWrites.load(), 1u);
        QVERIFY(choose(5, 2, 8).accepted());
        QTRY_VERIFY(session::result(sdk, instance, 5).status == RequestStatus::succeeded);
        QVERIFY(details().previousNodeId == NodeId{4});
        QCOMPARE(runtime.request(), 2u);
        QCOMPARE(runtime.preflights.load(), 3u);
        QCOMPARE(runtime.selectionWrites.load(), 2u);
        QCOMPARE(evidence.writes.load(), 2);
        QVERIFY(session::submit(sdk, session::stop(instance, 6)).accepted());
        QVERIFY(session::snapshot(sdk).connectionState == ConnectionState::off);
        QCOMPARE(old.request(), 0u);
        QVERIFY(runtime.idle());
    }

    void lostOnlineCommitReceiptRequiresEvidenceBeforeRollback_data() {
        QTest::addColumn<bool>("committed");
        QTest::addColumn<bool>("stopping");
        QTest::newRow("committed") << true << false;
        QTest::newRow("revert") << false << false;
        QTest::newRow("stop-committed") << true << true;
        QTest::newRow("stop-not-committed") << false << true;
    }

    void lostOnlineCommitReceiptRequiresEvidenceBeforeRollback() {
        using namespace nuclearboat::contract;
        QFETCH(bool, committed);
        QFETCH(bool, stopping);
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.loseReceipt = true;
        evidence.committed = committed;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::move(store), nullptr, nullptr, nullptr, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const DesktopCommand start{
            instance, RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, start).accepted());
        QVERIFY(session::afterStart(sdk).connectionEnabled);
        const DesktopCommand change{instance, RequestId{2},
                                    SelectNode{NodeId{3}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, change).accepted());
        session::await(evidence.inspecting);
        const auto failed = session::result(sdk, instance, 2);
        QVERIFY(failed.status == RequestStatus::failed && failed.error &&
                failed.error->code == "RUNTIME.UNCONFIRMED");
        QVERIFY(!session::snapshot(sdk).catalogAvailable);
        QCOMPARE(runtime.request(), 3u);
        QCOMPARE(runtime.selectionWrites.load(), 1u);
        if (stopping) {
            QVERIFY(session::submit(sdk, session::stop(instance, 3)).accepted());
            QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::pending);
            QCOMPARE(runtime.stops.load(), 0u);
        }
        evidence.resume.set_value();
        QTRY_VERIFY(session::snapshot(sdk).catalogAvailable);
        const auto confirmed = session::snapshot(sdk);
        QVERIFY(
            confirmed.catalogVerification &&
            confirmed.catalogVerification->status ==
                (committed ? CatalogCommitStatus::committed : CatalogCommitStatus::notCommitted));
        const NodeId expected{committed ? 3u : 2u};
        QVERIFY(confirmed.selectedNodeId == expected);
        QVERIFY(session::result(sdk, instance, 2).eventSequence == failed.eventSequence);
        QCOMPARE(runtime.selectionWrites.load(), committed || stopping ? 1u : 2u);
        QCOMPARE(evidence.writes.load(), 1);
        QCOMPARE(evidence.reads.load(), 2);
        if (!stopping) {
            QVERIFY(confirmed.activeNodeId == expected);
            QCOMPARE(runtime.request(), expected.value);
            QVERIFY(session::submit(sdk, session::stop(instance, 3)).accepted());
        }
        QVERIFY(session::result(sdk, instance, 3).status == RequestStatus::succeeded);
        QVERIFY(!session::snapshot(sdk).activeNodeId && runtime.idle());
    }

    void shutdownWithoutServiceWaitsForCatalogWriteOrPublication_data() {
        QTest::addColumn<bool>("pauseWrite");
        QTest::newRow("writing") << true;
        QTest::newRow("recovering-publication") << false;
    }

    void shutdownWithoutServiceWaitsForCatalogWriteOrPublication() {
        using namespace nuclearboat::contract;
        QFETCH(bool, pauseWrite);
        auto store = std::make_unique<PausedCatalog>();
        auto& evidence = *store;
        evidence.pauseWrite = pauseWrite;
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        std::atomic_int attempts{}, published{}, stops{}, ready{}, duplicateReady{};
        std::atomic_bool publishedBeforeReady{};
        DesktopRequests sdk(
            [&] {
                ++stops;
                return verified.stop();
            },
            std::make_unique<OfflineCatalog>(std::move(store)),
            [&](const SessionStartRequest& request) { return verified.start(request); },
            [&](CatalogPublicationStage point) {
                if (point == CatalogPublicationStage::afterPublish)
                    ++published;
                else if (++attempts == 1 && !pauseWrite)
                    throw std::runtime_error("interrupt before publication");
            });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const DesktopCommand select{instance, RequestId{1},
                                    SelectNode{NodeId{3}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, select).accepted());
        session::await(evidence.inspecting);
        sdk.beginDesktopShutdown([&] {
            publishedBeforeReady = published.load() == 1;
            ++ready;
        });
        sdk.beginDesktopShutdown([&] { ++duplicateReady; });
        QTRY_COMPARE(stops.load(), 1);
        QVERIFY(session::result(sdk, instance, 1).status == RequestStatus::pending);
        QCOMPARE(ready.load(), 0);
        QCOMPARE(published.load(), 0);
        QVERIFY(runtime.idle());
        evidence.resume.set_value();
        QTRY_COMPARE(ready.load(), 1);
        QVERIFY(publishedBeforeReady.load());
        QCOMPARE(duplicateReady.load(), 0);
        const auto final = session::snapshot(sdk);
        QVERIFY(final.selectedNodeId == NodeId{3} && final.pendingRequestIds.empty());
        QVERIFY(session::result(sdk, instance, 1).status == RequestStatus::succeeded);
        QCOMPARE(evidence.writes.load(), 1);
        QCOMPARE(evidence.reads.load(), pauseWrite ? 0 : 1);
        QCOMPARE(runtime.restores.load(), 0u);
        QCOMPARE(runtime.permitDeliveries.load(), 0u);
        QCOMPARE(runtime.guardChecks.load(), 0u);
        QVERIFY(runtime.idle());
    }

    void shutdownRequiresFreshPermitAndGuardExitBeforeOnlyOneReadyCallback() {
        using namespace nuclearboat::contract;
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        std::atomic_int ready{}, duplicateReady{};
        std::atomic_bool idleAtReady{};
        DesktopRequests sdk(
            [&] { return verified.stop(); }, session::catalog(),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const auto retry = [&](std::uint64_t id) {
            return session::submit(sdk, {instance, RequestId{id}, RetryProxyRelease{}});
        };
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        QVERIFY(session::afterStart(sdk).connectionEnabled);
        QVERIFY(!retry(2).accepted());
        QCOMPARE(runtime.request(), 2u);
        runtime.reappearAtInspection = true;
        runtime.guardAlive = true;
        sdk.beginDesktopShutdown([&] {
            idleAtReady = runtime.idle();
            ++ready;
        });
        sdk.beginDesktopShutdown([&] { ++duplicateReady; });
        QTRY_VERIFY(session::snapshot(sdk).proxyLeaseState == ProxyLeaseState::unknown);
        QVERIFY(runtime.endpointReferenced.load() && !runtime.held.load());
        QCOMPARE(runtime.permitDeliveries.load(), 0u);
        QCOMPARE(runtime.liveServices.load(), 1u);
        QCOMPARE(ready.load(), 0);

        QVERIFY(retry(3).accepted());
        const auto blocked = session::result(sdk, instance, 3);
        QVERIFY(blocked.status == RequestStatus::failed && blocked.error &&
                blocked.error->code == "RUNTIME.UNCONFIRMED" &&
                blocked.operationKind == OperationKind::setConnectionEnabled &&
                !blocked.targetNodeId);
        QCOMPARE(runtime.restores.load(), 2u);
        QCOMPARE(runtime.returnChecks.load(), 1u);
        QCOMPARE(runtime.permitDeliveries.load(), 0u);
        runtime.endpointReferenced = false;
        QVERIFY(retry(3).accepted());
        QVERIFY(session::result(sdk, instance, 3).eventSequence == blocked.eventSequence);
        QCOMPARE(runtime.restores.load(), 2u);
        QVERIFY(retry(4).accepted());
        QVERIFY(session::result(sdk, instance, 4).status == RequestStatus::failed);
        QCOMPARE(runtime.liveServices.load(), 0u);
        QCOMPARE(runtime.liveGuards.load(), 1u);
        QCOMPARE(runtime.guardChecks.load(), 1u);
        QCOMPARE(ready.load(), 0);

        runtime.guardAlive = false;
        QVERIFY(retry(5).accepted());
        QTRY_COMPARE(ready.load(), 1);
        QVERIFY(idleAtReady.load() && runtime.idle());
        QCOMPARE(duplicateReady.load(), 0);
        QVERIFY(session::result(sdk, instance, 5).status == RequestStatus::succeeded);
        const auto final = session::snapshot(sdk);
        QVERIFY(final.connectionState == ConnectionState::off && !final.activeNodeId &&
                !final.runtimeGeneration && final.proxyLeaseState == ProxyLeaseState::none &&
                final.pendingRequestIds.empty());
        QCOMPARE(runtime.writes.load(), 2u);
        QCOMPARE(runtime.restores.load(), 3u);
        QCOMPARE(runtime.returnChecks.load(), 2u);
        QCOMPARE(runtime.permitDeliveries.load(), 1u);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.guardChecks.load(), 2u);
    }

    void cancellationReleasesBeforeBothFinalResults_data() {
        using nuclearboat::tests::SessionPause;
        QTest::addColumn<int>("stage");
        QTest::newRow("before-write") << static_cast<int>(SessionPause::beforeWrite);
        QTest::newRow("after-write") << static_cast<int>(SessionPause::afterWrite);
        QTest::newRow("before-readback") << static_cast<int>(SessionPause::beforeReadback);
        QTest::newRow("late-success") << static_cast<int>(SessionPause::beforeReceipt);
    }

    void cancellationReleasesBeforeBothFinalResults() {
        using namespace nuclearboat::contract;
        using nuclearboat::tests::SessionPause;
        QFETCH(int, stage);
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.pauseAt = static_cast<SessionPause>(stage);
        VerifiedSession verified(runtime);
        std::atomic_bool successfulReceipt{}, premature{};
        DesktopRequests sdk([&] { return verified.stop(); }, session::catalog(),
                            [&](const SessionStartRequest& request) {
                                const auto receipt = verified.start(request);
                                // 核实已经成功，但回执尚未交给 M26。取消仍必须先归还再终结。
                                if (receipt) {
                                    successfulReceipt = true;
                                    runtime.waitAt(SessionPause::beforeReceipt, request.stop);
                                }
                                return receipt;
                            },
                            {}, {}, {}, SessionExecution::worker);
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        auto events = std::make_shared<SessionEvents>();
        auto subscription =
            sdk.subscribeToDesktopEvents({instance, 0}, [&, events](DesktopEvent e) {
                if (runtime.held.load() || runtime.activeNode.load() || !runtime.guardChecks.load())
                    premature = true;
                events->append(std::move(e));
            });
        const auto start = session::start(instance, 1);
        const DesktopCommand cancel{instance, RequestId{2}, CancelRequest{RequestId{1}}};
        QVERIFY(session::submit(sdk, start).accepted());
        QTRY_VERIFY(runtime.waiting.load());
        QCOMPARE(runtime.writes.load(), runtime.pauseAt == SessionPause::beforeWrite ? 0u : 1u);
        const auto pending = session::result(sdk, instance, 1);
        QVERIFY(pending.status == RequestStatus::pending && pending.cancellable);
        QVERIFY(session::submit(sdk, cancel).accepted());
        QTRY_COMPARE(events->read().size(), 2u);
        QVERIFY(runtime.sawCancellation.load() && !premature.load());
        QCOMPARE(successfulReceipt.load(), runtime.pauseAt == SessionPause::beforeReceipt);
        const auto history = events->read();
        const auto* first = std::get_if<RequestResult>(&history[0].payload);
        const auto* second = std::get_if<RequestResult>(&history[1].payload);
        QVERIFY(first && first->requestId == RequestId{1} &&
                first->status == RequestStatus::cancelled);
        QVERIFY(second && second->requestId == RequestId{2} &&
                second->status == RequestStatus::succeeded);
        QVERIFY(!history[0].runtimeGeneration && !history[1].runtimeGeneration);
        QVERIFY(session::result(sdk, instance, 1).eventSequence == first->eventSequence);
        QVERIFY(session::result(sdk, instance, 2).eventSequence == second->eventSequence);
        QVERIFY(session::submit(sdk, start).accepted());
        QVERIFY(session::submit(sdk, cancel).accepted());
        const auto offline = session::snapshot(sdk);
        QCOMPARE(offline.eventSequence, history.back().eventSequence);
        QCOMPARE(offline.recentRequestResults.size(), 2u);
        QVERIFY(offline.pendingRequestIds.empty() && !offline.connectionEnabled &&
                !offline.activeNodeId && !offline.runtimeGeneration &&
                offline.proxyLeaseState == ProxyLeaseState::none);
        QCOMPARE(runtime.plans.load(), 1u);
        QCOMPARE(runtime.writes.load(), runtime.pauseAt == SessionPause::beforeWrite ? 0u : 2u);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.guardChecks.load(), 1u);
    }

    void shutdownDuringReadbackJoinsStartAndReleasesTheService() {
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.pauseAt = nuclearboat::tests::SessionPause::beforeReadback;
        VerifiedSession verified(runtime);
        DesktopRequests sdk(
            [&] { return verified.stop(); }, session::catalog(),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {}, {},
            SessionExecution::worker);
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        QVERIFY(session::submit(sdk, session::start(instance, 1)).accepted());
        QTRY_VERIFY(runtime.waiting.load());
        QVERIFY(runtime.held.load());
        auto released = std::make_shared<std::promise<void>>();
        sdk.beginDesktopShutdown([released] { released->set_value(); });
        session::await(*released);
        QVERIFY(runtime.sawCancellation.load() && !runtime.waiting.load());
        QCOMPARE(runtime.writes.load(), 2u);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.guardChecks.load(), 1u);
        QVERIFY(!runtime.held.load() && !runtime.activeNode.load());
    }

    void onlyCurrentCoreOrGuardExitRevokesTheRouteBeforeLeaseReturn() {
        using namespace nuclearboat::contract;
        nuclearboat::tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        DesktopRequests sdk(
            [&] { return verified.stop(); }, session::catalog(),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {}, {},
            SessionExecution::worker);
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        auto events = std::make_shared<SessionEvents>();
        auto subscription = sdk.subscribeToDesktopEvents(
            {instance, 0}, [events](DesktopEvent e) { events->append(std::move(e)); });
        RuntimeGeneration earlier;
        unsigned cycle = 0;
        for (const auto reason : {SessionExit::core, SessionExit::guard}) {
            ++cycle;
            QVERIFY(session::submit(sdk, session::start(instance, cycle)).accepted());
            QTRY_VERIFY(session::snapshot(sdk).connectionEnabled);
            const auto running = session::snapshot(sdk);
            QVERIFY(running.runtimeGeneration && running.activeNodeId == NodeId{2});
            if (earlier.valid()) {
                sdk.reportSessionExit(earlier, SessionExit::core);
                sdk.reportSessionExit(earlier, SessionExit::guard);
                QCOMPARE(session::snapshot(sdk).eventSequence, running.eventSequence);
                QCOMPARE(runtime.request(), 2u);
                QCOMPARE(runtime.stops.load(), cycle - 1);
            }
            earlier = *running.runtimeGeneration;
            sdk.reportSessionExit(earlier, reason);
            sdk.reportSessionExit(earlier, reason);
            QTRY_COMPARE(events->read().size(), cycle * 3u);
            const auto history = events->read();
            const auto& revoked = history[history.size() - 2];
            const auto& released = history.back();
            const auto* before = std::get_if<RuntimeStateReconciled>(&revoked.payload);
            const auto* after = std::get_if<RuntimeStateReconciled>(&released.payload);
            QVERIFY(before && after && before->error && after->error &&
                    before->operationId == after->operationId);
            const auto stage = reason == SessionExit::core ? "coreExit" : "guardExit";
            QVERIFY(before->error->stage == stage && after->error->stage == stage);
            QVERIFY(revoked.connectionState == ConnectionState::fault &&
                    revoked.proxyLeaseState == ProxyLeaseState::releasing);
            QVERIFY(released.connectionState == ConnectionState::off &&
                    released.proxyLeaseState == ProxyLeaseState::none);
            for (const auto* e : {&revoked, &released}) {
                QVERIFY(e->catalogSnapshot && !e->runtimeGeneration &&
                        !e->catalogSnapshot->activeNodeId &&
                        !e->catalogSnapshot->connectionEnabled &&
                        !e->catalogSnapshot->connectedAtUnixMs);
            }
            const auto offline = session::snapshot(sdk);
            QCOMPARE(offline.eventSequence, released.eventSequence);
            QCOMPARE(offline.recentRequestResults.size(), cycle);
            QVERIFY(session::result(sdk, instance, cycle).status == RequestStatus::succeeded);
            QCOMPARE(runtime.stops.load(), cycle);
            QCOMPARE(runtime.writes.load(), 2 * cycle);
            QCOMPARE(runtime.guardChecks.load(), cycle);
        }
    }

    void selectedExitAndLeaseGenerationFollowVerifiedServiceAcrossRetry() {
        using namespace nuclearboat::contract;
        struct Catalog final : LocalCatalogStore {
            LocalCatalog data{
                {12, 7}, {{2, "one.invalid", 80, "A"}, {3, "two.invalid", 80, "B"}}, 2};
            std::optional<LocalCatalog> readCatalog() override { return data; }
            CommitState saveCatalog(const CatalogWrite&, const LocalCatalog& next) override {
                data = next;
                return CommitState::Committed;
            }
            std::optional<CommitReceipt> inspectCommit(std::string_view) const override {
                return {};
            }
        };
        nuclearboat::tests::ControlledSessionRuntime runtime;
        runtime.rejectedNode = 2;
        VerifiedSession verified(runtime);
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::make_unique<Catalog>()),
            [&](const SessionStartRequest& request) { return verified.start(request); });
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const DesktopCommand startA{
            instance, RequestId{1},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, startA).accepted());
        const auto failed = session::afterStart(sdk);
        QVERIFY(failed.selectedNodeId == NodeId{2} && !failed.activeNodeId &&
                !failed.runtimeGeneration && failed.proxyLeaseState == ProxyLeaseState::none);
        QVERIFY(session::result(sdk, instance, 1).status == RequestStatus::failed);
        QCOMPARE(runtime.acquisitions.load(), 0u);
        QCOMPARE(runtime.writes.load(), 0u);

        const DesktopCommand selectB{
            instance, RequestId{2}, SelectNode{NodeId{3}, CatalogRevision{12}, RuntimeRevision{7}}};
        QVERIFY(session::submit(sdk, selectB).accepted());
        QTRY_VERIFY(session::snapshot(sdk).selectedNodeId == NodeId{3});
        QCOMPARE(runtime.request(), 0u);
        const auto startB = [&](std::uint64_t id) {
            return session::submit(sdk, {instance, RequestId{id},
                                         SetConnectionEnabled{true, NodeId{3}, CatalogRevision{12},
                                                              RuntimeRevision{8}}});
        };
        QVERIFY(startB(3).accepted());
        const auto running = session::afterStart(sdk);
        QVERIFY(running.selectedNodeId == NodeId{3} && running.activeNodeId == NodeId{3} &&
                running.connectionEnabled && running.proxyLeaseState == ProxyLeaseState::held);
        QVERIFY(running.runtimeGeneration == RuntimeGeneration{runtime.generation.load()});
        QCOMPARE(runtime.request(), 3u);
        QVERIFY(startB(3).accepted());
        QCOMPARE(runtime.acquisitions.load(), 1u);

        runtime.uncertainReturn = true;
        QVERIFY(session::submit(sdk, session::stop(instance, 4)).accepted());
        const auto fault = session::snapshot(sdk);
        QVERIFY(fault.proxyLeaseState == ProxyLeaseState::unknown &&
                fault.connectionState == ConnectionState::fault);
        QVERIFY(session::result(sdk, instance, 4).status == RequestStatus::failed);
        QCOMPARE(runtime.stops.load(), 1u); // 仅 A 已回收。
        runtime.externalSetting = true;
        runtime.uncertainReturn = false;
        QVERIFY(session::submit(sdk, {instance, RequestId{5}, RetryProxyRelease{}}).accepted());
        const auto offline = session::snapshot(sdk);
        QVERIFY(!offline.activeNodeId && !offline.runtimeGeneration &&
                offline.proxyLeaseState == ProxyLeaseState::none);
        QCOMPARE(runtime.writes.load(), 1u);
        QCOMPARE(runtime.stops.load(), 2u);
        QVERIFY(runtime.externalSetting.load());
        QCOMPARE(runtime.request(), 0u);

        runtime.externalSetting = false;
        QVERIFY(startB(6).accepted());
        const auto resumed = session::afterStart(sdk);
        QVERIFY(resumed.runtimeGeneration != running.runtimeGeneration &&
                resumed.runtimeGeneration == RuntimeGeneration{runtime.generation.load()});
        QCOMPARE(runtime.request(), 3u);
        QVERIFY(session::submit(sdk, session::stop(instance, 7)).accepted());
        QVERIFY(session::snapshot(sdk).connectionState == ConnectionState::off);
        QCOMPARE(runtime.stops.load(), 3u);
        QCOMPARE(runtime.writes.load(), 3u);
    }

    void concurrentStartsHaveOneExecutorAndReplayingAStopLeavesNewSessionAlone() {
        using namespace nuclearboat::contract;
        std::atomic_int starts{}, stops{};
        std::promise<CommandReceipt> replies[2];
        DesktopRequests sdk(
            [&] {
                ++stops;
                return true;
            },
            session::catalog(),
            [&](const SessionStartRequest& owned) {
                ++starts;
                return owned.nodeId == 2 && owned.catalogRevision == 2 &&
                       owned.runtimeRevision == 2 && (owned.requestId == 1 || owned.requestId == 3);
            });
        auto instance = session::snapshot(sdk).sdkInstanceId;
        auto subscription = sdk.subscribeToDesktopEvents({instance, 0}, [](DesktopEvent) {});
        std::promise<void> entered, resume;
        auto blocked = sdk.runQuery(GetDesktopSnapshot{QueryId{9}},
                                    [&, release = resume.get_future().share()](SnapshotReply) {
                                        entered.set_value();
                                        release.wait_for(std::chrono::seconds(5));
                                    });
        session::await(entered);
        std::barrier gate(2);
        auto send = [&](int index) {
            auto input = session::start(instance, 1);
            gate.arrive_and_wait();
            sdk.submitCommand(std::move(input), [&, index](CommandReceipt value) {
                replies[index].set_value(std::move(value));
            });
        };
        std::jthread first(send, 0), second(send, 1);
        first.join();
        second.join();
        // 原始载荷已经销毁，停止听取事件也不应取消已排队命令。
        subscription.release();
        subscription.release();
        resume.set_value();
        QVERIFY(session::await(replies[0]).accepted());
        QVERIFY(session::await(replies[1]).accepted());
        const auto running = session::afterStart(sdk);
        QVERIFY(running.connectionEnabled && running.activeNodeId == NodeId{2});
        QVERIFY(running.runtimeGeneration == RuntimeGeneration{1} && running.eventSequence == 1);
        const auto result = session::result(sdk, instance, 1);
        QVERIFY(result.status == RequestStatus::succeeded &&
                result.eventSequence == running.eventSequence);
        QCOMPARE(starts.load(), 1);
        QVERIFY(session::submit(sdk, session::stop(instance, 2)).accepted());
        const auto offline = session::snapshot(sdk);
        QVERIFY(!offline.activeNodeId && !offline.runtimeGeneration && !offline.connectionEnabled);
        QVERIFY(session::submit(sdk, session::start(instance, 3)).accepted());
        QVERIFY(session::afterStart(sdk).runtimeGeneration == RuntimeGeneration{2});
        QVERIFY(session::submit(sdk, session::stop(instance, 2)).accepted());
        const auto latest = session::snapshot(sdk);
        QVERIFY(latest.connectionEnabled && latest.eventSequence == 3 &&
                latest.runtimeGeneration == RuntimeGeneration{2});
        QCOMPARE(starts.load(), 2);
        QCOMPARE(stops.load(), 1);
    }

    // M15、M16 核对同一变更。待核查期间其他操作不能覆盖写入身份。
    void pendingCatalogChangeIsInspectedWithoutASecondWrite() {
        for (bool committed : {true, false}) {
            auto store = std::make_unique<nuclearboat::tests::UncertainCatalogStore>(committed);
            auto& evidence = *store;
            OfflineCatalog catalog(std::move(store));
            QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
            const auto preview = std::get<HttpPreview>(catalog.preview("local.example", 8080, "A"));
            using nuclearboat::foundation::ErrorCode;
            QCOMPARE(std::get<ErrorCode>(catalog.commit(preview.token, {1, 1})),
                     ErrorCode::Unconfirmed);
            QVERIFY(!catalog.settled());
            QCOMPARE(std::get<ErrorCode>(catalog.clear({1, 1})), ErrorCode::Unconfirmed);
            const auto result = std::get<OfflineSnapshot>(catalog.reconcile());
            QVERIFY(catalog.settled());
            QVERIFY(result.verifiedCommit ==
                    (committed ? CommitState::Committed : CommitState::NotCommitted));
            QCOMPARE(result.nodes.size(), committed ? 1u : 0u);
            QCOMPARE(result.catalogRevision, committed ? 2u : 1u);
            QCOMPARE(evidence.writes.load(), 1);
            QCOMPARE(evidence.inspections.load(), 2);
        }
    }

    void changingPreferencesKeepsTrafficBaselineAndHistory() {
        NetworkMetrics metrics;
        ActivityHistory history;
        PreferenceSnapshot settings{1, {Language::Default, ProbeMethod::Http, LogRetention::Off}};
        QVERIFY(!metrics.observeTraffic({5, 1, 100, 200}));
        auto proposed = settings.values;
        proposed.probeMethod = ProbeMethod::Tcp;
        const auto pending = preparePreferences(settings, 1, proposed);
        QVERIFY(pending && confirmPreferences(settings, *pending, *pending));
        const auto delta = metrics.observeTraffic({5, 2, 150, 320});
        QVERIFY(delta);
        QCOMPARE(history.recordTraffic(*delta), Accumulation::Recorded);
        QCOMPARE(history.recordTraffic(*delta), Accumulation::DuplicateOrLate);
        QCOMPARE(history.totals()->uploadBytes, 50u);
        QCOMPARE(history.totals()->downloadBytes, 120u);
        QCOMPARE(settings.values.probeMethod, ProbeMethod::Tcp);
    }
};

QTEST_APPLESS_MAIN(ApplicationTests)
#include "application.integration-tests.moc"
