// U17 · 按代次差分累计流量，迟到或回退的计数不能产生下溢。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#include "network-metrics.hpp"
#include "latency-batch.hpp"

#include <QtTest/QTest>

#include <limits>

using namespace nuclearboat::sdk::application;

class NetworkMetricsTests : public QObject {
    Q_OBJECT
private slots:
    void trafficCounterDistinguishesNewBaselinesIdleAndConfirmedIncrements() {
        TrafficCounter counter;
        TrafficRateMeter detail;
        const TimedTrafficSample first{9, 1, 100, 200, 0};
        const TimedTrafficSample second{9, 2, 150, 210, 90000};
        QVERIFY(!counter.observe({0, 1, 0, 0, 0, true}));
        QVERIFY(!counter.observe({9, 0, 0, 0, 0, true}));
        QVERIFY(!counter.observe(first));
        QVERIFY(!detail.observe(first));
        QVERIFY(!counter.observe({9, 1, 900, 900, 1000, true}));
        QVERIFY(!counter.observe({8, 50, 900, 900, 2000}));
        QVERIFY(!detail.observe(second));
        const TrafficIncrement expected{50, 10};
        QCOMPARE(counter.observe(second), std::optional{expected});
        QCOMPARE(counter.observe({9, 3, 150, 210, 90001}), std::optional{TrafficIncrement{}});
        QVERIFY(!counter.observe({10, 1, 900, 800, 10}));
        QVERIFY(!counter.observe({9, 4, 200, 220, 90005}));
        QCOMPARE(counter.observe({10, 2, 950, 810, 11}), std::optional{expected});
    }

    void trafficCounterReportsOnlyGapsOnResetsMissingSamplesAndClockFaults() {
        const auto max = std::numeric_limits<std::uint64_t>::max();
        const std::optional gap{TrafficIncrement{0, 0, true}};
        const std::optional delta{TrafficIncrement{2, 3}};
        for (bool upload : {false, true}) {
            TrafficCounter counter;
            QVERIFY(!counter.observe({3, 1, upload ? max : 1, upload ? 1 : max, 100}));
            QCOMPARE(counter.observe({3, 2, 5, 7, 200}), gap);
            QCOMPARE(counter.observe({3, 3, 7, 10, 300}), delta);
            QCOMPARE(counter.observe({3, 5, 17, 20, 400}), gap);
            QVERIFY(!counter.observe({3, 4, 10, 13, 350}));
            QCOMPARE(counter.observe({3, 6, 19, 23, 500}), delta);
            QCOMPARE(counter.observe({3, 7, 25, 27, 90501}), gap);
            QCOMPARE(counter.observe({3, 8, 27, 30, 90502}), delta);
            QCOMPARE(counter.observe({3, 9, 29, 33, upload ? 90502u : 1u}), gap);
            QVERIFY(!counter.observe({3, 10, 40, 50, 90600}));
            QCOMPARE(counter.observe({3, 11, 42, 53, 90601}), delta);
        }
    }

    void explicitTrafficGapIsVisibleEvenAtTheStartOfANewGeneration() {
        TrafficCounter counter;
        const std::optional gap{TrafficIncrement{0, 0, true}};
        const std::optional delta{TrafficIncrement{1, 2}};
        for (const auto generation : {7u, 8u}) {
            QCOMPARE(counter.observe({generation, 1, 20, 30, 10, true}), gap);
            QVERIFY(!counter.observe({generation, 1, 0, 0, 10, true}));
            QVERIFY(!counter.observe({generation, 2, 500, 700, 20}));
            QCOMPARE(counter.observe({generation, 3, 501, 702, 30}), delta);
            QCOMPARE(counter.observe({generation, 4, 900, 900, 40, true}), gap);
            QCOMPARE(counter.observe({generation, 5, 0, 0, 50, true}), gap);
            QVERIFY(!counter.observe({generation, 6, 950, 950, 60}));
            QCOMPARE(counter.observe({generation, 7, 951, 952, 70}), delta);
        }
    }

    void fallbackSamplesMustMatchPurposeMethodTargetAndGeneration() {
        ProbeService probe;
        const auto now = [] { return std::chrono::steady_clock::time_point{}; };
        for (int field = 0; field < 5; ++field) {
            probe.execute = [field](const ProbeTask& task, std::stop_token) {
                auto id = task.identity;
                if (field == 0)
                    id.purpose = ProbePurpose::Manual;
                if (field == 1)
                    id.method = ProbeMethod::Icmp;
                if (field == 2)
                    ++id.probeTargetId;
                if (field == 3)
                    ++id.generation;
                return LatencyResult{id, LatencyStatus::Success, 12u};
            };
            auto value = probeFallbackNode(probe, 2, 4, 10, 11, now, {});
            QCOMPARE(value.has_value(), field == 4);
        }
    }

    void activeExitRequiresTwoIndependentAndTimelyHttpFailures() {
        using namespace std::chrono_literals;
        LatencyBatch::Clock::time_point now{};
        std::vector<ProbeTask> sent;
        ProbeService probe;
        probe.timeout = 25ms;
        probe.execute = [&](const ProbeTask& task, std::stop_token) {
            sent.push_back(task);
            now += 4ms;
            return LatencyResult{task.identity,
                                 sent.size() == 1 ? LatencyStatus::Timeout : LatencyStatus::Failed,
                                 {}};
        };
        const auto verify = [&](std::uint64_t generation, std::uint64_t node,
                                std::uint64_t catalog) {
            return verifyActiveExitFailures(
                probe, generation, node, catalog, {}, [&] { return now; }, [] { return true; });
        };
        QVERIFY(!verify(0, 2, 17) && !verify(9, 0, 17) && !verify(9, 2, 0));
        probe.method = ProbeMethod::Tcp;
        QVERIFY(!verify(9, 2, 17));
        probe.method = ProbeMethod::Http;
        probe.timeout = 0ms;
        QVERIFY(!verify(9, 2, 17));
        probe.timeout = 61s;
        QVERIFY(!verify(9, 2, 17) && sent.empty());
        probe.timeout = 25ms;
        const auto start = now;
        QVERIFY(verify(9, 2, 17) && sent.size() == 2);
        QVERIFY(sent[0].deadline == start + 25ms && sent[1].deadline == start + 29ms);
        QVERIFY(sent[0].identity.batchId != sent[1].identity.batchId &&
                sent[0].identity.sampleId != sent[1].identity.sampleId);
        for (const auto& task : sent) {
            const auto& id = task.identity;
            QVERIFY(id.purpose == ProbePurpose::ActiveExit && id.method == ProbeMethod::Http &&
                    id.generation == 9 && id.catalogRevision == 17 && id.nodeId == "2" &&
                    id.sampleId && id.batchId && task.target.nodeId == 2 &&
                    task.target.host.empty() && !task.target.port);
        }
        const auto old = sent.front().identity;
        probe.execute = [&](const ProbeTask&, std::stop_token) {
            return LatencyResult{old, LatencyStatus::Failed, {}};
        };
        QVERIFY(!verify(9, 2, 17));
    }

    void manualLateOrInvalidRepliesCannotConfirmAnInterruption() {
        using namespace std::chrono_literals;
        LatencyBatch::Clock::time_point clock{};
        std::stop_source stop;
        ProbeService probe;
        probe.timeout = 20ms;
        int calls{};
        const auto verify = [&] {
            calls = 0;
            return verifyActiveExitFailures(
                probe, 9, 2, 17, stop.get_token(), [&] { return clock; }, [] { return true; });
        };
        for (const auto status : {LatencyStatus::Success, LatencyStatus::Unavailable,
                                  LatencyStatus::Cancelled, static_cast<LatencyStatus>(77)}) {
            probe.execute = [&](const ProbeTask& task, std::stop_token) {
                if (++calls == 1)
                    return LatencyResult{task.identity, LatencyStatus::Timeout, {}};
                LatencyResult reply{task.identity, status, {}};
                if (status == LatencyStatus::Success)
                    reply.latencyMs = 8;
                return reply;
            };
            QVERIFY(!verify() && calls == 2);
        }
        for (int fault = 0; fault < 9; ++fault) {
            probe.execute = [&](const ProbeTask& task, std::stop_token) {
                ++calls;
                LatencyResult reply{task.identity, LatencyStatus::Failed, {}};
                switch (fault) {
                case 0:
                    reply.identity.purpose = ProbePurpose::Manual;
                    break;
                case 1:
                    reply.identity.method = ProbeMethod::Tcp;
                    break;
                case 2:
                    ++reply.identity.generation;
                    break;
                case 3:
                    ++reply.identity.catalogRevision;
                    break;
                case 4:
                    reply.identity.nodeId = "3";
                    break;
                case 5:
                    ++reply.identity.sampleId;
                    break;
                case 6:
                    reply.latencyMs = 4;
                    break;
                case 7:
                    clock = task.deadline + 1ms;
                    break;
                case 8:
                    clock -= 1ms;
                    break;
                }
                return reply;
            };
            QVERIFY(!verify() && calls == 1);
        }
        probe.execute = [&](const ProbeTask& task, std::stop_token) {
            ++calls;
            stop.request_stop();
            return LatencyResult{task.identity, LatencyStatus::Timeout, {}};
        };
        QVERIFY(!verify() && calls == 1);
        QVERIFY(!verify() && !calls);
    }

    void missingExecutorsDoNotRetryViaAnotherTransport() {
        int tcp{}, icmp{};
        const ProbeExecutors endpoints{
            .tcp =
                [&](const ProbeTask& task, std::stop_token) {
                    ++tcp;
                    return LatencyResult{task.identity, LatencyStatus::Failed, {}};
                },
            .icmp =
                [&](const ProbeTask& task, std::stop_token) {
                    ++icmp;
                    return LatencyResult{task.identity, LatencyStatus::Success, 6};
                }};
        ProbeTask task{{"2", 3, 4, 5, ProbeMethod::Http},
                       {2, "localhost", 80},
                       LatencyBatch::Clock::now() + std::chrono::seconds(1)};
        auto result = endpoints(task, {});
        QVERIFY(!result.latencyMs && result.latencyStatus == LatencyStatus::Unavailable);
        task.identity.method = ProbeMethod::Tcp;
        QCOMPARE(endpoints(task, {}).latencyStatus, LatencyStatus::Failed);
        task.identity.method = ProbeMethod::Icmp;
        std::stop_source stop;
        stop.request_stop();
        QCOMPARE(endpoints(task, stop.get_token()).latencyStatus, LatencyStatus::Cancelled);
        task.identity.purpose = ProbePurpose::ActiveExit;
        QCOMPARE(endpoints(task, {}).latencyStatus, LatencyStatus::Unavailable);
        task.identity.purpose = ProbePurpose::Manual;
        QCOMPARE(endpoints(task, {}).latencyMs.value_or(0), 6u);
        QVERIFY(tcp == 1 && icmp == 1);
    }

    void icmpLateCompletionCannotOwnAnotherSampleOrReviveCancellation() {
        const auto now = LatencyBatch::Clock::time_point{};
        LatencyBatch batch;
        ProbePlan plan{5, 12, ProbeMethod::Icmp, {{9, "127.0.0.1", 8080}}};
        QVERIFY(batch.begin(plan));
        const auto cancelled = batch.next(now);
        QVERIFY(cancelled);
        batch.cancel();
        ++plan.batchId;
        QVERIFY(batch.begin(plan));
        const auto active = batch.next(now);
        QVERIFY(active);
        QCOMPARE(batch.inFlight(), 2u);
        const auto& stale = cancelled->identity;
        QVERIFY(!batch.complete(stale, {stale, LatencyStatus::Success, 3}, cancelled->deadline));
        QVERIFY(!batch.complete(stale, {stale, LatencyStatus::Cancelled, {}}, cancelled->deadline));
        QCOMPARE(batch.inFlight(), 1u);
        QVERIFY(!batch.takeResults());
        auto id = active->identity;
        QCOMPARE(id.method, ProbeMethod::Icmp);
        QVERIFY(batch.complete(id, {id, LatencyStatus::Success, 1}, active->deadline));
        const auto results = batch.takeResults();
        QVERIFY(results && results->size() == 1);
        const auto& result = results->front();
        QVERIFY(result.identity == id && !result.latencyMs);
        QCOMPARE(result.latencyStatus, LatencyStatus::Timeout);
        QVERIFY(!batch.complete(id, {id, LatencyStatus::Cancelled, {}}, active->deadline));
        QVERIFY(!batch.takeResults());
        QCOMPARE(batch.inFlight(), 0u);
        plan.purpose = ProbePurpose::Selection;
        plan.generation = 1;
        QVERIFY(!batch.begin(plan));
    }

    void obsoleteSamplesOnlyReleaseTheirOwnSlots() {
        LatencyBatch batch;
        const LatencyBatch::Clock::time_point now{};
        QVERIFY(!batch.next(now));
        ProbePlan plan{1, 3, ProbeMethod::Http, {{1}, {2}, {3}, {4}, {5}}};
        QVERIFY(batch.begin(plan));
        plan.method = ProbeMethod::Icmp;
        std::vector<ProbeIdentity> old;
        for (std::size_t i = 0; i < LatencyBatch::limit; ++i) {
            auto item = batch.next(now);
            QVERIFY(item && item->identity.method == ProbeMethod::Http);
            old.push_back(item->identity);
        }
        QVERIFY(!batch.next(now));
        batch.invalidate(2, 0);
        QVERIFY(!batch.active());
        QVERIFY(!batch.next(now));
        QVERIFY(
            batch.begin({2, 3, ProbeMethod::Tcp, {{2, "localhost", 83}, {8, "localhost", 84}}}));
        QVERIFY(!batch.next(now));
        QVERIFY(!batch.complete(old[0], {old[0], LatencyStatus::Success, 2}, now));
        auto a = batch.next(now);
        QVERIFY(a && a->identity.method == ProbeMethod::Tcp);
        QVERIFY(!batch.complete(old[0], {old[0], LatencyStatus::Success, 2}, now));
        QCOMPARE(batch.inFlight(), LatencyBatch::limit);
        QVERIFY(!batch.next(now));
        QVERIFY(batch.complete(a->identity, {a->identity, LatencyStatus::Success, 9}, now));
        auto b = batch.next(now);
        QVERIFY(b);
        QVERIFY(batch.complete(b->identity, {b->identity, LatencyStatus::Success, 7}, b->deadline));
        const auto values = batch.takeResults();
        QVERIFY(values && values->size() == 2 && values->front().latencyMs == 9);
        QVERIFY(values->back().latencyStatus == LatencyStatus::Timeout &&
                !values->back().latencyMs);
        QVERIFY(!batch.takeResults());
        for (const auto& id : old)
            QVERIFY(!batch.complete(id, {id, LatencyStatus::Success, 9}, now));
        QCOMPARE(batch.inFlight(), 0u);
    }

    void manualNeverGrantsAuthorityToCheckTheActiveExit() {
        LatencyBatch batch;
        const LatencyBatch::Clock::time_point now{};
        ProbePlan plan{1, 2, ProbeMethod::Tcp, {{1, "localhost", 90}}, ProbePurpose::ActiveExit, 1};
        QVERIFY(!batch.begin(plan));
        plan.method = ProbeMethod::Http;
        plan.generation = 0;
        QVERIFY(!batch.begin(plan));
        plan.generation = 9;
        QVERIFY(batch.begin(plan));
        auto task = batch.next(now);
        QVERIFY(task && task->identity.generation == 9 &&
                task->identity.purpose == ProbePurpose::ActiveExit);
        auto forged = task->identity;
        forged.purpose = ProbePurpose::Manual;
        QVERIFY(!batch.complete(forged, {forged, LatencyStatus::Success, 1}, now));
        QCOMPARE(batch.inFlight(), 1u);
        batch.invalidate(1, 0);
        QVERIFY(!batch.complete(task->identity, {task->identity, LatencyStatus::Success, 1}, now));
        QVERIFY(!batch.takeResults() && !batch.next(now));
        plan.purpose = ProbePurpose::Selection;
        QVERIFY(batch.begin(plan));
        task = batch.next(now);
        QVERIFY(task);
        QVERIFY(batch.complete(task->identity, {forged, LatencyStatus::Success, 1}, now));
        const auto result = batch.takeResults();
        QVERIFY(result && result->front().latencyStatus == LatencyStatus::Failed &&
                !result->front().latencyMs);
        plan.targets.push_back({2});
        QVERIFY(batch.begin(plan));
        batch.cancel();
        QVERIFY(!batch.next(now) && !batch.takeResults());
    }

    void ratesUseElapsedMillisecondsAndDistinguishIdleFromUnknown() {
        TrafficRateMeter meter;
        QVERIFY(!meter.observe({1, 1, 100, 200, 0}));
        const auto first = meter.observe({1, 2, 150, 225, 500});
        QVERIFY((first == TrafficRate{100, 50}));
        const auto idle = meter.observe({1, 3, 150, 225, 2500});
        QVERIFY((idle == TrafficRate{0, 0}));
        const auto partial = meter.observe({1, 4, 155, 228, 4000});
        QVERIFY((partial == TrafficRate{3, 2}));
    }

    void generationSequenceAndCounterResetCannotIntroduceFalseRates() {
        TrafficRateMeter meter;
        QVERIFY(!meter.observe({0, 1, 1, 2, 10}));
        QVERIFY(!meter.observe({7, 0, 1, 2, 10}));
        QVERIFY(!meter.observe({7, 4, 1, 2, 20}));
        QVERIFY(!meter.observe({7, 4, 999, 999, 30}));
        QVERIFY(!meter.observe({7, 3, 999, 999, 40}));
        QVERIFY((meter.observe({7, 5, 51, 72, 1020}) == TrafficRate{50, 70}));
        QVERIFY(!meter.observe({7, 7, 151, 172, 3020}));
        QVERIFY((meter.observe({7, 8, 152, 174, 4020}) == TrafficRate{1, 2}));
        QVERIFY(!meter.observe({7, 9, 1, 175, 5020}));
        QVERIFY(!meter.observe({7, 10, 2, 1, 6020}));
        QVERIFY((meter.observe({7, 11, 12, 21, 7020}) == TrafficRate{10, 20}));
        QVERIFY(!meter.observe({8, 1, 300, 400, 100}));
        QVERIFY(!meter.observe({7, 12, 1, 2, 8020}));
        QVERIFY((meter.observe({8, 2, 400, 500, 1100}) == TrafficRate{100, 100}));
    }

    void explicitGapInvalidClockAndSilentIntervalRequireFreshCounters() {
        TrafficRateMeter meter;
        QVERIFY(!meter.observe({1, 1, 100, 200, 1}));
        QVERIFY(!meter.observe({1, 2, 0, 0, 0, true}));
        QVERIFY(!meter.observe({1, 3, 10, 20, 100}));
        QVERIFY((meter.observe({1, 4, 20, 40, 1100}) == TrafficRate{10, 20}));
        QVERIFY(!meter.observe({1, 5, 25, 55, 1100}));
        QVERIFY(!meter.observe({1, 6, 30, 60, 1200}));
        QVERIFY(!meter.observe({1, 7, 32, 63, 1199}));
        QVERIFY(!meter.observe({1, 8, 40, 80, 1300}));
        const auto limit = TrafficRateMeter::maxIntervalMs;
        QVERIFY(!meter.observe({1, 9, 42, 84, 1301 + limit}));
        QVERIFY((meter.observe({1, 10, 42 + limit, 84 + limit, 1301 + 2 * limit}) ==
                 TrafficRate{1000, 1000}));
    }

    void largeRateNeverWrapsAnIntermediateProductOrCounter() {
        constexpr auto max = std::numeric_limits<std::uint64_t>::max();
        TrafficRateMeter meter;
        QVERIFY(!meter.observe({1, 1, 0, 0, 0}));
        QVERIFY((meter.observe({1, 2, max, max - 1, 1000}) == TrafficRate{max, max - 1}));
        QVERIFY(!meter.observe({1, 3, 0, 0, 2000}));
        QVERIFY(!meter.observe({1, 4, max, 1, 2001}));
        QVERIFY((meter.observe({1, 5, max, 2, 3001}) == TrafficRate{0, 1}));
    }

    void sameGenerationIgnoresLateSamples() {
        NetworkMetrics metrics;
        QVERIFY(!metrics.observeTraffic({1, 5, 100, 200}));
        QVERIFY(!metrics.observeTraffic({1, 4, 90, 110}));
        const auto delta = metrics.observeTraffic({1, 6, 150, 220});
        QVERIFY(delta);
        QCOMPARE(delta->uploadBytes, 50u);
        QCOMPARE(delta->downloadBytes, 20u);
    }

    void lowerCountOrNewGenerationResetsBaseline() {
        NetworkMetrics metrics;
        QVERIFY(!metrics.observeTraffic({1, 1, std::numeric_limits<std::uint64_t>::max(), 9}));
        QVERIFY(!metrics.observeTraffic({1, 2, 1, 10}));
        QVERIFY(!metrics.observeTraffic({2, 1, 5, 8}));
        QVERIFY(!metrics.observeTraffic({1, 3, 10, 11}));
        const auto delta = metrics.observeTraffic({2, 2, 7, 11});
        QVERIFY(delta);
        QCOMPARE(delta->uploadBytes, 2u);
    }
};

QTEST_APPLESS_MAIN(NetworkMetricsTests)
#include "network-metrics.unit-tests.moc"
