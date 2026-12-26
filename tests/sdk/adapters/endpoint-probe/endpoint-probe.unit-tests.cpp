// U33 · 端点任务只交付首个有效完成结果，失败不携带毫秒值。
// 隔离输入，按同目录 unit-cases 分支核对，CTest 运行。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>

#include <iphlpapi.h>

#include "endpoint-probe.hpp"
#include "icmp-exchange.hpp"
#include <QTcpServer>

#include <QtTest/QTest>

using namespace nuclearboat::sdk::adapters;
using namespace nuclearboat::sdk::application;

namespace {
using namespace std::chrono_literals;
// 仅注入本次调用的解析、应答和时钟。任何分支都没有真实的 DNS 或 ICMP 发送。
struct EchoFixture {
    icmp::Deadline now{};
    ProbeTask task{{"8", 2, 3, 4, ProbeMethod::Icmp}, {8, "probe.invalid", 443}, now + 30ms};
    std::stop_source stop;
    QHostAddress answer{QHostAddress::LocalHost};
    QHostAddress sent;
    int resolutions{}, sends{};
    bool sameDeadline{true};
    icmp::EchoReply reply{IP_SUCCESS, true};
    std::function<void()> afterLookup = [&] { now += 20ms; };
    std::function<void()> afterSend = [&] { now += 450us; };

    LatencyResult measure() {
        const icmp::Platform platform{
            [&](const QString&, icmp::Deadline deadline, std::stop_token token) {
                ++resolutions;
                sameDeadline &= deadline == task.deadline && token == stop.get_token();
                afterLookup();
                return answer;
            },
            [&](const QHostAddress& address, icmp::Deadline deadline, std::stop_token token) {
                ++sends;
                sameDeadline &= deadline == task.deadline && token == stop.get_token();
                sent = address;
                const auto started = now;
                afterSend();
                reply.elapsed = now - started;
                return reply;
            },
            [&] { return now; }};
        return icmp::measure(task, stop.get_token(), platform);
    }
};
} // namespace

class EndpointProbeTests : public QObject {
    Q_OBJECT
private slots:
    void preflightRejectsInvalidEndpointsBeforeNetwork(){
        QVERIFY(!checkTcpService("",443,{}));
        QVERIFY(!checkTcpService("127.0.0.1",0,{}));
        std::stop_source cancelled;
        cancelled.request_stop();
        QVERIFY(!checkTcpService("127.0.0.1",8080,cancelled.get_token()));
    }
    void icmpUsesOnlyTheFirstAddressAndMeasuresActualElapsedTime() {
        EchoFixture resolved;
        auto result = resolved.measure();
        QVERIFY(result.identity == resolved.task.identity);
        QCOMPARE(result.latencyStatus, LatencyStatus::Success);
        QCOMPARE(result.latencyMs.value_or(0), 1u);
        QVERIFY(resolved.sameDeadline && resolved.resolutions == 1 && resolved.sends == 1);
        QVERIFY(resolved.sent == resolved.answer);

        EchoFixture direct;
        direct.task.target.host = "::1";
        direct.afterSend = [&] { direct.now += 2300us; };
        result = direct.measure();
        QCOMPARE(result.latencyMs.value_or(0), 3u);
        QVERIFY(direct.resolutions == 0 && direct.sends == 1 &&
                direct.sent == QHostAddress::LocalHostIPv6);

        EchoFixture noElapsed;
        noElapsed.afterSend = [] {};
        result = noElapsed.measure();
        QCOMPARE(result.latencyStatus, LatencyStatus::Failed);
        QVERIFY(!result.latencyMs);
    }

    void icmpRejectsUnboundIdentitiesAndNonUnicastAddressesBeforeSend() {
        const auto reject = [](ProbeTask task) {
            EchoFixture fixture;
            fixture.task = task;
            const auto result = fixture.measure();
            QVERIFY(result.identity == task.identity);
            QCOMPARE(result.latencyStatus, LatencyStatus::Unavailable);
            QVERIFY(!result.latencyMs && !fixture.resolutions && !fixture.sends);
        };
        const auto valid = EchoFixture{}.task;
        for (const auto host : {"", "0.0.0.0", "255.255.255.255", "224.0.0.1", "ff02::1",
                                "::", "::ffff:255.255.255.255", "127.1", "127.0.0.500",
                                "https://example.invalid", "host..invalid", "example.invalid:80"}) {
            auto task = valid;
            task.target.host = host;
            reject(task);
        }
        auto task = valid;
        task.target.host.push_back('\0');
        reject(task);
        task = valid;
        task.target.nodeId = 9;
        reject(task);
        task = valid;
        task.target.port = 0;
        reject(task);
        task = valid;
        task.identity.purpose = ProbePurpose::Fallback;
        reject(task);
        task = valid;
        task.identity.generation = 1;
        reject(task);
        for (auto member :
             {&ProbeIdentity::catalogRevision, &ProbeIdentity::batchId, &ProbeIdentity::sampleId}) {
            task = valid;
            task.identity.*member = 0;
            reject(task);
        }
        EchoFixture multicast;
        multicast.answer = QHostAddress("239.1.2.3");
        QCOMPARE(multicast.measure().latencyStatus, LatencyStatus::Unavailable);
        QVERIFY(multicast.resolutions == 1 && !multicast.sends);
    }

    void icmpFailuresNeverRetryOrInventMilliseconds() {
        auto check = [](icmp::EchoReply reply, LatencyStatus expected) {
            EchoFixture fixture;
            fixture.reply = reply;
            const auto result = fixture.measure();
            QCOMPARE(result.latencyStatus, expected);
            QVERIFY(!result.latencyMs && result.identity == fixture.task.identity);
            QVERIFY(fixture.resolutions == 1 && fixture.sends == 1);
        };
        check({ERROR_ACCESS_DENIED}, LatencyStatus::Unavailable);
        check({ERROR_NOT_SUPPORTED}, LatencyStatus::Unavailable);
        check({IP_REQ_TIMED_OUT}, LatencyStatus::Timeout);
        check({IP_DEST_HOST_UNREACHABLE}, LatencyStatus::Failed);
        check({IP_SUCCESS, false}, LatencyStatus::Failed);
        EchoFixture noAnswer;
        noAnswer.answer.clear();
        QCOMPARE(noAnswer.measure().latencyStatus, LatencyStatus::Failed);
        QVERIFY(noAnswer.resolutions == 1 && !noAnswer.sends);
    }

    void icmpCancellationAndDeadlineRejectLateLookupAndEcho() {
        for (const bool duringLookup : {true, false}) {
            for (const bool cancelFirst : {true, false}) {
                EchoFixture fixture;
                auto& callback = duringLookup ? fixture.afterLookup : fixture.afterSend;
                callback = [&] {
                    if (cancelFirst)
                        fixture.stop.request_stop();
                    fixture.now = fixture.task.deadline;
                    if (!cancelFirst)
                        fixture.stop.request_stop();
                };
                const auto reply = fixture.measure();
                QVERIFY(reply.identity == fixture.task.identity && !reply.latencyMs);
                QCOMPARE(reply.latencyStatus,
                         cancelFirst ? LatencyStatus::Cancelled : LatencyStatus::Timeout);
                QVERIFY(fixture.sameDeadline && fixture.resolutions == 1);
                QCOMPARE(fixture.sends, duringLookup ? 0 : 1);
            }
        }
    }

    void cancelledExpiredOrMismatchedTargetsDoNotConnect() {
        using namespace std::chrono_literals;
        using Clock = std::chrono::steady_clock;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        ProbeTask task{{"1", 2, 3, 4, ProbeMethod::Tcp},
                       {1, "127.0.0.1", server.serverPort()},
                       Clock::now() - 1ms};
        QCOMPARE(measureTcpEndpoint(task, {}).latencyStatus, LatencyStatus::Timeout);
        std::stop_source source;
        source.request_stop();
        task.deadline = Clock::now() + 1s;
        QCOMPARE(measureTcpEndpoint(task, source.get_token()).latencyStatus,
                 LatencyStatus::Cancelled);
        task.target.nodeId = 2;
        QCOMPARE(measureTcpEndpoint(task, {}).latencyStatus, LatencyStatus::Unavailable);
        task.target.nodeId = 1;
        task.identity.method = ProbeMethod::Http;
        QCOMPARE(measureTcpEndpoint(task, {}).latencyStatus, LatencyStatus::Unavailable);
        QVERIFY(!server.waitForNewConnection(30));
    }

    void timeoutDropsLatencyAndIgnoresLateCompletion() {
        const ProbeIdentity id{"node", 1, 2, 3, ProbeMethod::Tcp};
        EndpointProbe probe(id, true);
        probe.finish(id, LatencyStatus::Timeout, 99);
        probe.finish(id, LatencyStatus::Success, 100);
        const auto result = probe.takeResult();
        QVERIFY(result);
        QVERIFY(result->identity == id);
        QCOMPARE(result->latencyStatus, LatencyStatus::Timeout);
        QVERIFY(!result->latencyMs);
        QVERIFY(!probe.takeResult());
    }

    void httpIsNeverReroutedToTcp() {
        const ProbeIdentity id{"node", 1, 2, 3, ProbeMethod::Http};
        EndpointProbe probe(id, true);
        const auto result = probe.takeResult();
        QVERIFY(result);
        QCOMPARE(result->latencyStatus, LatencyStatus::Unavailable);
        QVERIFY(result->identity == id);
    }
};

QTEST_GUILESS_MAIN(EndpointProbeTests)
#include "endpoint-probe.unit-tests.moc"
