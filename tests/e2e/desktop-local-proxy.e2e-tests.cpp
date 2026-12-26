// D04、D13、D27 · 双语窗口驱动真实本机代理。临时 SQLite，测试对端只响应回环请求。
// 受控部分仅限上游和界面语言；无模拟会话、成功回执或流量来源。
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "endpoint-probe.hpp"
#include "hourly-traffic-history.hpp"
#include "local-proxy-runtime.hpp"
#include "local-proxy-session.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-traffic-store.hpp"
#include "startup-lease-inspection.hpp"
#include <QNetworkProxy>
#include <QProcess>
#include <QScopeGuard>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest/QTest>
#include <thread>
using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using namespace nuclearboat::sdk::adapters;
using namespace nuclearboat::tests::routingActions;
namespace {
bool request(quint16 port, quint16 origin) {
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.connectToHost(QHostAddress::LocalHost, port);
    if (!socket.waitForConnected(2000))
        return false;
    const auto addr = "127.0.0.1:" + QByteArray::number(origin);
    socket.write("GET http://" + addr + "/local HTTP/1.1\r\nHost: " + addr +
                 "\r\nConnection: close\r\n\r\n");
    QByteArray reply;
    while (socket.waitForReadyRead(2000))
        reply += socket.readAll();
    return reply.contains("Alpha") && reply.size() > 16384;
}
} // namespace
class DesktopLocalProxyTests final : public QObject {
    Q_OBJECT
private slots:
    void liveDesktop_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("zh") << false;
        QTest::newRow("en") << true;
    }
    void liveDesktop() {
        QFETCH(bool, english);
        QProcess peers;
        peers.start("python", {QFINDTESTDATA("../support/local-proxy-peers.py")});
        auto closePeers = qScopeGuard([&] {
            peers.closeWriteChannel();
            peers.waitForFinished(3000);
        });
        QTRY_VERIFY_WITH_TIMEOUT(peers.canReadLine(), 10000);
        const auto ports = peers.readLine().trimmed().split('|');
        QCOMPARE(ports.size(), 4);
        QTemporaryDir folder;
        QTcpServer available;
        QVERIFY(folder.isValid() && available.listen(QHostAddress::LocalHost));
        const auto port = available.serverPort();
        available.close();
        const auto path = std::filesystem::path(folder.path().toStdWString());
        auto store = [&] { return std::make_unique<SqliteCatalogStore>(path / "catalog.sqlite3"); };
        const LocalCatalog original{{2, 2}, {{2, "127.0.0.1", ports[1].toUShort(), "Alpha"}}, 2};
        QVERIFY(store()->readCatalog() == LocalCatalog{});
        QCOMPARE(store()->saveCatalog({"seed", {1, 1}, original.versions}, original),
                 CommitState::Committed);
        ReadOnlyControlLease lease(path);
        LocalProxyRuntime runtime({}, checkTcpService, port);
        LocalProxySession session(runtime, lease, store);
        auto history = std::make_shared<HourlyTrafficHistory>(
            std::make_shared<SqliteTrafficStore>(path / "traffic.sqlite"));
        DesktopRequests client([&] { return session.stop(); },
                               std::make_unique<OfflineCatalog>(store(), nullptr, nullptr, nullptr,
                                                                &runtime, &runtime),
                               [&](const SessionStartRequest& r) { return session.start(r); }, {},
                               {.method = ProbeMethod::Tcp,
                                .execute = ProbeExecutors{.tcp = measureTcpEndpoint},
                                .allowWhileConnected = true},
                               tests::nodeEditor::endpointPreferences(english, ProbeMethod::Tcp),
                               SessionExecution::worker, runtime.traffic(), {}, {}, {}, {},
                               history);
        std::atomic_int polls{};
        std::jthread poller([&](std::stop_token stop) {
            while (!stop.stop_requested()) {
                if (const auto gen = runtime.poll(stop))
                    client.reportSessionExit(contract::RuntimeGeneration{gen}, SessionExit::core);
                ++polls;
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        });
        foundation::DiagnosticBuffer diagnostics(8);
        bool released{};
        DesktopBinding binding(
            {client, client, client}, diagnostics,
            [&](DesktopLifecycle::Task ready) { client.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        window->activateWindow();
        const QString shots = QApplication::platformName() == "windows" ? "native-local-proxy/"
                                                                        : "offscreen-local-proxy/";
        QTRY_VERIFY(binding.synchronized() && tests::nodeEditor::node(window, 0).isValid());
        auto* test = control(window, english ? "Connectivity test" : "连通性测试");
        QVERIFY(test && test->isEnabled());
        // 留空延迟，避免预连接结果掩盖在线测速被错误禁用。
        const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
        QTRY_VERIFY(power() && power()->isEnabled());
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(power() && power()->isChecked() && power()->isEnabled(), 15000);
        QTRY_VERIFY(control(window, "Alpha") && control(window, "Alpha")->isEnabled());
        test = control(window, english ? "Connectivity test" : "连通性测试");
        QVERIFY(test && test->isEnabled());
        QTest::mouseClick(test, Qt::LeftButton);
        const auto measured = [&] {
            const auto state = tests::session::snapshot(client);
            return !state.nodeGroups.empty() && !state.nodeGroups.front().nodes.empty() &&
                   state.nodeGroups.front().nodes.front().latencyMilliseconds.has_value() &&
                   tests::nodeEditor::node(window, 0, 1).data().toString().endsWith(" ms");
        };
        QTRY_VERIFY_WITH_TIMEOUT(measured(), 7000);
        QTRY_VERIFY(control(window, "Alpha") && control(window, "Alpha")->isEnabled());
        QVERIFY(power() && power()->isChecked());
        QVERIFY(capture(window, english, "connected", shots));
        QTest::mouseClick(control(window, "Alpha"), Qt::LeftButton);
        QTRY_VERIFY(QApplication::activeModalWidget());
        auto* details = QApplication::activeModalWidget();
        QCOMPARE(details->objectName(), "connectionDetails");
        const auto endpoint = "127.0.0.1:" + QString::number(port);
        QVERIFY(std::ranges::any_of(details->findChildren<QLabel*>(),
                                    [&](auto* label) { return label->text().contains(endpoint); }));
        const int before = polls.load();
        QTRY_VERIFY_WITH_TIMEOUT(polls >= before + 2, 6000);
        for (int i = 0; i < 5; ++i)
            QVERIFY(request(port, ports[2].toUShort()));
        const auto counted = [&] {
            auto data = history->summarize(false);
            return data && data->downloadBytes >= 81920 && data->uploadBytes > 0;
        };
        QTRY_VERIFY_WITH_TIMEOUT(counted(), 7000);
        QTRY_VERIFY(details->findChild<QLabel*>("connectionRates")->isVisible());
        QVERIFY(capture(details, english, "rates", shots));
        QTest::keyClick(details, Qt::Key_Escape);
        QTRY_VERIFY(!QApplication::activeModalWidget());
        auto* entry = window->findChild<QAbstractButton*>("globalRouting");
        QVERIFY(entry && entry->isEnabled());
        QTest::mouseClick(entry, Qt::LeftButton);
        QTRY_VERIFY(routing(window));
        QVERIFY(choose(window, 1, false));
        QTRY_VERIFY_WITH_TIMEOUT(
            tests::session::snapshot(client).routeMode == contract::RouteMode::proxy, 10000);
        QVERIFY(request(port, ports[2].toUShort()));
        QVERIFY(capture(window, english, "routing", shots));
        QTest::mouseClick(tests::nodeEditor::action(window, english ? "Data" : "数据"),
                          Qt::LeftButton);
        QTRY_VERIFY(routing(window, "dataActions"));
        QVERIFY(choose(window, 8, false, "dataActions"));
        QTRY_VERIFY(window->findChild<QWidget*>("trafficChart"));
        QVERIFY(capture(window, english, "statistics", shots));
        QVERIFY(!window->close());
        QTRY_VERIFY_WITH_TIMEOUT(released, 10000);
        QVERIFY(!request(port, ports[2].toUShort()));
    }
};
QTEST_MAIN(DesktopLocalProxyTests)
#include "desktop-local-proxy.e2e-tests.moc"
