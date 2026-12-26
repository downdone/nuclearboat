// D04、D07、D10、D15、D18 · 本机显式代理。真实 TLS、SQLite、锁定内核和回环对端。
// 验收不更改系统代理、系统证书或用户目录；输出仅包含步骤，不打印控制响应。
#include "endpoint-probe.hpp"
#include "https-import-reader.hpp"
#include "local-proxy-runtime.hpp"
#include "local-proxy-session.hpp"
#include "managed-credentials.hpp"
#include "offline-catalog.hpp"
#include "sqlite-catalog-store.hpp"
#include "startup-lease-inspection.hpp"
#include <QNetworkProxy>
#include <QProcess>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest/QTest>
#include <future>
using namespace nuclearboat::sdk::application;
using namespace nuclearboat::sdk::adapters;
using namespace std::chrono_literals;
namespace {
QByteArray through(quint16 port, quint16 target) {
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.connectToHost(QHostAddress::LocalHost, port);
    if (!socket.waitForConnected(1500))
        return {};
    const auto addr = "127.0.0.1:" + QByteArray::number(target);
    socket.write("GET http://" + addr + "/local HTTP/1.1\r\nHost: " + addr +
                 "\r\nConnection: close\r\n\r\n");
    QByteArray response;
    while (socket.waitForReadyRead(2500)) {
        response += socket.readAll();
        if (response.size() > 16000)
            break;
    }
    return response;
}
QString run(const QList<QByteArray>& peers) {
    QTemporaryDir folder;
    QTcpServer available;
    if (!folder.isValid() || !available.listen(QHostAddress::LocalHost))
        return "temporary directory";
    auto port = available.serverPort(), origin = peers[2].toUShort();
    available.close();
    const std::filesystem::path path(folder.path().toStdWString());
    ReadOnlyControlLease lease(path);
    LocalProxyRuntime runtime(nuclearboat::bootstrap::readMemberCredentials, checkTcpService, port);
    auto store = [&] { return std::make_unique<SqliteCatalogStore>(path / "catalog.sqlite3"); };
    LocalProxySession session(runtime, lease, store);
    OfflineCatalog catalog(store(), {}, {}, std::make_shared<HttpsImportReader>(), &runtime,
                           &runtime);
    auto initial = catalog.load();
    if (!std::holds_alternative<OfflineSnapshot>(initial))
        return "load";
    auto state = std::get<OfflineSnapshot>(initial);
    auto versions = [&] { return CatalogVersions{state.catalogRevision, state.runtimeRevision}; };
    auto save = [&](OfflineResult result) {
        if (!std::holds_alternative<OfflineSnapshot>(result))
            return false;
        state = std::get<OfflineSnapshot>(result);
        return true;
    };
    RemoteSource url{"https://127.0.0.1:" + peers[0].toStdString() + "/sub"};
    auto preview = catalog.previewSubscription("Office", url, "", 500, {});
    if (auto* error = std::get_if<nuclearboat::foundation::ErrorCode>(&preview))
        return QString("https preview %1").arg(static_cast<int>(*error));
    if (!save(catalog.commitSubscription(std::get<HttpPreview>(preview).token, versions())) ||
        state.nodes.size() != 3)
        return "commit";
    if (!save(catalog.select(state.nodes[0].id, versions())))
        return "select";
    const auto id = *state.selected;
    ProbeTask tcp{{std::to_string(id), state.catalogRevision, 1, 1, ProbeMethod::Tcp},
                  {id, "127.0.0.1", peers[1].toUShort()},
                  std::chrono::steady_clock::now() + 3s};
    if (measureTcpEndpoint(tcp, {}).latencyStatus != LatencyStatus::Success)
        return "tcp";
    if (session.start({1, 1, id, state.catalogRevision + 1, state.runtimeRevision}))
        return "stale version";
    auto start = session.start({2, 2, id, state.catalogRevision, state.runtimeRevision});
    if (!start)
        return "start";
    auto gen = start.generation();
    std::vector<TimedTrafficSample> samples;
    auto release =
        runtime.traffic()->subscribe(gen, [&](auto sample) { samples.push_back(sample); });
    if (!release || runtime.poll({}) || samples.empty() || samples.back().gap)
        return "baseline";
    if (!through(port, origin).contains("Alpha"))
        return "rule";
    if (save(catalog.selectOnline(state.nodes[2].id, versions(), gen, {})) ||
        runtime.inspectSelection({}).activeNodeId != id || !through(port, origin).contains("Alpha"))
        return "unreachable candidate replaced active upstream";
    if (!save(catalog.selectOnline(state.nodes[1].id, versions(), gen, {})))
        return "online switch";
    if (!through(port, origin).contains("Bravo"))
        return "new upstream";
    if (!save(catalog.setRouteMode(ControlMode::Direct, versions(), gen, {}, {})))
        return "direct write";
    if (!through(port, origin).contains("Direct"))
        return "direct";
    if (!save(catalog.setRouteMode(ControlMode::Global, versions(), gen, {}, {})))
        return "global write";
    if (!through(port, origin).contains("Bravo"))
        return "global";
    if (!save(catalog.setRouteMode(ControlMode::Rule, versions(), gen, {}, {})))
        return "rule write";
    if (!save(catalog.refreshSubscription(state.subscriptions.front().id, versions(), gen, {}, {})))
        return "refresh";
    if (!through(port, origin).contains("Bravo"))
        return "refreshed upstream";
    if (runtime.poll({}) || samples.size() != 2 || samples.back().gap ||
        samples.back().downloadBytes <= samples.front().downloadBytes + 16384 ||
        samples.back().uploadBytes <= samples.front().uploadBytes)
        return "traffic";
    release();
    if (!session.stop() || !through(port, origin).isEmpty())
        return "stop";
    auto again =
        session.start({3, 3, *state.selected, state.catalogRevision, state.runtimeRevision});
    if (!again || again.generation() == gen || !through(port, origin).contains("Bravo") ||
        !session.stop())
        return "reopen";
    return {};
}
} // namespace
class LocalProxyTests final : public QObject {
    Q_OBJECT
private slots:
    void subscriptionThroughLiveCore() {
        QProcess peers;
        peers.start("python", {QFINDTESTDATA("../support/local-proxy-peers.py")});
        QTRY_VERIFY_WITH_TIMEOUT(peers.canReadLine(), 10000);
        auto inputs = peers.readLine().trimmed().split('|');
        QCOMPARE(inputs.size(), 4);
        // 临时信任根只装入本测试的 Qt 后端，避免 Windows 向外部查询临时签发者。
        QVERIFY(QSslSocket::setActiveBackend("openssl"));
        const auto defaults = QSslConfiguration::defaultConfiguration();
        auto ssl = defaults;
        auto certs = QSslCertificate::fromPath(QString::fromLocal8Bit(inputs[3]));
        QVERIFY(!certs.empty());
        ssl.addCaCertificates(certs);
        QSslConfiguration::setDefaultConfiguration(ssl);
        auto result = std::async(std::launch::async, run, inputs);
        QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(0s) == std::future_status::ready, 60000);
        QSslConfiguration::setDefaultConfiguration(defaults);
        peers.closeWriteChannel();
        QVERIFY(peers.waitForFinished(4000));
        QCOMPARE(result.get(), QString{});
    }
};
QTEST_GUILESS_MAIN(LocalProxyTests)
#include "local-proxy.e2e-tests.moc"
