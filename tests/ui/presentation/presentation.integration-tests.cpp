// I1-2、I1-4 · presentation　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 presentation.integration-tests.cpp 对应目标。
#include "../../support/desktop-protocol-double.hpp"
#include "sdk-client.hpp"
#include "view-state.hpp"
#include <QLabel>
#include <QToolButton>
#include <QTreeView>
#include <QWidget>
#include <QtTest/QTest>

using namespace nuclearboat::ui::presentation;

class PresentationIntegrationTests final : public QObject {
    Q_OBJECT

private slots:
    void recoveredResultEnablesActionsOnlyForTheCurrentWindow() {
        using namespace nuclearboat;
        using namespace contract;
        tests::DesktopProtocolDouble server;
        server.delayResult = true;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = CatalogRevision{3};
        snapshot.runtimeRevision = RuntimeRevision{3};
        snapshot.pendingRequestIds = {RequestId{9}};
        snapshot.nodeGroups = {
            {GroupId{1}, "本地", {{NodeId{2}, "东京", "HTTP"}, {NodeId{3}, "大阪", "HTTP"}}}};
        snapshot.selectedNodeId = NodeId{2};
        ViewState view([] {});
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        view.bindCatalog(client.catalogActions());
        client.observeCatalog([&](CatalogView state) { view.presentCatalog(std::move(state)); });
        client.start(
            [&](ConnectionView state) { view.setDisconnectedConfirmed(state.confirmedOff); });
        view.show();
        server.drain();
        auto* tree = view.window()->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        auto choice = model->index(1, 0, model->index(0, 0));
        tree->setCurrentIndex(choice);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(server.writes, 0);
        server.pendingReplies.at(9)({RequestId{9}, RequestStatus::expired});
        server.drain();
        auto* status = view.window()->findChild<QLabel*>("catalogFeedback");
        QVERIFY(status && status->isVisible() && status->text().contains("未确认"));
        QCOMPARE(model->index(0, 0, model->index(0, 0)).data(Qt::CheckStateRole).toInt(),
                 int(Qt::Checked));
        tree->setCurrentIndex(model->index(1, 0, model->index(0, 0)));
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(server.writes, 1);
        QVERIFY(std::get<SelectNode>(server.payload).nodeId == NodeId{3});
    }

    void catalogUsesStableIdentityAfterProjection() {
        using namespace nuclearboat;
        tests::DesktopProtocolDouble server;
        auto& snapshot = server.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = contract::CatalogRevision{12};
        snapshot.runtimeRevision = contract::RuntimeRevision{5};
        snapshot.nodeGroups = {{contract::GroupId{7},
                                "本地节点",
                                {{contract::NodeId{15}, "重名", "HTTP", false},
                                 {contract::NodeId{51}, "重名", "HTTP", false}}}};
        snapshot.nodeGroups.push_back({contract::GroupId{9},
                                       "Pacific",
                                       {{contract::NodeId{75}, "重名", "VLESS / UDP", false}},
                                       contract::SubscriptionId{17}});
        snapshot.selectedNodeId = contract::NodeId{15};
        ViewState view([] {});
        SdkClient client(server, server, server, [&](auto task) { server.queue.push_back(task); });
        view.bindCatalog(client.catalogActions());
        client.observeCatalog([&](CatalogView state) { view.presentCatalog(std::move(state)); });
        client.start(
            [&](ConnectionView state) { view.setDisconnectedConfirmed(state.confirmedOff); });
        view.show();
        server.drain();
        auto* tree = view.window()->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        QCOMPARE(model->rowCount(), 2);
        const auto subscription = model->index(1, 0);
        QCOMPARE(subscription.data().toString(), QStringLiteral("Pacific"));
        QCOMPARE(model->rowCount(subscription), 1);
        QVERIFY(model->index(0, 0, subscription)
                    .data(Qt::AccessibleDescriptionRole)
                    .toString()
                    .contains("VLESS / UDP"));
        QVERIFY(!subscription.siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled));
        const auto second = model->index(1, 0, model->index(0, 0));
        tree->setCurrentIndex(second);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(server.writes, 1);
        QCOMPARE(std::get<contract::SelectNode>(server.payload).nodeId.value, 51u);
        QCOMPARE(second.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
    }

    void confirmationFollowsTheActiveStream() {
        using namespace nuclearboat;
        tests::DesktopProtocolDouble server;
        ViewState view([] {});
        SdkClient client(server, server, server, [&](auto t) { server.queue.push_back(t); });
        client.start([&](ConnectionView state) {
            view.setDisconnectedConfirmed(state.sync == SyncState::Ready && state.confirmedOff);
        });
        view.show();
        QToolButton* add = nullptr;
        for (auto* button : view.window()->findChildren<QToolButton*>()) {
            if (button->accessibleName() == "添加节点") {
                add = button;
            }
        }
        QVERIFY(add && !add->isEnabled());
        server.drain();
        QVERIFY(add->isEnabled());
        const auto id = server.snapshot.sdkInstanceId;
        contract::DesktopEvent observation{
            id, 40, contract::RuntimeStateReconciled{contract::OperationId{3}}};
        observation.connectionState = contract::ConnectionState::fault;
        observation.proxyLeaseState = contract::ProxyLeaseState::unknown;
        server.publish(observation);
        server.drain();
        QVERIFY(!add->isEnabled());
        observation.eventSequence = 41;
        observation.connectionState = contract::ConnectionState::off;
        observation.proxyLeaseState = contract::ProxyLeaseState::restored;
        server.publish(observation);
        server.drain();
        QVERIFY(add->isEnabled());
    }

    void oldApproval_cannotDismissAnotherWindow() {
        int requested = 0;
        ViewState oldView([&] { ++requested; });
        ViewState newView([&] { ++requested; });
        oldView.show();
        newView.show();
        QVERIFY(!oldView.window()->close());
        QVERIFY(!newView.window()->close());
        oldView.allowClose();
        QVERIFY(!oldView.window()->isVisible());
        QVERIFY(newView.window()->isVisible());
        newView.setDisconnectedConfirmed(true);
        QVERIFY(!newView.window()->close());
        QCOMPARE(requested, 2);
        newView.allowClose();
        QVERIFY(!newView.window()->isVisible());
    }
};

QTEST_MAIN(PresentationIntegrationTests)
#include "presentation.integration-tests.moc"
