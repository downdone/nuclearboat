// D13.2 · HOME-09、HOME-03。directRouting 分别核对本机入口、用户所选和实际出口。
// 临时 SQLite 保存模式和选择，受控运行端独立计数直连请求与代理请求，不访问系统或网络。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QLabel>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <filesystem>
#include <memory>
#include <utility>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using namespace nuclearboat::tests::routingActions;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
namespace session = nuclearboat::tests::session;

class DesktopDirectRoutingTests final : public QObject {
    Q_OBJECT

private slots:
    void directRouting_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void directRouting() {
        using namespace contract;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("direct.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        LocalCatalog data{{2, 2}, {{2, "one.invalid", 8080, "Pacific 01"}}, 2};
        QCOMPARE(reader.saveCatalog({"first", {1, 1}, data.versions}, data),
                 CommitState::Committed);
        data.nodes.push_back({3, "two.invalid", 8081, "Pacific 02"});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"second", {2, 2}, data.versions}, data),
                 CommitState::Committed);
        data.routeMode = ControlMode::Global;
        ++data.versions.runtimeRevision;
        QCOMPARE(reader.saveCatalog({"proxy", {3, 2}, data.versions}, data),
                 CommitState::Committed);

        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-direct-routing/"
                                   : "offscreen-direct-routing/";
        const QString pending = english ? "Switching routing mode" : "正在切换路由";
        const QString failed =
            english ? "Could not switch routing mode. Try again." : "无法切换路由，请重试";
        const auto modes = modeNames(english);
        const auto direct = [&] { return data.routeMode == ControlMode::Direct; };
        const auto mode = [&] { return direct() ? RouteMode::direct : RouteMode::proxy; };
        const auto modeRow = [&] { return direct() ? 2 : 1; };
        const auto selectedName = [&] {
            return QString::fromStdString(data.nodes[*data.selected - 2].name);
        };
        SdkInstanceId previous;
        for (bool restart : {false, true}) {
            foundation::DiagnosticBuffer diagnostics(8);
            tests::ControlledSessionRuntime runtime;
            runtime.initialMembers = {2, 3};
            VerifiedSession verified{runtime};
            DesktopRequests sdk(
                [&] { return verified.stop(); },
                std::make_unique<OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr,
                    nullptr, &runtime, &runtime),
                [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
                endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
            ObservedCommands commands(sdk);
            bool released{};
            DesktopBinding binding(
                {commands, sdk, sdk}, diagnostics,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            const auto unblock = qScopeGuard([&] { runtime.resumeReload(); });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            window->activateWindow();
            const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
            const auto entry = [&] {
                return control(window, english ? "Global routing" : "全局路由");
            };
            const auto target = [&] { return control(window, selectedName()); };
            const auto home = [&](bool online) {
                if (!power() || !power()->isEnabled() || power()->isChecked() != online ||
                    !entry() || !entry()->isEnabled() ||
                    entry()->accessibleDescription() != modes[modeRow()] || !target() ||
                    target()->isEnabled() != online)
                    return false;
                for (int row = 0; row < 2; ++row) {
                    const auto index = node(window, row);
                    const auto& member = data.nodes[row];
                    if (index.data().toString() != QString::fromStdString(member.name) ||
                        index.data(Qt::UserRole).toULongLong() != member.id ||
                        index.data(Qt::CheckStateRole).toInt() !=
                            (data.selected == member.id ? Qt::Checked : Qt::Unchecked))
                        return false;
                }
                return true;
            };
            QTRY_VERIFY(binding.synchronized() && home(false));
            const auto instance = session::snapshot(sdk).sdkInstanceId;
            const auto consistent = [&](bool online) {
                const auto state = session::snapshot(sdk);
                return state.sdkInstanceId == instance && state.catalogAvailable &&
                       state.pendingRequestIds.empty() &&
                       state.selectedNodeId == NodeId{*data.selected} &&
                       state.catalogRevision.value == data.versions.catalogRevision &&
                       state.runtimeRevision.value == data.versions.runtimeRevision &&
                       state.routeMode == mode() && state.connectionEnabled == online &&
                       state.connectionState ==
                           (online ? ConnectionState::on : ConnectionState::off) &&
                       state.proxyLeaseState ==
                           (online ? ProxyLeaseState::held : ProxyLeaseState::none) &&
                       state.runtimeGeneration.has_value() == online &&
                       (online && !direct() ? state.activeNodeId == NodeId{*data.selected}
                                            : !state.activeNodeId) &&
                       reader.readCatalog() == data;
            };
            QVERIFY(instance != previous && direct() == restart && consistent(false) &&
                    runtime.idle());
            previous = instance;
            if (restart)
                QVERIFY(capture(window, english, "reopened", folder));
            QTest::mouseClick(power(), Qt::LeftButton);
            QTRY_VERIFY(home(true));
            const auto live = session::snapshot(sdk);
            QVERIFY(consistent(true) && live.runtimeGeneration && live.connectedAtUnixMs);
            const auto lease = runtime.inspectReload({}).binding;
            QVERIFY(lease.valid() && lease.generation == live.runtimeGeneration->value);
            // 直连改选保留运行端的上次选择和版本，切回代理才更新服务计划。
            auto serviceSelection = *data.selected;
            auto serviceRevision = data.versions.runtimeRevision;
            const auto checkService = [&] {
                const auto state = session::snapshot(sdk);
                QVERIFY(state.runtimeGeneration == live.runtimeGeneration &&
                        state.connectedAtUnixMs == live.connectedAtUnixMs);
                const auto details = session::read<ConnectionDetails>(
                    sdk, GetConnectionDetails{QueryId{804}, instance, *live.runtimeGeneration});
                QVERIFY(details.routeMode == mode() &&
                        details.runtimeGeneration == *live.runtimeGeneration &&
                        details.selectedNodeId == NodeId{*data.selected} &&
                        details.activeNodeId == state.activeNodeId);
                const auto facts = runtime.inspectReload({});
                QVERIFY(facts.proxyHits == (direct() ? 0u : 1u));
                QVERIFY(facts.binding == lease && facts.loopbackOwned && facts.held &&
                        facts.routeMode == data.routeMode && facts.requestSucceeded &&
                        facts.catalogRevision == data.versions.catalogRevision &&
                        facts.runtimeRevision == serviceRevision &&
                        facts.selectedId == serviceSelection &&
                        facts.memberIds == runtime.initialMembers &&
                        runtime.acquisitions.load() == 1 && !runtime.restores.load() &&
                        !runtime.selectionWrites.load() && !runtime.preflights.load());
                const auto hits = runtime.requests.load();
                if (direct()) {
                    QVERIFY(!details.activeNodeId && !details.previousNodeId &&
                            !runtime.activeNode.load() && !facts.activeNodeId &&
                            !facts.probeNodeId && facts.probeAction == "DIRECT");
                    const auto sent = runtime.directRequests.load();
                    QVERIFY(runtime.routeFor(routingProbeDomain) == "DIRECT");
                    QCOMPARE(runtime.requestFor(routingProbeDomain), 0u);
                    QCOMPARE(runtime.directRequests.load(), sent + 1);
                    QCOMPARE(runtime.requests.load(), hits);
                } else {
                    QVERIFY(facts.globalSelectsGroup && facts.activeNodeId == *data.selected &&
                            facts.probeNodeId == *data.selected && facts.probeAction == "PROXY");
                    QCOMPARE(runtime.requestFor(routingProbeDomain), *data.selected);
                    QCOMPARE(runtime.requests.load(), hits + 1);
                }
            };
            checkService();
            if (QTest::currentTestFailed())
                return;
            const auto rows = [&](bool waiting = false) {
                return showsModes(window, english, modeRow(), true, waiting);
            };
            const auto back = [&] {
                window->activateWindow();
                QTRY_VERIFY(routing(window) && QApplication::activeWindow() == window &&
                            window->focusWidget());
                QTest::keyClick(window->focusWidget(), Qt::Key_Escape);
                QTRY_VERIFY(!routing(window) && home(true) && entry()->hasFocus());
            };
            const auto inspect = [&](const QString& phase) {
                QTRY_VERIFY(home(true));
                QTest::mouseClick(target(), Qt::LeftButton);
                QTRY_VERIFY(QApplication::activeModalWidget());
                auto* dialog = QApplication::activeModalWidget();
                QCOMPARE(dialog->objectName(), "connectionDetails");
                QStringList lines;
                for (auto* label : dialog->findChildren<QLabel*>())
                    if (label->isVisible() && label->text().contains('\n'))
                        lines = label->text().split('\n');
                QCOMPARE(lines.size(), 4);
                QCOMPARE(lines[0].simplified(),
                         (english ? "Selected node " : "所选节点 ") + selectedName());
                const QString active = direct() ? (english ? "None" : "无") : selectedName();
                QCOMPARE(lines[1].simplified(), (english ? "Active node " : "实际出口 ") + active);
                QCOMPARE(lines[2].simplified(),
                         (english ? "Routing " : "路由 ") + modes[modeRow()]);
                QVERIFY(lines[3].simplified().startsWith(english ? "Duration " : "时长 "));
                auto* previousAction = dialog->findChild<QAbstractButton*>("confirmAction");
                if (direct())
                    QVERIFY(!previousAction || !previousAction->isVisible());
                QVERIFY(capture(dialog, english, phase, folder));
                QTest::keyClick(dialog, Qt::Key_Escape);
                QTRY_VERIFY(!QApplication::activeModalWidget() && home(true));
            };
            const auto finish = [&](unsigned sequence, RouteMode next, bool success) {
                QTRY_COMPARE(commands.changes.size(), sequence);
                const auto& command = commands.changes.back();
                const auto& payload = std::get<SetRouteMode>(command.payload);
                QVERIFY(command.sdkInstanceId == instance && payload.routeMode == next &&
                        payload.catalogRevision.value == data.versions.catalogRevision &&
                        payload.runtimeRevision.value == data.versions.runtimeRevision);
                const auto id = command.requestId.value;
                QTRY_VERIFY(session::result(sdk, instance, id).validTerminal());
                const auto result = session::result(sdk, instance, id);
                QVERIFY(result.operationKind == OperationKind::setRouteMode &&
                        result.targetRouteMode == next && !result.targetNodeId);
                if (success) {
                    QCOMPARE(result.status, RequestStatus::succeeded);
                    data.routeMode =
                        next == RouteMode::direct ? ControlMode::Direct : ControlMode::Global;
                    serviceSelection = *data.selected;
                    serviceRevision = ++data.versions.runtimeRevision;
                } else {
                    QVERIFY(result.status == RequestStatus::failed && result.error);
                }
                QTRY_VERIFY(rows() && feedback(window) == (success ? QString{} : failed));
                QVERIFY(consistent(true));
                checkService();
            };
            if (restart) {
                QVERIFY(commands.changes.empty() && commands.selections.empty());
                QCOMPARE(runtime.requests.load(), 0u);
                QVERIFY(capture(window, english, "reconnected", folder));
            } else {
                QTest::mouseClick(entry(), Qt::LeftButton);
                QTRY_VERIFY(rows());
                QVERIFY(capture(window, english, "proxy", folder));
                QVERIFY(choose(window, 2, false));
                finish(1, RouteMode::direct, true);
                if (QTest::currentTestFailed())
                    return;
                QCOMPARE(runtime.reloadWrites.load(), 1u);
                const auto hits = runtime.requests.load();
                QVERIFY(capture(window, english, "direct", folder));
                back();
                if (QTest::currentTestFailed())
                    return;
                // 目标超时不应妨碍直连改选，只有随后切回代理才检查目标可用性。
                runtime.timeoutNode = 3;
                auto* tree = window->findChild<QTreeView*>("nodeList");
                QVERIFY(tree && tree->isVisible());
                const auto candidate = node(window, 1);
                const auto cell = tree->visualRect(candidate);
                QVERIFY(cell.isValid() && tree->indexAt(cell.center()) == candidate);
                QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, cell.center());
                QTRY_COMPARE(commands.selections.size(), 1u);
                const auto& selection = commands.selections.front();
                const auto& select = std::get<SelectNode>(selection.payload);
                QVERIFY(selection.sdkInstanceId == instance && select.nodeId == NodeId{3} &&
                        select.catalogRevision.value == data.versions.catalogRevision &&
                        select.runtimeRevision.value == data.versions.runtimeRevision);
                const auto id = selection.requestId.value;
                QTRY_VERIFY(session::result(sdk, instance, id).validTerminal());
                const auto result = session::result(sdk, instance, id);
                QVERIFY(result.status == RequestStatus::succeeded &&
                        result.targetNodeId == NodeId{3} &&
                        result.operationKind == OperationKind::selectNode);
                data.selected = 3;
                ++data.versions.runtimeRevision;
                QTRY_VERIFY(home(true));
                QVERIFY(consistent(true));
                checkService();
                if (QTest::currentTestFailed())
                    return;
                QCOMPARE(runtime.reloadPreflights.load(), 1u);
                QCOMPARE(runtime.reloadWrites.load(), 1u);
                QVERIFY(capture(window, english, "selected", folder));
                inspect("details");
                if (QTest::currentTestFailed())
                    return;
                QTest::mouseClick(entry(), Qt::LeftButton);
                QTRY_VERIFY(rows());
                QVERIFY(choose(window, 1, true));
                finish(2, RouteMode::proxy, false);
                if (QTest::currentTestFailed())
                    return;
                QCOMPARE(runtime.reloadPreflights.load(), 2u);
                QCOMPARE(runtime.lastPreparedNode.load(), 3u);
                QCOMPARE(runtime.reloadWrites.load(), 1u);
                QCOMPARE(runtime.requests.load(), hits);
                QVERIFY(capture(window, english, "failed", folder));
                runtime.timeoutNode = 0;
                runtime.pauseReloadReadback = true;
                QVERIFY(choose(window, 1, false));
                QTRY_VERIFY(runtime.reloadWaiting.load() && rows(true) &&
                            feedback(window) == pending);
                const auto waiting = session::snapshot(sdk);
                QVERIFY(waiting.connectionEnabled && waiting.routeMode == RouteMode::direct &&
                        !waiting.activeNodeId && waiting.selectedNodeId == NodeId{3} &&
                        waiting.runtimeRevision.value == data.versions.runtimeRevision &&
                        reader.readCatalog() == data);
                QVERIFY(capture(window, english, "waiting", folder));
                runtime.resumeReload();
                finish(3, RouteMode::proxy, true);
                if (QTest::currentTestFailed())
                    return;
                QCOMPARE(runtime.reloadWrites.load(), 2u);
                QVERIFY(capture(window, english, "returned", folder));
                back();
                if (QTest::currentTestFailed())
                    return;
                inspect("active");
                if (QTest::currentTestFailed())
                    return;
                QTest::mouseClick(entry(), Qt::LeftButton);
                QTRY_VERIFY(rows());
                QVERIFY(choose(window, 2, true));
                finish(4, RouteMode::direct, true);
                if (QTest::currentTestFailed())
                    return;
                back();
                if (QTest::currentTestFailed())
                    return;
                QCOMPARE(runtime.reloadWrites.load(), 3u);
                QCOMPARE(commands.selections.size(), 1u);
            }
            QTest::mouseClick(power(), Qt::LeftButton);
            QTRY_VERIFY(runtime.idle() && home(false) && consistent(false));
            QVERIFY(!runtime.requestFor(routingProbeDomain) &&
                    runtime.routeFor(routingProbeDomain).empty());
            QCOMPARE(runtime.stops.load(), 1u);
            QCOMPARE(runtime.restores.load(), 1u);
            qInfo() << "D13.2" << "restart" << restart << "direct_requests"
                    << runtime.directRequests.load() << "proxy_requests" << runtime.requests.load()
                    << "reloads" << runtime.reloadWrites.load() << "selection_writes"
                    << runtime.selectionWrites.load() << "runtime_revision"
                    << data.versions.runtimeRevision;
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
        }
    }
};

QTEST_MAIN(DesktopDirectRoutingTests)
#include "desktop-direct-routing.e2e-tests.moc"
