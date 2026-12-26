// D04.2、D08.1、D19.1–3、D19.5–7 · 锁定进程只处理本测试的回环流量。没有系统代理写入能力。
// 验证 native-core。目标只认可受控上游插入的本轮标记，拒绝直达或错误认证。
#include "../support/http-measurement.hpp"
#include "../support/lease-environment.hpp"
#include "../support/loopback-shadowsocks.hpp"
#include "../support/loopback-socks5.hpp"
#include "../support/loopback-trojan.hpp"
#include "default-connection.hpp"
#include "lease-release.hpp"
#include "loopback-forwarding.hpp"
#include "managed-control.hpp"
#include "managed-credentials.hpp"
#include "startup-lease-inspection.hpp"
#include <QDirListing>
#include <QElapsedTimer>
#include <QFile>
#include <QNetworkProxy>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <QtTest/QTest>
#include <chrono>
#include <functional>
#include <future>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

using namespace nuclearboat::sdk::application;
using namespace nuclearboat::sdk::adapters;

enum class TestUpstream { Http, Vless, AnonymousSocks5, PasswordSocks5, Shadowsocks };
Q_DECLARE_METATYPE(TestUpstream)

namespace {
void receiveHeader(QTcpSocket* socket, auto consume) {
    QObject::connect(socket, &QTcpSocket::readyRead, socket,
                     [socket, consume, header = QByteArray{}]() mutable {
                         header += socket->readAll();
                         if (header.size() > 8192) {
                             socket->abort();
                             return;
                         }
                         if (!header.contains("\r\n\r\n"))
                             return;
                         QObject::disconnect(socket, &QTcpSocket::readyRead, nullptr, nullptr);
                         consume(header);
                     });
}
struct LocalPath {
    QTcpServer upstream, target;
    QByteArray stamp = QUuid::createUuid().toByteArray(QUuid::Id128);
    int tunnels{}, rejected{}, targetConnections{}, confirmed{};
    std::function<void(QTcpSocket*)> onHead;
    QUuid vless;
    std::optional<nuclearboat::tests::LoopbackSocks5> socks5;
    std::optional<nuclearboat::tests::LoopbackShadowsocks> shadowsocks;
    // HTTP 和 SOCKS5 握手成功后都只转发到测试自己创建的监听端口。
    void openTunnel(QTcpSocket* socket, const QByteArray& reply) {
        auto* remote = new QTcpSocket(socket);
        remote->setProxy(QNetworkProxy::NoProxy);
        QObject::connect(remote, &QTcpSocket::connected, socket, [this, socket, remote, reply] {
            receiveHeader(socket, [this, remote](QByteArray request) {
                request.insert(request.indexOf("\r\n\r\n"), "\r\nX-Test-Hop: " + stamp);
                remote->write(request);
            });
            socket->write(reply);
        });
        QObject::connect(remote, &QTcpSocket::readyRead, socket,
                         [socket, remote] { socket->write(remote->readAll()); });
        QObject::connect(remote, &QTcpSocket::disconnected, socket,
                         [socket] { socket->disconnectFromHost(); });
        remote->connectToHost(QHostAddress::LocalHost, target.serverPort());
    }
    // 测试服务器只接受本轮随机身份与唯一的 IPv4 回环目标，不转发任何外部请求。
    void acceptVless(QTcpSocket* socket) {
        receiveHeader(socket, [this, socket](const QByteArray& data) {
            const auto destination = target.serverPort();
            QByteArray expected(1, '\0');
            expected += vless.toRfc4122();
            expected += QByteArray::fromHex("0001");
            expected.append(char(destination >> 8)).append(char(destination & 255));
            expected += QByteArray::fromHex("017f000001");
            if (!data.startsWith(expected + "GET /probe ")) {
                ++rejected;
                socket->abort();
                return;
            }
            ++tunnels;
            auto* remote = new QTcpSocket(socket);
            remote->setProxy(QNetworkProxy::NoProxy);
            QObject::connect(remote, &QTcpSocket::connected, socket,
                             [this, remote, request = data.sliced(expected.size())]() mutable {
                                 request.insert(request.indexOf("\r\n\r\n"),
                                                "\r\nX-Test-Hop: " + stamp);
                                 remote->write(request);
                             });
            socket->write(QByteArray(2, '\0'));
            QObject::connect(remote, &QTcpSocket::readyRead, socket,
                             [socket, remote] { socket->write(remote->readAll()); });
            QObject::connect(remote, &QTcpSocket::disconnected, socket,
                             [socket] { socket->disconnectFromHost(); });
            remote->connectToHost(QHostAddress::LocalHost, destination);
        });
    }
    bool listen() {
        for (auto* server : {&target, &upstream}) {
            server->setProxy(QNetworkProxy::NoProxy);
            if (!server->listen(QHostAddress::LocalHost, 0))
                return false;
        }
        QObject::connect(&target, &QTcpServer::newConnection, &target, [this] {
            auto* socket = target.nextPendingConnection();
            ++targetConnections;
            receiveHeader(socket, [this, socket](const QByteArray& request) {
                if (!request.contains("X-Test-Hop: " + stamp + "\r\n")) {
                    socket->abort();
                    return;
                }
                if (onHead && request.startsWith("HEAD /probe HTTP/1.1\r\n")) {
                    onHead(socket);
                    return;
                }
                if (!request.startsWith("GET /probe ")) {
                    socket->abort();
                    return;
                }
                ++confirmed;
                socket->write(
                    "HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(stamp.size()) +
                    "\r\nConnection: close\r\n\r\n" + stamp);
                socket->disconnectFromHost();
            });
        });
        QObject::connect(&upstream, &QTcpServer::newConnection, &upstream, [this] {
            auto* socket = upstream.nextPendingConnection();
            if (shadowsocks)
                return shadowsocks->accept(socket, target.serverPort(), stamp,
                                           [this] { ++tunnels; });
            if (!vless.isNull())
                return acceptVless(socket);
            if (socks5)
                return socks5->accept(socket, target.serverPort(), [this, socket] {
                    ++tunnels;
                    openTunnel(socket, QByteArray::fromHex("050000017f0000010000"));
                });
            receiveHeader(socket, [this, socket](const QByteArray& request) {
                auto expected =
                    "CONNECT 127.0.0.1:" + QByteArray::number(target.serverPort()) + " ";
                if (!request.startsWith(expected)) {
                    socket->abort();
                    return;
                }
                ++tunnels;
                // 只有字段名忽略大小写。认证内容逐字节核对。
                const auto auth = request.toLower().indexOf("\r\nproxy-authorization: ");
                if (auth < 0 ||
                    !request.sliced(auth + QByteArrayLiteral("\r\nproxy-authorization: ").size())
                         .startsWith("Basic " + QByteArray("fixture:test").toBase64() + "\r\n")) {
                    ++rejected;
                    socket->write(
                        "HTTP/1.1 407 Proxy Authentication Required\r\nContent-Length: 0\r\n\r\n");
                    socket->disconnectFromHost();
                    return;
                }
                openTunnel(socket, "HTTP/1.1 200 Connection established\r\n\r\n");
            });
        });
        return true;
    }
};

bool sendProbe(quint16 entry, quint16 target, const QByteArray& stamp,
               const std::function<bool()>& checkListeners = {}) {
    QTcpSocket socket;
    socket.setProxy(QNetworkProxy::NoProxy);
    socket.connectToHost(QHostAddress::LocalHost, entry);
    if (!socket.waitForConnected(2000))
        return false;
    const auto address = "127.0.0.1:" + QByteArray::number(target);
    socket.write("GET http://" + address + "/probe HTTP/1.1\r\nHost: " + address +
                 "\r\nConnection: close\r\n\r\n");
    if (checkListeners) {
        if (socket.bytesToWrite() && !socket.waitForBytesWritten(2000))
            return false;
        if (!checkListeners())
            return false;
    }
    QByteArray response;
    QElapsedTimer timer;
    timer.start();
    while (response.size() < 16384 && timer.elapsed() < 4000) {
        if (!socket.bytesAvailable() && !socket.waitForReadyRead(500)) {
            if (socket.state() == QTcpSocket::UnconnectedState)
                break;
            continue;
        }
        response += socket.readAll();
        if (response.startsWith("HTTP/1.1 200 ") && response.endsWith("\r\n\r\n" + stamp))
            return true;
    }
    return false;
}
} // namespace

class ManagedForwardingTests final : public QObject {
    Q_OBJECT
private slots:
    void trojanTls_data() {
        QTest::addColumn<bool>("trust");
        QTest::addColumn<bool>("mismatch");
        QTest::addColumn<bool>("domain");
        QTest::addColumn<bool>("vless");
        QTest::addColumn<bool>("tcpFastOpen");
        QTest::newRow("default-untrusted") << false << false << false << false << false;
        QTest::newRow("temporary-root") << true << false << false << false << false;
        QTest::newRow("wrong-host") << true << true << false << false << false;
        QTest::newRow("trojan-domain") << true << false << true << false << false;
        QTest::newRow("trojan-wrong-domain") << true << true << true << false << false;
        QTest::newRow("vless-address") << true << false << false << true << false;
        QTest::newRow("vless-wrong-host") << true << true << false << true << false;
        QTest::newRow("vless-domain") << true << false << true << true << false;
        QTest::newRow("vless-wrong-domain") << true << true << true << true << false;
        QTest::newRow("trojan-tfo") << true << false << true << false << true;
        QTest::newRow("vless-tls-tfo") << true << false << true << true << true;
    }

    void trojanTls() {
        QFETCH(bool, trust);
        QFETCH(bool, mismatch);
        QFETCH(bool, domain);
        QFETCH(bool, vless);
        QFETCH(bool, tcpFastOpen);
        using Error = TrojanTestControl::CertificateError;
        const auto expected = !trust      ? Error::Untrusted
                              : !mismatch ? Error::None
                              : domain    ? Error::WrongName
                                          : Error::WrongHost;
        const std::string certificateName = !domain    ? ""
                                            : mismatch ? "wrong.invalid"
                                                       : "peer.invalid";
        const auto before = readDefaultConnection();
        QTemporaryDir root, prior, peerRoot;
        QVERIFY(before && root.isValid() && prior.isValid() && peerRoot.isValid());
        const auto home = std::filesystem::path(root.path().toStdWString());
        ReadOnlyControlLease lease(std::filesystem::path(prior.path().toStdWString()));
        const auto identity = QUuid::createUuid();
        const auto credential = identity.toByteArray(vless ? QUuid::WithoutBraces : QUuid::Id128);
        const auto stamp = QUuid::createUuid().toByteArray(QUuid::Id128);
        QProcess peer;
        QProcessEnvironment environment;
        environment.insert("SystemRoot", qEnvironmentVariable("SystemRoot"));
        environment.insert("TEMP", peerRoot.path());
        environment.insert("TMP", peerRoot.path());
        peer.setProcessEnvironment(environment);
        peer.setWorkingDirectory(peerRoot.path());
        peer.setCreateProcessArgumentsModifier(
            [](QProcess::CreateProcessArguments* args) { args->flags |= CREATE_NO_WINDOW; });
        peer.start(QCoreApplication::applicationDirPath() +
                   "/../tests/loopback-peer/nuclearboat-trojan-peer.exe");
        QVERIFY(peer.waitForStarted(5000));
        const auto options = QJsonObject{{"password", identity.toString(QUuid::Id128)},
                                         {"stamp", QString::fromLatin1(stamp)},
                                         {"mismatch", mismatch},
                                         {"domain", domain},
                                         {"vless", vless}};
        const auto input = QJsonDocument(options).toJson(QJsonDocument::Compact) + '\n';
        QVERIFY(peer.write(input) == input.size());
        QTRY_VERIFY_WITH_TIMEOUT(peer.canReadLine(), 5000);
        const auto ready = QJsonDocument::fromJson(peer.readLine(8192)).object();
        const int upstream = ready.value("upstream").toInt();
        const int target = ready.value("target").toInt();
        const auto ca = ready.value("root").toString().toLatin1();
        QVERIFY(upstream > 1023 && upstream <= 65535 && target > 1023 && target <= 65535 &&
                upstream != target && !ca.isEmpty());

        bool released = false;
        int probes = 0, checks = 0;
        auto observed = Error::None;
        auto result = ForwardingResult::Failed;
        std::unique_ptr<QThread> thread(QThread::create([&] {
            LoopbackForwarding forwarding(lease);
            TrojanTestControl* service = nullptr;
            result = forwarding.verify(
                [&](unsigned attempt) -> std::unique_ptr<ControlServicePort> {
                    const auto dir = home / std::to_wstring(attempt);
                    QTcpServer free;
                    free.setProxy(QNetworkProxy::NoProxy);
                    if (!std::filesystem::create_directory(dir) ||
                        !free.listen(QHostAddress::LocalHost, 0))
                        return {};
                    const auto port = free.serverPort();
                    free.close();
                    auto owner = TrojanTestControl::create(dir, port, upstream, credential,
                                                           trust ? ca : QByteArray{}, vless,
                                                           certificateName, tcpFastOpen);
                    service = owner.get();
                    return owner;
                },
                [&](quint16 port) {
                    ++probes;
                    const auto id = service->activeService();
                    const auto owned = [&] {
                        if (!id || id->httpPort != port || !service->ownsController(*id))
                            return false;
                        ++checks;
                        return true;
                    };
                    if (!owned())
                        return false;
                    const bool ok = sendProbe(port, target, stamp, owned);
                    if (!ok)
                        observed = service->certificateError();
                    return owned() && ok;
                });
            released = forwarding.release();
        }));
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(thread->isFinished(), 65000);
        thread->wait();
        peer.closeWriteChannel();
        QVERIFY(peer.waitForFinished(8000) && peer.exitStatus() == QProcess::NormalExit &&
                peer.exitCode() == 0);
        const auto counts = QJsonDocument::fromJson(peer.readLine(4096)).object();
        const auto count = [&](const char* key) { return counts.value(key).toInt(-1); };
        qInfo() << "certificate-error" << int(observed) << "certificate-alerts"
                << count("certificateAlerts") << "client-hello" << count("hellos") << "matching-sni"
                << count("matchingSNI") << "handshake-error" << count("handshakeError")
                << "handshake-ms" << count("handshakeMillis") << "TLS" << count("handshakes")
                << "verified" << count("verified") << "target-connections"
                << count("targetConnections") << "replies" << count("replies") << "failures"
                << count("failed") << "tcp-only-checks" << checks << "verified-tfo-setting"
                << (probes == 1 ? int(tcpFastOpen) : -1);
        const auto after = readDefaultConnection();
        QVERIFY(after && *before == *after && released);
        QCOMPARE(probes, 1);
        QCOMPARE(checks, 3);
        QCOMPARE(observed, expected);
        QVERIFY(count("hellos") > 0);
        QCOMPARE(count("matchingSNI"), count("hellos"));
        const bool valid = expected == Error::None;
        QCOMPARE(result, valid ? ForwardingResult::Passed : ForwardingResult::Failed);
        QCOMPARE(count("failed"), 0);
        QVERIFY(valid ? count("certificateAlerts") == 0 : count("certificateAlerts") > 0);
        for (const auto* key :
             {"handshakes", "verified", "targetConnections", "accepted", "replies"})
            QCOMPARE(count(key), valid ? 1 : 0);
    }

    void httpProbeRequiresTheReadyGenerationAndUsesOnlyTheAuthorizedMember() {
        using namespace std::chrono_literals;
        using Clock = std::chrono::steady_clock;
        QTemporaryDir root, prior;
        QVERIFY(root.isValid() && prior.isValid());
        const auto home = std::filesystem::path(root.path().toStdWString());
        ReadOnlyControlLease lease(std::filesystem::path(prior.path().toStdWString()));
        std::stop_source cancel;
        std::promise<void> pendingHead;
        auto waitingForRelease = pendingHead.get_future();
        int heads = 0;
        LocalPath path;
        path.onHead = [&](QTcpSocket* socket) {
            switch (++heads) {
            case 1: // M20
            case 2: // M26 → M17 → M20
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                socket->disconnectFromHost();
                break;
            case 3:
                // 锁定版本的 URLTest 只在请求失败时返回错误。目标直接返回 HTTP 503
                // 仍算完成了一次 HEAD，因此用无响应断流触发控制面的 503。
                socket->abort();
                break;
            case 4:
                break; // 等待内核测试超时，不发送响应。
            case 5:
                (void)cancel.request_stop(); // 只有目标实际收到本次 HEAD 后才取消。
                break;
            case 6:
                pendingHead.set_value(); // 保持请求在途，直到控制线程归还进程。
                break;
            default:
                socket->abort();
            }
        };
        QVERIFY(path.listen());
        const auto target = path.target.serverPort();
        const auto stamp = path.stamp;
        LocalNode node{2, "127.0.0.1", path.upstream.serverPort(), "fixture"};
        const auto authentication = protectNodeAuthentication(node, "fixture", "test");
        QVERIFY(authentication);
        const ManagedRoutePlan plan{2, 2, 1, 2, {{2, node.host, node.port, *authentication}}};
        const auto before = readDefaultConnection();
        QVERIFY(before);
        struct Observation {
            const char* branch;
            ProbeIdentity identity;
            LatencyStatus expected;
            LatencyResult actual;
        };
        std::vector<Observation> observations;
        ForwardingResult result{};
        bool batch = false, released = false, missingExecutor = false, launchedEarly = false;
        bool inFlightAtRelease = false, revokedPromptly = false;
        std::unique_ptr<QThread> thread(QThread::create([&] {
            std::uint64_t sample = 0;
            auto task = [&](std::chrono::milliseconds budget = 4s) {
                return ProbeTask{{"2", plan.catalogRevision, 7, ++sample, ProbeMethod::Http},
                                 {2},
                                 Clock::now() + budget};
            };
            auto check = [&](const char* branch, const ProbeService::Executor& execute,
                             const ProbeTask& input, LatencyStatus expected,
                             std::stop_token stop = {}) {
                if (!execute) {
                    missingExecutor = true;
                    return;
                }
                observations.push_back({branch, input.identity, expected, execute(input, stop)});
            };
            LoopbackForwarding forwarding(lease);
            ManagedControl* active = nullptr;
            ProbeService::Executor cold, ready;
            std::future<LatencyResult> lastProbe;
            ProbeTask pending{};
            result = forwarding.verify(
                [&](unsigned attempt) -> std::unique_ptr<ControlServicePort> {
                    const auto dir = home / std::to_wstring(attempt);
                    QTcpServer free;
                    free.setProxy(QNetworkProxy::NoProxy);
                    if (!std::filesystem::create_directory(dir) ||
                        !free.listen(QHostAddress::LocalHost, 0))
                        return {};
                    const auto port = free.serverPort();
                    free.close();
                    auto service = ManagedControl::forRouting(
                        dir, plan, nuclearboat::bootstrap::readMemberCredentials, port);
                    if (!service)
                        return {};
                    cold = service->httpProbe(target);
                    check("before launch", cold, task(), LatencyStatus::Unavailable);
                    launchedEarly |= service->activeService().has_value();
                    active = service.get();
                    return service;
                },
                [&](quint16 entry) {
                    // active 只在本次 verify 的探测回调内有效。先后 GET 证明出口仍经过同一上游。
                    const auto identity = active->activeService();
                    if (!identity || !sendProbe(entry, target, stamp))
                        return false;
                    check("old capability", cold, task(), LatencyStatus::Unavailable);
                    ready = active->httpProbe(target);
                    if (!ready)
                        return false;
                    auto stale = task();
                    --stale.identity.catalogRevision;
                    check("stale catalog", ready, stale, LatencyStatus::Unavailable);
                    auto absent = task();
                    absent.identity.nodeId = "3";
                    absent.target.nodeId = 3;
                    check("unknown member", ready, absent, LatencyStatus::Unavailable);
                    check("control port", active->httpProbe(identity->controlPort), task(),
                          LatencyStatus::Unavailable);
                    check("HTTP entry", active->httpProbe(entry), task(),
                          LatencyStatus::Unavailable);
                    check("upstream port", active->httpProbe(plan.members.front().port), task(),
                          LatencyStatus::Unavailable);
                    const auto exitProbe = active->activeExitProbe(target);
                    check("cannot promote manual", exitProbe, task(), LatencyStatus::Unavailable);
                    auto live = task();
                    live.identity.purpose = ProbePurpose::ActiveExit;
                    live.identity.generation = identity->generation + 1;
                    check("other generation", exitProbe, live, LatencyStatus::Unavailable);
                    live.identity.generation = identity->generation;
                    check("cannot repurpose manual executor", ready, live,
                          LatencyStatus::Unavailable);
                    check("active exit", exitProbe, live, LatencyStatus::Success);
                    batch = nuclearboat::tests::runHttpBatch(ready, plan);
                    check("upstream EOF", ready, task(), LatencyStatus::Failed);
                    check("no response", ready, task(1500ms), LatencyStatus::Timeout);
                    check("cancel in flight", ready, task(), LatencyStatus::Cancelled,
                          cancel.get_token());
                    if (active->activeService() != identity || !active->ownsController(*identity) ||
                        !sendProbe(entry, target, stamp))
                        return false;
                    // verify 在本回调返回后立即核实归属并 release。不得从探测线程调用控制对象。
                    pending = task(5s);
                    lastProbe = std::async(std::launch::async,
                                           [ready, pending] { return ready(pending, {}); });
                    inFlightAtRelease =
                        waitingForRelease.wait_for(3s) == std::future_status::ready &&
                        lastProbe.wait_for(0ms) == std::future_status::timeout;
                    return inFlightAtRelease;
                });
            released = forwarding.release();
            if (lastProbe.valid()) {
                observations.push_back({"release in flight", pending.identity,
                                        LatencyStatus::Unavailable, lastProbe.get()});
                // 至少提前一秒收束，排除等待任务期限后才返回不可用的情况。
                revokedPromptly = Clock::now() < pending.deadline - 1s;
            }
            check("after release", ready, task(), LatencyStatus::Unavailable);
        }));
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(thread->isFinished(), 65000);
        thread->wait();
        const auto after = readDefaultConnection();
        QVERIFY(after && *before == *after);
        QVERIFY(released && !launchedEarly && !missingExecutor);
        QCOMPARE(result, ForwardingResult::Passed);
        for (const auto& row : observations) {
            QVERIFY2(row.actual.identity == row.identity, row.branch);
            QVERIFY2(row.actual.latencyStatus == row.expected, row.branch);
            if (row.expected == LatencyStatus::Success)
                QVERIFY2(row.actual.latencyMs.value_or(0) > 0, row.branch);
            else
                QVERIFY2(!row.actual.latencyMs, row.branch);
        }
        QVERIFY(batch && cancel.stop_requested());
        QVERIFY(inFlightAtRelease && revokedPromptly);
        QCOMPARE(path.rejected, 0);
        QCOMPARE(path.confirmed, 2);
        QCOMPARE(heads, 6);
        QCOMPARE(path.tunnels, 8);
    }

    void fallbackOnlyProbesAuthorizedLoopbackMembers() {
        QTemporaryDir work, state;
        QVERIFY(work.isValid() && state.isValid());
        const auto root = std::filesystem::path(work.path().toStdWString());
        ReadOnlyControlLease lease(std::filesystem::path(state.path().toStdWString()));
        LocalPath path;
        int heads = 0;
        path.onHead = [&](QTcpSocket* socket) {
            ++heads;
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            socket->disconnectFromHost();
        };
        QVERIFY(path.listen());
        LocalNode node{2, "127.0.0.1", path.upstream.serverPort(), "fixture"};
        const auto authentication = protectNodeAuthentication(node, "fixture", "test");
        QVERIFY(authentication);
        const auto target = path.target.serverPort();
        ManagedRoutePlan plan{
            3, 2, 1, 3, {{2, node.host, node.port, *authentication}, {3, node.host, node.port}}};
        bool denied{}, verified{}, released{};
        std::unique_ptr<QThread> thread(QThread::create([&] {
            auto service = ManagedControl::forRouting(
                root, plan, nuclearboat::bootstrap::readMemberCredentials);
            if (!service)
                return;
            ControlSession session(*service, lease);
            if (session.start() == ControlResult::Ready) {
                auto identity = service->activeService();
                auto probe = service->fallbackProbe(target, 17);
                if (identity && probe) {
                    ProbeTask task{{"2", 3, 1, 1, ProbeMethod::Http, ProbePurpose::Fallback,
                                    identity->generation, 18},
                                   {2},
                                   std::chrono::steady_clock::now() + std::chrono::seconds(4)};
                    denied = probe(task, {}).latencyStatus == LatencyStatus::Unavailable;
                    task.identity.probeTargetId = 17;
                    const auto result = probe(task, {});
                    verified = result.identity == task.identity &&
                               result.latencyStatus == LatencyStatus::Success;
                }
            }
            released = session.release();
        }));
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(thread->isFinished(), 30000);
        thread->wait();
        QVERIFY(denied && verified && released);
        QCOMPARE(heads, 1);
        QCOMPARE(path.tunnels, 1);
    }

    void matchedLeaseIsRequiredEvenIfControlSessionAsksToStop() {
        QTemporaryDir work, state;
        QVERIFY(work.isValid() && state.isValid());
        const auto root = std::filesystem::path(work.path().toStdWString());
        ReadOnlyControlLease standby(std::filesystem::path(state.path().toStdWString()));
        QTcpServer upstream;
        upstream.setProxy(QNetworkProxy::NoProxy);
        QVERIFY(upstream.listen(QHostAddress::LocalHost, 0));
        ManagedRoutePlan plan{2, 2, 1, 2, {{2, "127.0.0.1", upstream.serverPort()}}};
        bool running = false, kept = false, returned = false;
        std::unique_ptr<QThread> thread(QThread::create([&] {
            QTcpServer free;
            free.setProxy(QNetworkProxy::NoProxy);
            if (!free.listen(QHostAddress::LocalHost, 0))
                return;
            const auto port = free.serverPort();
            free.close();
            auto service = ManagedControl::forRouting(root, plan, {}, port);
            if (!service)
                return;
            ControlSession session(*service, standby);
            if (session.start() != ControlResult::Ready)
                return;
            auto id = *service->activeService();
            nuclearboat::tests::LeaseEnvironment fake;
            fake.binding = {88, id.generation, 99, id.controlPort, id.httpPort};
            LeaseTransaction lease(fake, fake, &fake);
            if (!service->bindLease(fake.binding) ||
                lease.acquire(fake.binding) != Acquisition::Held)
                return;
            running = !session.release() && service->ownsController(id);
            LeaseRelease release(fake.binding, lease, *service);
            fake.atRead = [&] {
                if (fake.stored && fake.stored->phase == LeasePhase::Settled)
                    fake.current = fake.stored->planned;
            };
            kept = !release.release() && !release.confirmation() && service->ownsController(id);
            fake.atRead = {};
            fake.current = fake.original;
            returned = release.release() && release.confirmation() && !service->activeService() &&
                       fake.writes == 2;
        }));
        thread->start();
        thread->wait();
        QVERIFY(running && kept && returned);
        QVERIFY(!upstream.hasPendingConnections());
    }

    void explicitHttp_data() {
        QTest::addColumn<TestUpstream>("kind");
        QTest::addColumn<int>("conflicts");
        QTest::addColumn<bool>("authorized");
        QTest::addColumn<bool>("tcpFastOpen");
        QTest::newRow("vless-tcp") << TestUpstream::Vless << 0 << true << false;
        QTest::newRow("single-core") << TestUpstream::Http << 0 << true << false;
        QTest::newRow("fresh-port-after-conflict") << TestUpstream::Http << 1 << true << false;
        QTest::newRow("no-authentication") << TestUpstream::Http << 0 << false << false;
        QTest::newRow("port-exhaustion") << TestUpstream::Http << 3 << true << false;
        QTest::newRow("socks5-anonymous") << TestUpstream::AnonymousSocks5 << 0 << true << false;
        QTest::newRow("socks5-authenticated") << TestUpstream::PasswordSocks5 << 0 << true << false;
        QTest::newRow("socks5-wrong-password")
            << TestUpstream::PasswordSocks5 << 0 << false << false;
        QTest::newRow("shadowsocks-aes-128-gcm") << TestUpstream::Shadowsocks << 0 << true << false;
        QTest::newRow("shadowsocks-wrong-password")
            << TestUpstream::Shadowsocks << 0 << false << false;
        QTest::newRow("http-tfo") << TestUpstream::Http << 0 << true << true;
        QTest::newRow("socks5-tfo") << TestUpstream::PasswordSocks5 << 0 << true << true;
        QTest::newRow("shadowsocks-tfo") << TestUpstream::Shadowsocks << 0 << true << true;
        QTest::newRow("vless-tfo") << TestUpstream::Vless << 0 << true << true;
    }
    void explicitHttp() {
        QFETCH(TestUpstream, kind);
        QFETCH(int, conflicts);
        QFETCH(bool, authorized);
        QFETCH(bool, tcpFastOpen);
        QTemporaryDir root, prior;
        QVERIFY(root.isValid() && prior.isValid());
        LocalPath path;
        QVERIFY(path.listen());
        QTcpServer occupied;
        occupied.setProxy(QNetworkProxy::NoProxy);
        QVERIFY(occupied.listen(QHostAddress::LocalHost, 0));
        const auto busyPort = occupied.serverPort();
        const auto target = path.target.serverPort(), upstream = path.upstream.serverPort();
        const auto stamp = path.stamp;
        const auto home = std::filesystem::path(root.path().toStdWString());
        ReadOnlyControlLease lease(std::filesystem::path(prior.path().toStdWString()));
        const auto before = readDefaultConnection();
        QVERIFY(before);
        int attempts = 0, probes = 0, tcpOnlyChecks = 0;
        qint64 elapsed = 0, transfer = 0;
        ForwardingResult result{};
        bool released = false;
        LocalNode node{2, "127.0.0.1", upstream, "fixture"};
        if (kind == TestUpstream::AnonymousSocks5 || kind == TestUpstream::PasswordSocks5) {
            path.socks5.emplace();
            path.socks5->requirePassword = kind == TestUpstream::PasswordSocks5;
            node.passwordProtocol = LocalPasswordProtocol::Socks5;
        }
        if (kind == TestUpstream::Vless) {
            path.vless = QUuid::createUuid();
            node.vless = LocalVlessOptions{false};
            node.vless->tcpFastOpen = tcpFastOpen;
        } else {
            node.passwordTcpFastOpen = tcpFastOpen;
        }
        if (kind == TestUpstream::Shadowsocks) {
            path.shadowsocks.emplace();
            node.passwordProtocol = LocalPasswordProtocol::ShadowsocksAes128Gcm;
            auto password = path.shadowsocks->password;
            if (!authorized)
                password += "-wrong";
            const auto authentication = protectNodeAuthentication(node, {}, password.toStdString());
            QVERIFY(authentication);
            node.authentication = *authentication;
        } else if (kind != TestUpstream::AnonymousSocks5) {
            const auto authentication =
                node.vless
                    ? protectNodeAuthentication(
                          node, {}, path.vless.toString(QUuid::WithoutBraces).toStdString())
                    : protectNodeAuthentication(node, "fixture", authorized ? "test" : "bad");
            QVERIFY(authentication);
            node.authentication = *authentication;
        }
        ManagedRoutePlan plan{2, 2, 1, 2, {{2, node.host, upstream, node.authentication}}};
        plan.members.front().passwordTcpFastOpen = node.passwordTcpFastOpen;
        if (node.vless) {
            plan.members.front().vless = ManagedVlessOptions{false};
            plan.members.front().vless->tcpFastOpen = node.vless->tcpFastOpen;
        }
        if (path.socks5)
            plan.members.front().passwordProtocol = ManagedPasswordProtocol::Socks5;
        if (path.shadowsocks)
            plan.members.front().passwordProtocol = ManagedPasswordProtocol::ShadowsocksAes128Gcm;
        std::unique_ptr<QThread> thread(QThread::create([&] {
            LoopbackForwarding forwarding(lease);
            ManagedControl* active = nullptr;
            QElapsedTimer timer;
            timer.start();
            result = forwarding.verify(
                [&](unsigned attempt) -> std::unique_ptr<ControlServicePort> {
                    ++attempts;
                    const auto dir = home / std::to_wstring(attempt);
                    if (!std::filesystem::create_directory(dir))
                        return {};
                    QTcpServer available;
                    available.setProxy(QNetworkProxy::NoProxy);
                    if (!available.listen(QHostAddress::LocalHost, 0))
                        return {};
                    const auto port = attempt < static_cast<unsigned>(conflicts)
                                          ? busyPort
                                          : available.serverPort();
                    available.close();
                    auto service = ManagedControl::forRouting(
                        dir, plan, nuclearboat::bootstrap::readMemberCredentials, port);
                    active = service.get();
                    return service;
                },
                [&](quint16 port) {
                    ++probes;
                    // 仅在本轮回调持有 active。ownsController 核对同代 PID 的双栈 TCP/UDP 表，
                    // 只接受两个回环 TCP 监听。即使上游拒绝认证也要核对发送后的状态。
                    const auto identity = active->activeService();
                    auto checkListeners = [&] {
                        if (!identity || identity->httpPort != port ||
                            !active->ownsController(*identity))
                            return false;
                        ++tcpOnlyChecks;
                        return true;
                    };
                    if (port == busyPort || !checkListeners())
                        return false;
                    QElapsedTimer transaction;
                    transaction.start();
                    const bool ok = sendProbe(port, target, stamp, checkListeners);
                    transfer = transaction.nsecsElapsed() / 1000;
                    return checkListeners() && ok;
                });
            elapsed = timer.elapsed();
            released = forwarding.release();
        }));
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(thread->isFinished(), 65000);
        thread->wait();
        qInfo() << "attempts" << attempts << "probes" << probes << "tunnels" << path.tunnels
                << "target" << path.confirmed << "tcp-only-checks" << tcpOnlyChecks
                << "verified-tfo-setting" << (probes == 1 ? int(tcpFastOpen) : -1)
                << "transfer-with-check-us" << transfer << "managed-ms" << elapsed << "result"
                << int(result);
        const auto after = readDefaultConnection();
        QVERIFY(after && *before == *after);
        QVERIFY(released && !occupied.hasPendingConnections());
        QCOMPARE(attempts, (std::min)(conflicts + 1, 3));
        QCOMPARE(probes, conflicts == 3 ? 0 : 1);
        QCOMPARE(tcpOnlyChecks, 3 * probes);
        if (path.shadowsocks) {
            const auto& peer = *path.shadowsocks;
            qInfo() << "tag-rejections" << peer.rejected << "target-connections"
                    << path.targetConnections << "encrypted-replies" << peer.replies;
            QCOMPARE(peer.errors, 0);
            QCOMPARE(peer.malformed, 0);
            QCOMPARE(peer.replies, authorized ? 1 : 0);
            QCOMPARE(path.targetConnections, authorized ? 1 : 0);
            if (authorized) {
                QCOMPARE(peer.rejected, 0);
            } else {
                QVERIFY(peer.rejected > 0);
                QCOMPARE(path.tunnels, 0);
            }
            // 在本代进程释放后，仅检查测试独占工作区。两种测试口令共享同一随机前缀。
            using Flag = QDirListing::IteratorFlag;
            for (const auto& entry : QDirListing(root.path(), Flag::Recursive | Flag::FilesOnly |
                                                                  Flag::IncludeHidden)) {
                QFile file(entry.filePath());
                QVERIFY(!entry.isSymLink() && file.open(QFile::ReadOnly));
                const auto bytes = file.readAll();
                QVERIFY(file.error() == QFile::NoError && !bytes.contains(peer.password));
            }
        }
        if (path.socks5) {
            QCOMPARE(path.socks5->malformed, 0);
            QCOMPARE(path.socks5->authenticated,
                     path.socks5->requirePassword && authorized ? 1 : 0);
            if (authorized)
                QCOMPARE(path.socks5->denied, 0);
            else {
                QVERIFY(path.socks5->denied > 0);
                QCOMPARE(path.tunnels, 0);
            }
        }
        if (conflicts == 3) {
            QCOMPARE(result, ForwardingResult::PortsExhausted);
            QCOMPARE(path.tunnels, 0);
        } else if (!authorized) {
            QCOMPARE(result, ForwardingResult::Failed);
            if (!path.socks5 && !path.shadowsocks)
                QVERIFY(path.rejected > 0);
            QCOMPARE(path.confirmed, 0);
        } else {
            QCOMPARE(result, ForwardingResult::Passed);
            QCOMPARE(path.confirmed, 1);
            QCOMPARE(path.tunnels, 1);
        }
    }
};
QTEST_GUILESS_MAIN(ManagedForwardingTests)
#include "managed-forwarding.e2e-tests.moc"
