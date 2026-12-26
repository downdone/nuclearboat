// D07.2 · E2E-02。验证 onlineSelection，真实窗口和临时 SQLite，服务、旧连接与租约均受控。
// 在控制写入和回读之间核对已发布选择。旧流的出口不能从 UI 或目录的当前值推断。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QLabel>
#include <QPointer>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <atomic>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
namespace session = nuclearboat::tests::session;

namespace {
class ObservedStore final : public LocalCatalogStore {
    sdk::adapters::SqliteCatalogStore store_;
    std::atomic_uint& writes_;

public:
    ObservedStore(const std::filesystem::path& path, std::atomic_uint& writes)
        : store_(path), writes_(writes) {}
    std::optional<LocalCatalog> readCatalog() override { return store_.readCatalog(); }
    std::optional<CommitReceipt> inspectCommit(std::string_view id) const override {
        return store_.inspectCommit(id);
    }
    CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& candidate) override {
        ++writes_;
        return store_.saveCatalog(write, candidate);
    }
};

struct ObservedCommands final : contract::DesktopCommands {
    explicit ObservedCommands(contract::DesktopCommands& sink) : delegate(sink) {}
    contract::DesktopCommands& delegate;
    std::vector<contract::RequestId> selections;

    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::SelectNode>(command.payload))
            selections.push_back(command.requestId);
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
                               ? "native-online-selection/"
                               : "offscreen-online-selection/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   widget->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}
} // namespace

class DesktopOnlineSelectionTests final : public QObject {
    Q_OBJECT

    static void openDetails(QWidget* window, bool english, const QString& name, bool canReturn) {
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
        QVERIFY(duration.startsWith(english ? "Duration " : "时长 "));
        if (canReturn)
            QVERIFY(!duration.endsWith("00:00:00"));
        QVERIFY(QRegularExpression(" [0-9]{2}:[0-5][0-9]:[0-5][0-9]$").match(duration).hasMatch());
        auto* previous = dialog->findChild<QAbstractButton*>("confirmAction");
        QVERIFY(previous);
        QCOMPARE(previous->isVisible(), canReturn);
        QCOMPARE(previous->isEnabled(), canReturn);
        if (canReturn)
            QCOMPARE(previous->accessibleName(), english ? "Use previous node" : "切回上一节点");
    }

private slots:
    void onlineSelection_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void onlineSelection() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("selection.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        LocalCatalog expected{};
        QVERIFY(reader.readCatalog() == expected);
        const contract::NodeId a{2}, b{3}, c{4};
        const QStringList names{english ? "Frankfurt 01" : "法兰克福 01",
                                english ? "Paris 02" : "巴黎 02", english ? "Tokyo 03" : "东京 03"};
        for (int row = 0; row < names.size(); ++row) {
            const auto before = expected.versions;
            const auto id = ++expected.versions.catalogRevision;
            expected.nodes.push_back({id, "127.0.0.1", 18181 + row, names[row].toStdString()});
            if (!row) {
                expected.selected = id;
                ++expected.versions.runtimeRevision;
            }
            QCOMPARE(reader.saveCatalog({"seed-" + std::to_string(id), before, expected.versions},
                                        expected),
                     CommitState::Committed);
        }

        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
        runtime.timeoutNode = b.value;
        VerifiedSession verified{runtime};
        std::atomic_uint saves{};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::make_unique<ObservedStore>(path, saves), nullptr,
                                             nullptr, nullptr, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
            endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
        ObservedCommands commands(sdk);
        bool released{};
        DesktopBinding binding(
            {commands, sdk, sdk}, log,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        const auto unblock = qScopeGuard([&] { runtime.resumeSelection(); });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        QTRY_VERIFY(binding.synchronized() && node(window, 2).isValid());
        const auto power = [&] { return connectionButton(window, english ? "Connect" : "连接"); };
        const auto ready = [&](bool on) {
            return power() && power()->isEnabled() && power()->isChecked() == on;
        };
        const auto marked = [&](int selected) {
            for (int row = 0; row < names.size(); ++row) {
                const auto index = node(window, row);
                if (index.data().toString() != names[row] ||
                    index.data(Qt::UserRole).toULongLong() != expected.nodes[row].id ||
                    index.data(Qt::CheckStateRole).toInt() !=
                        (row == selected ? Qt::Checked : Qt::Unchecked))
                    return false;
            }
            return connectionButton(window, names[selected]) != nullptr;
        };
        const auto failed = [&] {
            for (auto* label : window->findChildren<QLabel*>("catalogFeedback"))
                if (label->isVisible() &&
                    label->text() ==
                        (english ? "Could not switch nodes. Try again." : "切换节点失败，请重试"))
                    return true;
            return false;
        };
        const auto selectRow = [&](int row, bool keyboard) {
            auto* tree = window->findChild<QTreeView*>("nodeList");
            QVERIFY(tree && tree->isEnabled());
            const auto index = node(window, row);
            if (keyboard) {
                // 对话框销毁与焦点归还分属两轮事件，不能把按键送给还在关闭的弹窗。
                QTRY_VERIFY(!QApplication::activeModalWidget());
                QTRY_VERIFY(tree->isVisible());
                window->activateWindow();
                QTRY_COMPARE(QApplication::activeWindow(), window);
                tree->setCurrentIndex(index);
                tree->setFocus();
                QTRY_VERIFY(tree->hasFocus());
                QTest::keyClick(tree, Qt::Key_Return);
                return;
            }
            const auto cell = tree->visualRect(index);
            QVERIFY(cell.isValid() && tree->indexAt(cell.center()) == index);
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, cell.center());
        };
        QTRY_VERIFY(ready(false) && marked(0));
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(true));
        const auto initial = session::snapshot(sdk);
        QVERIFY(initial.onlineSelectionAvailable && initial.runtimeGeneration &&
                initial.selectedNodeId == a && initial.activeNodeId == a &&
                initial.connectedAtUnixMs);
        const auto old = runtime.openRequest();
        QCOMPARE(old.request(), a.value);
        const auto detail = [&] {
            return session::read<contract::ConnectionDetails>(
                sdk, contract::GetConnectionDetails{contract::QueryId{83}, initial.sdkInstanceId,
                                                    *initial.runtimeGeneration});
        };
        const auto confirmed = [&](contract::NodeId target, unsigned count, bool success) {
            QCOMPARE(commands.selections.size(), count);
            const auto result =
                session::result(sdk, initial.sdkInstanceId, commands.selections.back().value);
            QVERIFY(result.operationKind == contract::OperationKind::selectNode &&
                    result.targetNodeId == target);
            if (success) {
                QVERIFY(result.status == contract::RequestStatus::succeeded && !result.error);
                expected.selected = target.value;
                ++expected.versions.runtimeRevision;
            } else {
                QVERIFY(result.status == contract::RequestStatus::failed && result.error &&
                        result.error->code == "SERVICE.UNAVAILABLE");
            }
            const auto current = session::snapshot(sdk);
            QVERIFY(current.connectionEnabled &&
                    current.connectionState == contract::ConnectionState::on &&
                    current.proxyLeaseState == contract::ProxyLeaseState::held &&
                    current.runtimeGeneration == initial.runtimeGeneration &&
                    current.connectedAtUnixMs == initial.connectedAtUnixMs &&
                    current.selectedNodeId == contract::NodeId{*expected.selected} &&
                    current.selectedNodeId == current.activeNodeId &&
                    current.pendingRequestIds.empty());
            QCOMPARE(current.catalogRevision.value, expected.versions.catalogRevision);
            QCOMPARE(current.runtimeRevision.value, expected.versions.runtimeRevision);
            QCOMPARE(runtime.preflights.load(), count);
            QCOMPARE(runtime.selectionWrites.load(), count - 1);
            QCOMPARE(saves.load(), count - 1);
            QCOMPARE(runtime.acquisitions.load(), 1u);
            const auto newRoute = runtime.request();
            const auto oldRoute = old.request();
            QCOMPARE(newRoute, *expected.selected);
            QCOMPARE(oldRoute, a.value);
            QVERIFY(reader.readCatalog() == expected);
            qInfo() << "D07.2" << "preflights" << runtime.preflights.load() << "writes"
                    << runtime.selectionWrites.load() << "saves" << saves.load() << "new_request"
                    << newRoute << "old_stream" << oldRoute;
        };

        selectRow(1, false);
        QTRY_VERIFY(failed() && ready(true) && marked(0));
        confirmed(b, 1, false);
        QVERIFY(!detail().previousNodeId);
        QVERIFY(capture(window, english, "timeout"));

        runtime.pauseSelectionReadback = true;
        selectRow(2, false);
        QTRY_VERIFY(runtime.selectionWaiting.load());
        QCOMPARE(runtime.activeNode.load(), c.value);
        QCOMPARE(old.request(), a.value);
        QVERIFY(marked(0) && !failed());
        const auto pending = session::snapshot(sdk);
        QVERIFY(pending.selectedNodeId == a && pending.activeNodeId == a &&
                pending.runtimeRevision == initial.runtimeRevision &&
                pending.pendingRequestIds.size() == 1);
        QCOMPARE(saves.load(), 0u);
        QVERIFY(reader.readCatalog() == expected);
        QVERIFY(capture(window, english, "readback"));
        runtime.resumeSelection();
        QTRY_VERIFY(ready(true) && marked(2));
        confirmed(c, 2, true);
        const auto onC = session::snapshot(sdk);
        const auto streamC = runtime.openRequest();
        QCOMPARE(streamC.request(), c.value);
        QVERIFY(capture(window, english, "selected"));

        // 两种过期条件各用独立标识，不能因重放去重而误以为做过版本校验。
        const auto reads = runtime.selectionReads.load();
        const auto staleRuntime = session::submit(
            sdk, {initial.sdkInstanceId, contract::RequestId{91},
                  contract::SelectNode{a, initial.catalogRevision, initial.runtimeRevision}});
        const auto staleCatalog = session::submit(
            sdk,
            {initial.sdkInstanceId, contract::RequestId{92},
             contract::SelectNode{a, contract::CatalogRevision{initial.catalogRevision.value - 1},
                                  onC.runtimeRevision}});
        QVERIFY(staleRuntime.error && staleRuntime.error->code == "RUNTIME.STALE");
        QVERIFY(staleCatalog.error && staleCatalog.error->code == "CATALOG.STALE");
        QCOMPARE(runtime.selectionReads.load(), reads);
        QCOMPARE(runtime.preflights.load(), 2u);
        QCOMPARE(runtime.selectionWrites.load(), 1u);
        QCOMPARE(saves.load(), 1u);
        QVERIFY(marked(2) && reader.readCatalog() == expected);
        QTRY_VERIFY_WITH_TIMEOUT(detail().elapsedSeconds > 0, 2500);
        const auto facts = detail();
        QVERIFY(facts.selectedNodeId == c && facts.activeNodeId == c && facts.previousNodeId == a &&
                facts.runtimeGeneration == *initial.runtimeGeneration &&
                facts.routeMode == contract::RouteMode::profile);
        openDetails(window, english, names[2], true);
        if (QTest::currentTestFailed())
            return;
        auto* dialog = QApplication::activeModalWidget();
        QVERIFY(capture(dialog, english, "details"));
        QCOMPARE(commands.selections.size(), 2u);
        QTest::mouseClick(dialog->findChild<QAbstractButton*>("confirmAction"), Qt::LeftButton);
        QTRY_VERIFY(!QApplication::activeModalWidget() && ready(true) && marked(0));
        confirmed(a, 3, true);
        QCOMPARE(streamC.request(), c.value);
        QVERIFY(detail().previousNodeId == c);
        QVERIFY(capture(window, english, "returned"));

        // 再次选 C，打开详情后由另一调用方停止服务。旧详情不得向下一代提交切回。
        selectRow(2, true);
        if (QTest::currentTestFailed())
            return;
        QTRY_VERIFY(ready(true) && marked(2));
        confirmed(c, 4, true);
        openDetails(window, english, names[2], true);
        if (QTest::currentTestFailed())
            return;
        QPointer<QWidget> previousDialog = QApplication::activeModalWidget();
        QVERIFY(session::submit(sdk, session::stop(initial.sdkInstanceId, 93)).accepted());
        QTRY_VERIFY((!previousDialog || !previousDialog->isVisible()) && ready(false) && marked(2));
        QVERIFY(runtime.idle() && !old.request() && !streamC.request());
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(true) && marked(2));
        const auto next = session::snapshot(sdk);
        QVERIFY(next.runtimeGeneration && next.runtimeGeneration != initial.runtimeGeneration);
        const auto reconnected = session::read<contract::ConnectionDetails>(
            sdk, contract::GetConnectionDetails{contract::QueryId{84}, next.sdkInstanceId,
                                                *next.runtimeGeneration});
        QVERIFY(reconnected.selectedNodeId == c && reconnected.activeNodeId == c &&
                !reconnected.previousNodeId);
        QCOMPARE(runtime.request(), c.value);
        QVERIFY(!old.request() && !streamC.request());
        openDetails(window, english, names[2], false);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(capture(QApplication::activeModalWidget(), english, "reconnected"));
        QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
        QTRY_VERIFY(!QApplication::activeModalWidget());
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
        QCOMPARE(commands.selections.size(), 4u);
        QCOMPARE(runtime.preflights.load(), 4u);
        QCOMPARE(runtime.selectionWrites.load(), 3u);
        QCOMPARE(saves.load(), 3u);
        QVERIFY(reader.readCatalog() == expected);
    }
};

QTEST_MAIN(DesktopOnlineSelectionTests)
#include "desktop-online-selection.e2e-tests.moc"
