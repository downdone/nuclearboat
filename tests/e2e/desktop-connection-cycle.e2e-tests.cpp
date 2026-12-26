// D06.1 · E2E-01、E2E-16、E2E-19。真实桌面和临时 SQLite，进程、上游与租约均受控。
// 验证 desktop-connection-cycle。仅记录固定样例的公开动作与窗口，不访问实际代理设置。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "session-admission.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::action;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
namespace session = nuclearboat::tests::session;

namespace {
// 在 UI 线程按提交次数核对两个入口。即使 SDK 去重或拒绝第二条命令，也不能漏掉重复提交。
struct ObservedCommands final : contract::DesktopCommands {
    explicit ObservedCommands(contract::DesktopCommands& sink) : delegate(sink) {}
    contract::DesktopCommands& delegate;
    std::vector<contract::RequestId> toggles;
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::SetConnectionEnabled>(command.payload))
            toggles.push_back(command.requestId);
        delegate.submitCommand(std::move(command), std::move(receive));
    }
};

QAbstractButton* connectionButton(QWidget* window, const QString& name) {
    for (auto* controls : window->findChildren<QWidget*>("connectionControls"))
        for (auto* button : controls->findChildren<QAbstractButton*>())
            if (button->isVisible() && button->accessibleName() == name)
                return button;
    return nullptr;
}

bool capture(QWidget* widget, bool english, const QString& phase) {
    QCoreApplication::processEvents();
    const QString folder = QApplication::platformName() == "windows"
                               ? "native-connection-cycle/"
                               : "offscreen-connection-cycle/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   widget->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}

bool confirmedOff(const contract::DesktopSnapshot& state, contract::NodeId selected) {
    return state.selectedNodeId == selected && !state.activeNodeId && !state.runtimeGeneration &&
           !state.connectionEnabled && state.connectionState == contract::ConnectionState::off &&
           state.proxyLeaseState == contract::ProxyLeaseState::none &&
           state.pendingRequestIds.empty();
}
} // namespace

class DesktopConnectionCycleTests final : public QObject {
    Q_OBJECT
    static void addHttp(QWidget* window, bool english, const QString& name, int row) {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTRY_VERIFY(action(window, english ? "Add node" : "添加节点"));
        auto* add = action(window, english ? "Add node" : "添加节点");
        QVERIFY(add && add->isEnabled());
        QTest::mouseClick(add, Qt::LeftButton);
        auto* type = window->findChild<QComboBox*>("nodeType");
        auto* host = window->findChild<QLineEdit*>("httpServer");
        auto* port = window->findChild<QLineEdit*>("httpPort");
        auto* remark = window->findChild<QLineEdit*>("httpRemark");
        auto* save = action(window, english ? "Save" : "保存");
        QVERIFY(type && host && port && remark && save);
        type->setCurrentText("HTTP");
        host->setText("127.0.0.1");
        port->setText(row ? "18182" : "18181");
        remark->setText(name);
        if (!row) {
            auto* user = window->findChild<QLineEdit*>("httpUsername");
            auto* password = window->findChild<QLineEdit*>("httpPassword");
            QVERIFY(user && password);
            user->setText("fixture");
            password->setText("rejected-fixture-secret");
        }
        QVERIFY(save->isEnabled());
        QTest::mouseClick(save, Qt::LeftButton);
        QTRY_VERIFY(QApplication::activeModalWidget());
        auto* preview = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(preview);
        preview->accept();
        QTRY_COMPARE(node(window, row).data().toString(), name);
        QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        if (row)
            QCOMPARE(node(window, row).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
    }

    static void details(QWidget* window, bool english, const QString& name) {
        QTRY_VERIFY(connectionButton(window, name) && connectionButton(window, name)->isEnabled());
        QTest::mouseClick(connectionButton(window, name), Qt::LeftButton);
        QTRY_VERIFY(QApplication::activeModalWidget());
        auto* dialog = QApplication::activeModalWidget();
        QCOMPARE(dialog->objectName(), "connectionDetails");
        QStringList lines;
        for (auto* label : dialog->findChildren<QLabel*>())
            if (label->isVisible() && label->text().contains('\n'))
                lines = label->text().split('\n');
        QCOMPARE(lines.size(), 4);
        QCOMPARE(lines[0].simplified(), (english ? "Selected node " : "所选节点 ") + name);
        QCOMPARE(lines[1].simplified(), (english ? "Active node " : "实际出口 ") + name);
        QCOMPARE(lines[2].simplified(), english ? "Routing Profile" : "路由 配置");
        const auto duration = lines[3].simplified();
        QVERIFY(!duration.endsWith("00:00:00"));
        QVERIFY(duration.startsWith(english ? "Duration " : "时长 "));
        QVERIFY(QRegularExpression(" [0-9]{2}:[0-5][0-9]:[0-5][0-9]$").match(duration).hasMatch());
        QVERIFY(capture(dialog, english, "details"));
        QTest::keyClick(dialog, Qt::Key_Escape);
        QTRY_VERIFY(!QApplication::activeModalWidget());
    }

private slots:
    void connectionCycle_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void connectionCycle() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("cycle.sqlite").toStdWString());
        const QString first = english ? "Frankfurt 01" : "法兰克福 01";
        const QString second = english ? "Tokyo 02" : "东京 02";
        const QString connectLabel = english ? "Connect" : "连接";
        contract::NodeId a, b;
        contract::SdkInstanceId previous;
        for (int round = 0; round < 2; ++round) {
            foundation::DiagnosticBuffer log(8);
            tests::ControlledSessionRuntime runtime;
            VerifiedSession verified{runtime};
            DesktopRequests sdk(
                [&] { return verified.stop(); },
                std::make_unique<OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path)),
                [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
                endpointPreferences(english, ProbeMethod::Tcp));
            ObservedCommands commands(sdk);
            bool released{};
            DesktopBinding binding(
                {commands, sdk, sdk}, log,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            QTRY_VERIFY(binding.synchronized() && (!round || node(window, 1).isValid()));
            const auto initial = session::snapshot(sdk);
            QVERIFY(initial.connectionAvailable && initial.sdkInstanceId != previous);
            previous = initial.sdkInstanceId;
            const auto power = [&] { return connectionButton(window, connectLabel); };
            const auto ready = [&](bool checked) {
                auto* button = power();
                return button && button->isEnabled() && button->isChecked() == checked;
            };
            if (round == 0) {
                addHttp(window, english, first, 0);
                if (QTest::currentTestFailed())
                    return;
                a = contract::NodeId{node(window, 0).data(Qt::UserRole).toULongLong()};
                QVERIFY(a.valid() && confirmedOff(session::snapshot(sdk), a));
                runtime.rejectedNode = a.value;
                QTRY_VERIFY(ready(false));
                QTest::mouseClick(power(), Qt::LeftButton);
                const QString error = english
                                          ? "Connection failed. Try again or select another node."
                                          : "连接失败，请重试或选择其他节点";
                const auto failed = [&] {
                    for (auto* label : window->findChildren<QLabel*>("catalogFeedback"))
                        if (label->isVisible() && label->text() == error)
                            return true;
                    return false;
                };
                QTRY_VERIFY(failed() && ready(false));
                QCOMPARE(commands.toggles.size(), 1u);
                const auto result = session::result(sdk, previous, commands.toggles.front().value);
                QVERIFY(result.status == contract::RequestStatus::failed &&
                        result.targetNodeId == a && result.error && result.error->stage == "start");
                QVERIFY(confirmedOff(session::snapshot(sdk), a));
                QCOMPARE(runtime.plans.load(), 1u);
                QCOMPARE(runtime.acquisitions.load(), 0u);
                QCOMPARE(runtime.requests.load(), 1u);
                QCOMPARE(runtime.writes.load(), 0u);
                QCOMPARE(runtime.stops.load(), 1u);
                QVERIFY(!runtime.held.load() && !runtime.activeNode.load());
                QVERIFY(capture(window, english, "auth-failed"));

                addHttp(window, english, second, 1);
                if (QTest::currentTestFailed())
                    return;
                b = contract::NodeId{node(window, 1).data(Qt::UserRole).toULongLong()};
                QVERIFY(b.valid() && b != a && confirmedOff(session::snapshot(sdk), a));
                QVERIFY(capture(window, english, "appended"));
                auto* tree = window->findChild<QTreeView*>("nodeList");
                QVERIFY(tree && tree->isVisible());
                const auto cell = tree->visualRect(node(window, 1));
                QVERIFY(cell.isValid() && tree->indexAt(cell.center()) == node(window, 1));
                QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, cell.center());
                QTRY_COMPARE(node(window, 1).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
                QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
                QVERIFY(ready(false) && confirmedOff(session::snapshot(sdk), b));
                QCOMPARE(commands.toggles.size(), 1u);
                QCOMPARE(runtime.plans.load(), 1u);
                QVERIFY(capture(window, english, "selected"));
            } else {
                QTRY_VERIFY(ready(false));
                QVERIFY(confirmedOff(initial, b) && commands.toggles.empty());
                QCOMPARE(runtime.plans.load(), 0u);
                QCOMPARE(node(window, 1).data().toString(), second);
                QCOMPARE(node(window, 1).data(Qt::UserRole).toULongLong(), b.value);
                QCOMPARE(node(window, 1).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
                QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
                QVERIFY(capture(window, english, "reopened"));
                const auto toggle = [&](bool keyboard) {
                    if (!keyboard) {
                        QTest::mouseClick(power(), Qt::LeftButton);
                        return;
                    }
                    auto* tree = window->findChild<QTreeView*>("nodeList");
                    QVERIFY(tree && tree->isVisible());
                    if (QApplication::platformName() == "offscreen" &&
                        !QApplication::activeWindow())
                        window->activateWindow();
                    tree->setFocus();
                    QTRY_VERIFY(tree->hasFocus());
                    QTest::keyClick(tree, Qt::Key_Return, Qt::ControlModifier);
                };
                contract::RuntimeGeneration last;
                for (unsigned cycle = 1; cycle <= 2; ++cycle) {
                    toggle(cycle == 2);
                    if (QTest::currentTestFailed())
                        return;
                    QTRY_VERIFY(ready(true));
                    QCOMPARE(commands.toggles.size(), cycle * 2 - 1);
                    const auto online = session::snapshot(sdk);
                    QVERIFY(online.connectionEnabled &&
                            online.connectionState == contract::ConnectionState::on &&
                            online.proxyLeaseState == contract::ProxyLeaseState::held &&
                            online.selectedNodeId == b && online.activeNodeId == b &&
                            online.runtimeGeneration &&
                            online.runtimeGeneration->value > last.value &&
                            online.connectedAtUnixMs && online.pendingRequestIds.empty());
                    last = *online.runtimeGeneration;
                    QCOMPARE(runtime.generation.load(), last.value);
                    QCOMPARE(runtime.acquisitions.load(), cycle);
                    QCOMPARE(runtime.writes.load(), 2 * cycle - 1);
                    QCOMPARE(runtime.requests.load(), 3 * cycle - 1);
                    QVERIFY(runtime.held.load() && runtime.activeNode.load() == b.value);
                    QCOMPARE(runtime.request(), b.value);
                    const contract::GetConnectionDetails query{contract::QueryId{83}, previous,
                                                               last};
                    const auto read = [&] {
                        return session::read<contract::ConnectionDetails>(sdk, query);
                    };
                    const auto facts = read();
                    QVERIFY(facts.selectedNodeId == b && facts.activeNodeId == b &&
                            facts.runtimeGeneration == last &&
                            facts.routeMode == contract::RouteMode::profile);
                    if (cycle == 1) {
                        QVERIFY(capture(window, english, "connected"));
                        QTRY_VERIFY_WITH_TIMEOUT(read().elapsedSeconds > 0, 2500);
                        details(window, english, second);
                        if (QTest::currentTestFailed())
                            return;
                    }
                    QCOMPARE(commands.toggles.size(), cycle * 2 - 1);
                    QTRY_VERIFY(ready(true));
                    toggle(cycle == 2);
                    if (QTest::currentTestFailed())
                        return;
                    QTRY_VERIFY(ready(false));
                    QCOMPARE(commands.toggles.size(), cycle * 2);
                    const auto stopped = session::snapshot(sdk);
                    QVERIFY(confirmedOff(stopped, b) && !stopped.connectedAtUnixMs);
                    QCOMPARE(runtime.restores.load(), cycle);
                    QCOMPARE(runtime.writes.load(), 2 * cycle);
                    QCOMPARE(runtime.guardChecks.load(), cycle);
                    QCOMPARE(runtime.stops.load(), cycle);
                    QCOMPARE(runtime.generation.load(), std::uint64_t{0});
                    QVERIFY(!runtime.held.load() && !runtime.activeNode.load());
                    QCOMPARE(runtime.request(), std::uint64_t{0});
                    auto stale = std::make_shared<std::promise<contract::ConnectionDetailsReply>>();
                    auto handle =
                        sdk.runQuery(query, [stale](contract::ConnectionDetailsReply reply) {
                            stale->set_value(std::move(reply));
                        });
                    const auto reply = session::await(*stale);
                    const auto* error = std::get_if<contract::PublicError>(&reply.result);
                    QVERIFY(error && error->code == "RUNTIME.STALE" &&
                            error->stage == "connection");
                }
                QVERIFY(capture(window, english, "disconnected"));
            }
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
            const auto saved = sdk::adapters::SqliteCatalogStore(path).readCatalog();
            QVERIFY(saved && saved->selected == b.value && saved->nodes.size() == 2 &&
                    saved->nodes.front().id == a.value &&
                    !saved->nodes.front().authentication.empty() &&
                    saved->nodes.back().id == b.value);
        }
    }
};

QTEST_MAIN(DesktopConnectionCycleTests)
#include "desktop-connection-cycle.e2e-tests.moc"
