// U20-4 · 仅限 native-endpoint 的临时回环控制端。禁止启动进程和访问外部目标。
// 验证 M20 请求上限、鉴权、截止与响应分类。用虚构密钥，失败时不输出请求原文。
#include "controller-channel.hpp"
#include <QHostAddress>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest/QTest>
#include <atomic>
#include <chrono>
#include <future>

using namespace nuclearboat::sdk::adapters;
using namespace std::chrono_literals;
namespace application = nuclearboat::sdk::application;

class HttpDelayTests : public QObject {
    Q_OBJECT

    static application::ProbeTask manualHttp() {
        return {{"7", 8, 5, 3, application::ProbeMethod::Http},
                {7},
                std::chrono::steady_clock::now() + 10s};
    }

private slots:
    void httpDelayOnlyAcceptsCompleteOwnedReplies_data() {
        using Status = application::LatencyStatus;
        QTest::addColumn<int>("code");
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<Status>("expected");
        QTest::addColumn<bool>("loseOwner");
        QTest::addColumn<bool>("cancel");
        const auto row = [](const char* name, int code, QByteArray body, Status expected,
                            bool loseOwner = false, bool cancel = false) {
            QTest::newRow(name) << code << body << expected << loseOwner << cancel;
        };
        const QByteArray valid = R"({"delay":23})";
        row("exact", 200, valid, Status::Success);
        row("owner changed", 200, valid, Status::Unavailable, true);
        row("cancelled", 200, valid, Status::Cancelled, false, true);
        row("local deadline", 0, {}, Status::Timeout);
        row("control timeout", 504, valid, Status::Timeout);
        row("control failure", 503, valid, Status::Failed);
        row("unknown member", 404, valid, Status::Unavailable);
        row("redirect", 302, valid, Status::Failed);
        row("zero", 200, R"({"delay":0})", Status::Failed);
        row("negative", 200, R"({"delay":-1})", Status::Failed);
        row("fraction", 200, R"({"delay":1.5})", Status::Failed);
        row("string", 200, R"({"delay":"23"})", Status::Failed);
        row("overflow", 200, R"({"delay":65536})", Status::Failed);
        row("bad JSON", 200, "{", Status::Failed);
        row("oversized", 200, valid + QByteArray(4096, ' '), Status::Failed);
    }

    void httpDelayOnlyAcceptsCompleteOwnedReplies() {
        using Status = application::LatencyStatus;
        QFETCH(int, code);
        QFETCH(QByteArray, body);
        QFETCH(Status, expected);
        QFETCH(bool, loseOwner);
        QFETCH(bool, cancel);
        // 本轮监听只作为控制器替身。目标本身不开放端口，只有内核才会访问回环 HEAD。
        QTcpServer controller;
        controller.setProxy(QNetworkProxy::NoProxy);
        QVERIFY(controller.listen(QHostAddress::LocalHost, 0));
        const auto port = controller.serverPort();
        const std::uint16_t target = port == 8181 ? 8182 : 8181;
        const QByteArray secret(64, 'a');
        auto task = manualHttp();
        if (!code)
            task.deadline = std::chrono::steady_clock::now() + 1000ms;
        std::atomic_bool owned{true};
        std::stop_source source;
        auto pending = std::async(std::launch::async, [&] {
            return control::measureHttpDelay({port, secret, [&] { return owned.load(); }}, task,
                                             target, source.get_token());
        });
        // 监听侧也是 Qt 主线程。等待期间必须继续派发网络事件，不能阻塞在 socket 上。
        QTRY_VERIFY_WITH_TIMEOUT(controller.hasPendingConnections() ||
                                     pending.wait_for(0ms) == std::future_status::ready,
                                 2500);
        QVERIFY(controller.hasPendingConnections());
        auto* socket = controller.nextPendingConnection();
        QVERIFY(socket);
        QTRY_VERIFY_WITH_TIMEOUT(socket->peek(8192).contains("\r\n\r\n"), 1000);
        const auto request = socket->readAll();
        const auto path = "GET /proxies/nb-7/delay?url=http%3A%2F%2F127.0.0.1%3A" +
                          QByteArray::number(target) + "%2Fprobe&timeout=";
        QVERIFY(request.startsWith(path));
        const auto firstLine = request.first(request.indexOf("\r\n"));
        QVERIFY(firstLine.endsWith(" HTTP/1.1"));
        const auto timeout = firstLine.mid(path.size()).split(' ').first().toInt();
        if (code)
            QCOMPARE(timeout, 5000);
        else
            QVERIFY(timeout > 0 && timeout <= 1000);
        QVERIFY(request.toLower().contains("authorization: bearer " + secret + "\r\n"));
        if (loseOwner)
            owned = false;
        if (cancel)
            source.request_stop();
        if (code) {
            const auto headers =
                code == 302
                    ? "Location: http://127.0.0.1:" + QByteArray::number(port) + "/second\r\n"
                    : QByteArray{};
            const auto response =
                "HTTP/1.1 " + QByteArray::number(code) + " Test\r\n" + headers +
                "Connection: close\r\nContent-Length: " + QByteArray::number(body.size()) +
                "\r\n\r\n" + body;
            socket->write(response);
            socket->disconnectFromHost();
        }
        QTRY_VERIFY_WITH_TIMEOUT(pending.wait_for(0ms) == std::future_status::ready, 2500);
        const auto result = pending.get();
        QVERIFY(result.identity == task.identity);
        if (!code)
            QVERIFY(std::chrono::steady_clock::now() >= task.deadline);
        QCOMPARE(result.latencyStatus, expected);
        if (expected == Status::Success)
            QCOMPARE(result.latencyMs.value_or(0), 23u);
        else
            QVERIFY(!result.latencyMs);
        if (code == 302)
            QVERIFY(!controller.waitForNewConnection(30));
    }
};

QTEST_GUILESS_MAIN(HttpDelayTests)
#include "http-delay.unit-tests.moc"
