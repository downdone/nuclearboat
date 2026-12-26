// I8-4 · D08.1 与 D18.1 双向取消。只用本机临时监听和虚构控制密钥，不启动内核。
// 以收到控制请求、接受 TCP 连接且两项都未结束为取消前提。由独立 CTest 目标运行。
#include "controller-channel.hpp"
#include "endpoint-probe.hpp"

#include <QEventLoop>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest/QTest>

#include <chrono>
#include <future>
#include <stop_token>

using namespace nuclearboat::sdk::adapters;
using namespace nuclearboat::sdk::application;
using namespace std::chrono_literals;

class ParallelProbeTests : public QObject {
    Q_OBJECT

private slots:
    void stoppingOneInFlightProbeLeavesTheOtherRunning_data() {
        QTest::addColumn<bool>("cancelHttp");
        QTest::newRow("cancel HTTP while TCP is connected") << true;
        QTest::newRow("cancel TCP while HTTP awaits a reply") << false;
    }

    void stoppingOneInFlightProbeLeavesTheOtherRunning() {
        QFETCH(bool, cancelHttp);
        // 控制端只模拟 delay 的响应。另占一个临时目标端口，确保 M20 不自行访问目标。
        QTcpServer controller, httpTarget, endpoint;
        for (auto* server : {&controller, &httpTarget, &endpoint}) {
            server->setProxy(QNetworkProxy::NoProxy);
            QVERIFY(server->listen(QHostAddress::LocalHost, 0));
        }
        const QByteArray secret(64, 'a');
        const control::Channel channel{controller.serverPort(), secret, [] { return true; }};
        const auto targetPort = httpTarget.serverPort();
        const auto deadline = std::chrono::steady_clock::now() + 15s;
        const ProbeTask httpTask{{"7", 12, 3, 9, ProbeMethod::Http}, {7}, deadline};
        const ProbeTask tcpTask{
            {"8", 12, 4, 10, ProbeMethod::Tcp}, {8, "127.0.0.1", endpoint.serverPort()}, deadline};
        std::stop_source httpStop, tcpStop;
        QSemaphore entered, resume;
        bool resumed{};
        std::future<LatencyResult> tcp;
        auto http = std::async(std::launch::async, [&] {
            return control::measureHttpDelay(channel, httpTask, targetPort, httpStop.get_token());
        });
        // 断言提前返回也要先放行工作者，再销毁 future 和端点。
        const auto cleanup = qScopeGuard([&] {
            httpStop.request_stop();
            tcpStop.request_stop();
            resume.release();
        });
        const auto ready = [](const auto& result) {
            return result.wait_for(0ms) == std::future_status::ready;
        };
        QTRY_VERIFY_WITH_TIMEOUT(controller.hasPendingConnections() || ready(http), 3000);
        auto* controlSocket = controller.nextPendingConnection();
        QVERIFY(controlSocket);
        QTRY_VERIFY_WITH_TIMEOUT(controlSocket->peek(8192).contains("\r\n\r\n"), 2000);
        const auto request = controlSocket->readAll();
        const auto path = "GET /proxies/nb-7/delay?url=http%3A%2F%2F127.0.0.1%3A" +
                          QByteArray::number(targetPort) + "%2Fprobe&timeout=";
        QVERIFY(request.startsWith(path));
        QVERIFY(request.toLower().contains("authorization: bearer " + secret + "\r\n"));

        tcp = std::async(std::launch::async, [&] {
            // 数字地址直接连接。M33 发起连接后才进入事件循环，此时先暂停完成通知的派发。
            // 主线程还要确认监听端实际接受了连接，避免仅凭工作线程启动就发出取消。
            QEventLoop context;
            QMetaObject::invokeMethod(
                &context,
                [&] {
                    entered.release();
                    resumed = resume.tryAcquire(1, 10000);
                },
                Qt::QueuedConnection);
            return measureTcpEndpoint(tcpTask, tcpStop.get_token());
        });
        QTRY_VERIFY_WITH_TIMEOUT(
            (entered.available() && endpoint.hasPendingConnections()) || ready(tcp), 3000);
        QVERIFY(entered.available() && !ready(tcp) && !ready(http));
        auto* tcpSocket = endpoint.nextPendingConnection();
        QVERIFY(tcpSocket);
        QCOMPARE(tcpSocket->state(), QAbstractSocket::ConnectedState);
        QCOMPARE(controlSocket->state(), QAbstractSocket::ConnectedState);

        if (cancelHttp) {
            QVERIFY(httpStop.request_stop());
            QTRY_VERIFY_WITH_TIMEOUT(ready(http), 3000);
            QVERIFY(!tcpStop.stop_requested() && !ready(tcp));
            QCOMPARE(tcpSocket->state(), QAbstractSocket::ConnectedState);
            resume.release();
        } else {
            QVERIFY(tcpStop.request_stop());
            resume.release();
            QTRY_VERIFY_WITH_TIMEOUT(ready(tcp), 3000);
            QVERIFY(!httpStop.stop_requested() && !ready(http));
            QCOMPARE(controlSocket->state(), QAbstractSocket::ConnectedState);
            const QByteArray reply = "HTTP/1.1 200 OK\r\nConnection: close\r\n"
                                     "Content-Length: 12\r\n\r\n{\"delay\":23}";
            QCOMPARE(controlSocket->write(reply), reply.size());
            controlSocket->disconnectFromHost();
        }
        QTRY_VERIFY_WITH_TIMEOUT(ready(http) && ready(tcp), 3000);
        const auto httpResult = http.get();
        const auto tcpResult = tcp.get();
        QVERIFY(resumed);
        QVERIFY(httpResult.identity == httpTask.identity);
        QVERIFY(tcpResult.identity == tcpTask.identity);
        const auto& cancelled = cancelHttp ? httpResult : tcpResult;
        const auto& completed = cancelHttp ? tcpResult : httpResult;
        QCOMPARE(cancelled.latencyStatus, LatencyStatus::Cancelled);
        QVERIFY(!cancelled.latencyMs);
        QCOMPARE(completed.latencyStatus, LatencyStatus::Success);
        if (cancelHttp)
            QVERIFY(completed.latencyMs.value_or(0) > 0);
        else
            QCOMPARE(completed.latencyMs.value_or(0), 23u);
        QTRY_COMPARE_WITH_TIMEOUT(tcpSocket->state(), QAbstractSocket::UnconnectedState, 2000);
        QTRY_COMPARE_WITH_TIMEOUT(controlSocket->state(), QAbstractSocket::UnconnectedState, 2000);
        QCOMPARE(tcpSocket->bytesAvailable(), 0);
        QVERIFY(!httpTarget.hasPendingConnections() && !endpoint.hasPendingConnections() &&
                !controller.hasPendingConnections());
    }
};

QTEST_GUILESS_MAIN(ParallelProbeTests)
#include "parallel-probe.integration-tests.moc"
