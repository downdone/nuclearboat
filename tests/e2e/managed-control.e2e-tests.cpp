// D02.2 · 真实受管服务只开本机鉴权控制入口。反例使用本测试的临时回环服务器。
// 验证 CTest native-core。所有控制请求均在独立工作线程执行，无业务目录、系统写入和真实节点。
#include "managed-control.hpp"
#include "control-selection.hpp"
#include "control-session.hpp"
#include "controller-channel.hpp"
#include "managed-credentials.hpp"
#include "offline-catalog.hpp"
#include "sqlite-catalog-store.hpp"
#include "startup-lease-inspection.hpp"
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest/QTest>
#include <filesystem>
#include <memory>
#include <vector>

using namespace nuclearboat::sdk::application;
using namespace nuclearboat::sdk::adapters;
class ManagedControlTests final : public QObject {
    Q_OBJECT
private slots:
    void sameNameAfterRestartUsesStoredSecondId() {
        QTemporaryDir db, root, prior;
        QVERIFY(db.isValid() && root.isValid() && prior.isValid());
        const auto file = std::filesystem::path(db.path().toStdWString()) / L"temp.sqlite";
        std::optional<ManagedRoutePlan> stored;
        {
            OfflineCatalog catalog(std::make_unique<SqliteCatalogStore>(file));
            QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.load()));
            auto first = catalog.preview("127.0.0.1", 8181, "同名");
            QVERIFY(std::holds_alternative<HttpPreview>(first));
            QVERIFY(std::holds_alternative<OfflineSnapshot>(
                catalog.commit(std::get<HttpPreview>(first).token, {1, 1})));
            auto second = catalog.preview("127.0.0.1", 8182, "同名", "test-user", "test-password");
            QVERIFY(std::holds_alternative<HttpPreview>(second));
            QVERIFY(std::holds_alternative<OfflineSnapshot>(
                catalog.commit(std::get<HttpPreview>(second).token, {2, 2})));
            QVERIFY(std::holds_alternative<OfflineSnapshot>(catalog.select(3, {3, 2})));
            auto result = catalog.prepareRouting({3, 3}, 1);
            QVERIFY(std::holds_alternative<ManagedRoutePlan>(result));
            stored = std::get<ManagedRoutePlan>(result);
        }
        OfflineCatalog reopened(std::make_unique<SqliteCatalogStore>(file));
        QVERIFY(std::holds_alternative<OfflineSnapshot>(reopened.load()));
        auto result = reopened.prepareRouting({3, 3}, 1);
        auto* plan = std::get_if<ManagedRoutePlan>(&result);
        QVERIFY(plan && *plan == *stored && plan->selectedId == 3);
        const auto work = std::filesystem::path(root.path().toStdWString());
        auto altered = *plan;
        ++altered.members.back().port;
        QVERIFY(!ManagedControl::forRouting(work, altered,
                                            nuclearboat::bootstrap::readMemberCredentials));
        exercisePlan(work, std::filesystem::path(prior.path().toStdWString()), *plan);
    }
    void temporaryFallbackReadsBackTheActualExit() {
        QTemporaryDir root, prior;
        QVERIFY(root.isValid() && prior.isValid());
        ManagedRoutePlan plan{3, 3, 1, 3, {{2, "127.0.0.1", 8080}, {3, "127.0.0.1", 8081}}};
        plan.fallbackNodeId = 2;
        exercisePlan(std::filesystem::path(root.path().toStdWString()),
                     std::filesystem::path(prior.path().toStdWString()), plan);
    }
    void directModeRetainsTheManagedEntryAndSelectors() {
        QTemporaryDir root, prior;
        QVERIFY(root.isValid() && prior.isValid());
        ManagedRoutePlan plan{3, 3, 1, 3, {{2, "127.0.0.1", 8080}, {3, "127.0.0.1", 8081}}};
        plan.routeMode = ControlMode::Direct;
        exercisePlan(std::filesystem::path(root.path().toStdWString()),
                     std::filesystem::path(prior.path().toStdWString()), plan);
    }
    void globalModeReadsBackBothSelectors() {
        QTemporaryDir root, prior;
        QVERIFY(root.isValid() && prior.isValid());
        ManagedRoutePlan plan{3, 3, 1, 3, {{2, "127.0.0.1", 8080}, {3, "127.0.0.1", 8081}}};
        plan.routeMode = ControlMode::Global;
        exercisePlan(std::filesystem::path(root.path().toStdWString()),
                     std::filesystem::path(prior.path().toStdWString()), plan);
    }
    void activatedProfileReadsBackEveryOrderedRule() {
        QTemporaryDir root, prior;
        QVERIFY(root.isValid() && prior.isValid());
        ManagedRoutePlan plan{3, 3, 1, 2, {{2, "127.0.0.1", 8080}}};
        plan.activeProfileId = 3;
        plan.routingRules = "DOMAIN,profile-probe.invalid,DIRECT\n"
                            "DOMAIN-SUFFIX,example.invalid,REJECT\nMATCH,PROXY\n";
        exercisePlan(std::filesystem::path(root.path().toStdWString()),
                     std::filesystem::path(prior.path().toStdWString()), plan);
    }
    void fullManualDirectoryPassesPreflightAndReadback() {
        QTemporaryDir root, prior;
        QVERIFY(root.isValid() && prior.isValid());
        ManagedRoutePlan plan{501, 2, 1, 501, {}};
        for (std::uint64_t id = 2; id <= 501; ++id)
            plan.members.push_back({id, "127.0.0.1", 8080});
        exercisePlan(std::filesystem::path(root.path().toStdWString()),
                     std::filesystem::path(prior.path().toStdWString()), plan);
    }

private:
    static void exercisePlan(const std::filesystem::path& work, const std::filesystem::path& prior,
                             const ManagedRoutePlan& plan) {
        ReadOnlyControlLease lease(prior);
        ControlResult started = ControlResult::Rejected;
        bool released = false, immutable = false, probeDenied = false;
        std::unique_ptr<QThread> thread(QThread::create([&] {
            auto service = ManagedControl::forRouting(
                work, plan, nuclearboat::bootstrap::readMemberCredentials);
            if (!service)
                return;
            ControlSession session(*service, lease);
            started = session.start();
            if (auto identity = service->activeService()) {
                immutable = service->changeSelection(*identity, ControlMode::Direct) ==
                            WriteResponse::Unknown;
                const ProbeTask task{{std::to_string(plan.selectedId), plan.catalogRevision, 1, 1,
                                      ProbeMethod::Http},
                                     {plan.selectedId},
                                     std::chrono::steady_clock::now() + std::chrono::seconds(3)};
                probeDenied =
                    service->httpProbe(8127)(task, {}).latencyStatus == LatencyStatus::Unavailable;
            }
            released = session.release();
        }));
        thread->start();
        thread->wait();
        QCOMPARE(started, ControlResult::Ready);
        QVERIFY(immutable && released && probeDenied);
        QVERIFY(!std::filesystem::exists(work / L"config.yaml"));
    }
private slots:

    void selectionModeAndReloadEachNeedSameGenerationReadback() {
        QTemporaryDir work, prior;
        QVERIFY(work.isValid() && prior.isValid());
        const auto directory = std::filesystem::path(work.path().toStdWString());
        ReadOnlyControlLease lease(std::filesystem::path(prior.path().toStdWString()));
        ControlResult started = ControlResult::Rejected;
        std::vector<ReadbackResult> writes;
        std::vector<std::optional<ControlSelection>> snapshots;
        bool released{}, staleRejected{};
        using Mode = ControlMode;
        using Member = ControlMember;
        std::unique_ptr<QThread> thread(QThread::create([&] {
            ManagedControl service(directory);
            ControlSession session(service, lease);
            started = session.start();
            if (started == ControlResult::Ready && service.activeService()) {
                const auto identity = *service.activeService();
                ControlSelectionCheck check(service, identity);
                snapshots.push_back(check.read());
                ControlSelectionCheck stale(service,
                                            {identity.generation + 1, identity.controlPort});
                staleRejected =
                    !stale.read() && stale.apply(Mode::Global) == ReadbackResult::Unconfirmed;
                // 切模式时必须停留在非首项，才能发现退回首项的错误。
                const std::vector<ControlChange> sequence{Member::Reject,
                                                          Member::Drop,
                                                          Mode::Global,
                                                          Mode::Direct,
                                                          Mode::Rule,
                                                          ControlReload{Member::Pass, 300},
                                                          ControlReload{Member::Drop, -1},
                                                          ControlReload{Member::Drop, 0}};
                for (const auto& action : sequence) {
                    writes.push_back(check.apply(action));
                    snapshots.push_back(check.read());
                    if (writes.back() == ReadbackResult::Unconfirmed)
                        break;
                }
            }
            released = session.release();
        }));
        thread->start();
        thread->wait();
        QCOMPARE(started, ControlResult::Ready);
        QVERIFY(released && staleRejected);
        QCOMPARE(writes.size(), 8u);
        QCOMPARE(snapshots.size(), 9u);
        const std::vector<ControlSelection> expected{
            {Mode::Rule, Member::Drop, Member::Reject, true},
            {Mode::Rule, Member::Reject, Member::Reject, true},
            {Mode::Rule, Member::Drop, Member::Reject, true},
            {Mode::Global, Member::Drop, Member::Reject, true},
            {Mode::Direct, Member::Drop, Member::Reject, true},
            {Mode::Rule, Member::Drop, Member::Reject, true},
            {Mode::Rule, Member::Pass, Member::Reject, true, 300},
            {Mode::Rule, Member::Pass, Member::Reject, true, 300},
            {Mode::Rule, Member::Drop, Member::Reject, true}};
        for (std::size_t i = 0; i < expected.size(); ++i) {
            QVERIFY(snapshots[i] && *snapshots[i] == expected[i]);
            qInfo() << "readback" << i << "mode" << int(snapshots[i]->mode) << "member"
                    << int(snapshots[i]->selected) << "bound" << snapshots[i]->globalBound
                    << "client-seconds" << snapshots[i]->clientHalfCloseSeconds;
            if (i)
                QCOMPARE(writes[i - 1],
                         i == 7 ? ReadbackResult::RejectedUnchanged : ReadbackResult::Confirmed);
        }
    }

    void authenticatesOnceAndRequiresRelease() {
        QTemporaryDir work, prior;
        QVERIFY(work.isValid() && prior.isValid());
        const auto directory = std::filesystem::path(work.path().toStdWString());
        const auto root = std::filesystem::path(prior.path().toStdWString());
        ReadOnlyControlLease lease(root);
        QVERIFY(lease.inspectLease().neverApplied);
        // 若请求走默认代理，回环控制将不可达。只修改测试进程的 Qt 默认值。
        const auto previous = QNetworkProxy::applicationProxy();
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::HttpProxy, "127.0.0.1", 1));
        ControlResult first{}, again{}, after{};
        QTcpServer foreign;
        foreign.setProxy(QNetworkProxy::NoProxy);
        QVERIFY(foreign.listen(QHostAddress::LocalHost, 0));
        const auto foreignPort = foreign.serverPort();
        bool same{}, released{}, inactive{}, rejectedForeign{};
        std::unique_ptr<QThread> thread(QThread::create([&] {
            ManagedControl service(directory);
            ControlSession session(service, lease);
            first = session.start();
            const auto started = service.activeService();
            if (started) {
                const ControlIdentity other{started->generation, foreignPort};
                const ControlIdentity stale{started->generation + 1, started->controlPort};
                rejectedForeign = !service.ownsController(other) &&
                                  !service.ownsController(stale) &&
                                  service.ownsController(*started);
            }
            again = session.start();
            same = started && started->generation == session.generation() && started->controlPort &&
                   service.activeService() == started;
            released = session.release() && session.release();
            inactive = !service.activeService() && !service.preflight().active();
            after = session.start();
        }));
        thread->start();
        thread->wait();
        QNetworkProxy::setApplicationProxy(previous);
        QCOMPARE(first, ControlResult::Ready);
        QCOMPARE(again, ControlResult::Ready);
        QVERIFY(same && released && inactive);
        QVERIFY(rejectedForeign && !foreign.hasPendingConnections());
        QCOMPARE(after, ControlResult::Finished);
        QVERIFY(!std::filesystem::exists(directory / L"config.yaml"));
        QVERIFY(!std::filesystem::exists(root / L"proxy-lease.record"));
    }

    void rejectsUnknownOwnerAndUnauthenticatedOrRedirectedControllers_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<int>("expected");
        QTest::addColumn<int>("withCredential");
        QTest::newRow("wrong-owner") << 0 << 0 << 0;
        QTest::newRow("owner-changed") << 1 << 1 << 0;
        QTest::newRow("unprotected") << 200 << 1 << 0;
        QTest::newRow("wrong-secret") << 401 << 2 << 1;
        QTest::newRow("redirect") << 302 << 2 << 1;
    }
    void rejectsUnknownOwnerAndUnauthenticatedOrRedirectedControllers() {
        QFETCH(int, status);
        QFETCH(int, expected);
        QFETCH(int, withCredential);
        QTcpServer server;
        server.setProxy(QNetworkProxy::NoProxy);
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const auto port = server.serverPort();
        int requests = 0, authorized = 0;
        std::atomic_bool owned{status != 0};
        bool ok = true;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            auto* socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket,
                    [&, socket, buffer = QByteArray()]() mutable {
                        buffer += socket->readAll();
                        if (!buffer.contains("\r\n\r\n"))
                            return;
                        ++requests;
                        const bool hasSecret = buffer.toLower().contains("authorization:");
                        authorized += hasSecret;
                        buffer.clear();
                        if (status == 1)
                            owned = false;
                        const auto code = hasSecret || status == 200 ? status : 401;
                        auto response = "HTTP/1.1 " + QByteArray::number(code) +
                                        " Test\r\nConnection: close\r\nContent-Length: 0\r\n";
                        if (code == 302)
                            response += "Location: http://127.0.0.1:" + QByteArray::number(port) +
                                        "/other\r\n";
                        socket->write(response + "\r\n");
                        socket->disconnectFromHost();
                    });
        });
        std::unique_ptr<QThread> thread(QThread::create([&] {
            const QByteArray fake(64, 'a');
            ok = control::authenticate({port, fake, [&] { return owned.load(); }});
        }));
        thread->start();
        QTRY_VERIFY_WITH_TIMEOUT(thread->isFinished(), 12000);
        thread->wait();
        QVERIFY(!ok);
        QCOMPARE(requests, expected);
        QCOMPARE(authorized, withCredential);
    }
};
QTEST_GUILESS_MAIN(ManagedControlTests)
#include "managed-control.e2e-tests.moc"
