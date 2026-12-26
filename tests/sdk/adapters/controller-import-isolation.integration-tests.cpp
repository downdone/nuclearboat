// I8-1 · 控制请求已到达临时监听但尚未响应时，导入同主机样本，核对凭据和缓存隔离。
// 验证 nuclearboat_controller_import_isolation_tests。仅回环与受控分块样本，不记录请求原文。
#include "../../support/controlled-import-reply.hpp"
#include "controller-channel.hpp"
#include "https-import-reader-private.hpp"

#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QScopeGuard>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest/QTest>
#include <chrono>
#include <future>
#include <variant>

using namespace nuclearboat::sdk;
using namespace nuclearboat::tests::importReply;
using namespace std::chrono_literals;

namespace {
class ImportTransport final : public QNetworkAccessManager {
public:
    Counts counts;
    QList<Request> received;

protected:
    QNetworkReply* createRequest(Operation operation, const Request& request,
                                 QIODevice* body) override {
        if (operation != GetOperation || body || received.size() >= 2)
            qFatal("unexpected test operation");
        received.append(request);
        const Response sample =
            received.size() == 1 ? Response{307, "", "/next"} : Response{200, "profile"};
        return new Stream(request, sample, counts, this);
    }
};
} // namespace

class ControllerImportIsolation final : public QObject {
    Q_OBJECT
private slots:
    void concurrentRequestsKeepCredentialsAndBodiesSeparate() {
        QTcpServer controller;
        controller.setProxy(QNetworkProxy::NoProxy);
        QVERIFY(controller.listen(QHostAddress::LocalHost, 0));
        const auto port = controller.serverPort();
        const QByteArray secret(64, 'b');
        application::ProbeTask task{{"7", 8, 5, 3, application::ProbeMethod::Http},
                                    {7},
                                    std::chrono::steady_clock::now() + 8s};
        std::stop_source cancel;
        auto pending = std::async(std::launch::async, [&] {
            return adapters::control::measureHttpDelay({port, secret, [] { return true; }}, task,
                                                       port == 8181 ? 8182 : 8181,
                                                       cancel.get_token());
        });
        const auto finish = qScopeGuard([&] { cancel.request_stop(); });
        QTRY_VERIFY_WITH_TIMEOUT(controller.hasPendingConnections(), 2000);
        auto* socket = controller.nextPendingConnection();
        QVERIFY(socket);
        QTRY_VERIFY_WITH_TIMEOUT(socket->peek(8192).contains("\r\n\r\n"), 1000);
        const auto control = socket->readAll().toLower();
        QVERIFY(control.contains("authorization: bearer " + secret + "\r\n"));
        QVERIFY(!control.contains("cookie:") && !control.contains("import-only") &&
                !control.contains("import-client"));

        // 同主机、同数字端口，源请求只由内存管理器完成，不发往控制端。
        ImportTransport transport;
        const QUrl input("https://127.0.0.1:" + QString::number(port) + "/input");
        QVERIFY(transport.cookieJar()->setCookiesFromUrl({QNetworkCookie("scope", "import-only")},
                                                         input));
        const auto read = adapters::detail::readHttps(
            transport, {input.toString().toStdString(), "import-client"}, {}, 2s);
        QVERIFY(std::get_if<std::string>(&read) && std::get<std::string>(read) == "profile");
        QCOMPARE(transport.received.size(), 2);
        QCOMPARE(transport.counts.live, 0);
        QVERIFY(!transport.cache() && transport.proxy().type() == QNetworkProxy::NoProxy);
        for (const auto& request : transport.received) {
            QVERIFY(request.url().scheme() == "https" && request.url().port() == port);
            QVERIFY(request.rawHeader("User-Agent") == "import-client");
            QVERIFY(!request.hasRawHeader("Cookie") && !request.hasRawHeader("Authorization") &&
                    !request.hasRawHeader("Proxy-Authorization"));
            QCOMPARE(request.attribute(Request::CacheLoadControlAttribute).toInt(),
                     int(Request::AlwaysNetwork));
            QVERIFY(!request.attribute(Request::CacheSaveControlAttribute, true).toBool());
        }
        QVERIFY(pending.wait_for(0ms) != std::future_status::ready);
        QVERIFY(!controller.hasPendingConnections());
        socket->write(
            "HTTP/1.1 200 OK\r\nContent-Length: 12\r\nConnection: close\r\n\r\n{\"delay\":23}");
        socket->disconnectFromHost();
        QTRY_VERIFY_WITH_TIMEOUT(pending.wait_for(0ms) == std::future_status::ready, 2000);
        const auto reply = pending.get();
        QVERIFY(reply.identity == task.identity &&
                reply.latencyStatus == application::LatencyStatus::Success);
        QCOMPARE(reply.latencyMs.value_or(0), 23u);
    }
};
QTEST_GUILESS_MAIN(ControllerImportIsolation)
#include "controller-import-isolation.integration-tests.moc"
