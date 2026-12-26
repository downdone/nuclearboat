// D13.1 · HOME-09。routeMode 通过真实桌面命令、临时 SQLite 和受控请求验证全局路由。
// 回读完成前对照界面与服务。入口、租约和所有目标均在内存中，不接管系统。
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
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using namespace nuclearboat::tests::routingActions;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
namespace session = nuclearboat::tests::session;

namespace {
bool capture(QWidget* widget, bool english, const QString& phase) {
    const QString folder =
        QApplication::platformName() == "windows" ? "native-route-mode/" : "offscreen-route-mode/";
    return tests::routingActions::capture(widget, english, phase, folder);
}
} // namespace

class DesktopRouteModeTests final : public QObject {
    Q_OBJECT

private slots:
    void routeMode_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void routeMode() {
        using namespace contract;
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("mode.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        LocalCatalog data;
        QVERIFY(reader.readCatalog() == data);
        const QStringList names{"Frankfurt 01", "Tokyo 02", "Dublin 03"};
        const std::vector<std::uint64_t> members{2, 3, 4};
        for (int row = 0; row < names.size(); ++row) {
            const auto before = data.versions;
            const auto id = ++data.versions.catalogRevision;
            data.nodes.push_back({id, "127.0.0.1", 18181 + row, names[row].toStdString()});
            if (!row) {
                data.selected = id;
                ++data.versions.runtimeRevision;
            }
            QCOMPARE(
                reader.saveCatalog({"seed-" + std::to_string(id), before, data.versions}, data),
                CommitState::Committed);
        }
        // 选择中间成员，避免默认首项掩盖 GLOBAL 绑定或选择丢失。
        data.selected = 3;
        ++data.versions.runtimeRevision;
        QCOMPARE(reader.saveCatalog({"select", {4, 2}, data.versions}, data),
                 CommitState::Committed);
        data.profiles.push_back({5, "Studio.conf",
                                 "DOMAIN,profile-probe.invalid,DIRECT\n"
                                 "DOMAIN-SUFFIX,guard.invalid,REJECT\nMATCH,PROXY\n",
                                 1700000000});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"profile", {4, 3}, data.versions}, data),
                 CommitState::Committed);
        data.activeProfileId = 5;
        ++data.versions.runtimeRevision;
        QCOMPARE(reader.saveCatalog({"activate", {5, 3}, data.versions}, data),
                 CommitState::Committed);

        const QString connectName = english ? "Connect" : "连接";
        const QString routeName = english ? "Global routing" : "全局路由";
        const auto modes = modeNames(english);
        const QString pending = english ? "Switching routing mode" : "正在切换路由";
        const QString failed =
            english ? "Could not switch routing mode. Try again." : "无法切换路由，请重试";
        const auto global = [&] { return data.routeMode == ControlMode::Global; };
        const auto mode = [&] { return global() ? RouteMode::proxy : RouteMode::profile; };
        SdkInstanceId previous;
        for (bool restart : {false, true}) {
            foundation::DiagnosticBuffer diagnostics(8);
            tests::ControlledSessionRuntime runtime;
            runtime.initialMembers = members;
            runtime.initialProfileId = data.activeProfileId;
            runtime.initialRoutingRules = data.profiles.front().rules;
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
            const auto power = [&] { return control(window, connectName); };
            const auto entry = [&] { return control(window, routeName); };
            const auto home = [&](bool online) {
                if (!power() || !power()->isEnabled() || power()->isChecked() != online ||
                    !entry() || !entry()->isEnabled() || entry()->objectName() != "globalRouting" ||
                    entry()->accessibleDescription() != modes[global()])
                    return false;
                for (int row = 0; row < names.size(); ++row) {
                    const auto item = node(window, row);
                    if (item.data().toString() != names[row] ||
                        item.data(Qt::UserRole).toULongLong() != members[row] ||
                        item.data(Qt::CheckStateRole).toInt() !=
                            (row == 1 ? Qt::Checked : Qt::Unchecked))
                        return false;
                }
                return true;
            };
            const auto rows = [&](bool online, bool waiting = false) {
                return showsModes(window, english, int(global()), online, waiting);
            };
            QTRY_VERIFY(binding.synchronized() && home(false));
            const auto instance = session::snapshot(sdk).sdkInstanceId;
            const auto consistent = [&](bool online) {
                const auto state = session::snapshot(sdk);
                return state.sdkInstanceId == instance && state.catalogAvailable &&
                       state.catalogRevision.value == data.versions.catalogRevision &&
                       state.runtimeRevision.value == data.versions.runtimeRevision &&
                       state.routeMode == mode() && state.pendingRequestIds.empty() &&
                       state.activeRoutingProfileId == 5 && state.defaultRoutingProfileId == 1 &&
                       state.selectedNodeId == NodeId{3} && state.connectionEnabled == online &&
                       state.runtimeGeneration.has_value() == online &&
                       (online ? state.activeNodeId == NodeId{3} : !state.activeNodeId) &&
                       reader.readCatalog() == data;
            };
            QVERIFY(instance != previous && global() == restart && consistent(false) &&
                    runtime.idle() && commands.changes.empty());
            previous = instance;
            if (restart)
                QVERIFY(capture(window, english, "reopened"));

            QTest::mouseClick(power(), Qt::LeftButton);
            QTRY_VERIFY(home(true));
            const auto live = session::snapshot(sdk);
            QVERIFY(consistent(true) && live.runtimeGeneration);
            const auto old = runtime.openRequest();
            const auto before = runtime.inspectReload({}).binding;
            const auto checkService = [&] {
                const auto facts = runtime.inspectReload({});
                const auto details = session::read<ConnectionDetails>(
                    sdk, GetConnectionDetails{QueryId{807}, instance, *live.runtimeGeneration});
                return facts.binding == before && facts.loopbackOwned && facts.held &&
                       facts.catalogRevision == data.versions.catalogRevision &&
                       facts.runtimeRevision == data.versions.runtimeRevision &&
                       facts.routeMode == data.routeMode && facts.ruleMode == !global() &&
                       facts.globalSelectsGroup && facts.rejectFirst &&
                       facts.finalMatchSelectsGroup && facts.memberIds == members &&
                       facts.selectedId == 3 && facts.activeNodeId == 3 &&
                       facts.activeProfileId == 5 &&
                       facts.routingRules == data.profiles.front().rules &&
                       facts.requestSucceeded && facts.probeRuleLine == (global() ? 0u : 1u) &&
                       facts.probeAction == (global() ? "PROXY" : "DIRECT") &&
                       facts.probeNodeId == (global() ? 3u : 0u) && details.routeMode == mode() &&
                       details.runtimeGeneration == *live.runtimeGeneration &&
                       details.activeNodeId == NodeId{3} && details.selectedNodeId == NodeId{3} &&
                       runtime.routeFor(routingProbeDomain) == facts.probeAction &&
                       runtime.requestFor(routingProbeDomain) == facts.probeNodeId &&
                       runtime.routeFor("sub.guard.invalid") == (global() ? "PROXY" : "REJECT") &&
                       runtime.requestFor("sub.guard.invalid") == (global() ? 3u : 0u) &&
                       runtime.requestFor("other.invalid") == 3 && old.request() == 3 &&
                       runtime.acquisitions.load() == 1 && !runtime.restores.load() &&
                       !runtime.selectionWrites.load();
            };
            QVERIFY(checkService());
            QTest::mouseClick(entry(), Qt::LeftButton);
            QTRY_VERIFY(rows(true));
            QVERIFY(capture(window, english, restart ? "reconnected" : "profile"));
            const auto backToHome = [&] {
                // Esc 是窗口快捷键。模态框已关闭时，离屏平台仍可能没有激活的主窗。
                QVERIFY(routing(window) && !QApplication::activeModalWidget());
                qInfo() << "D13.1 before Esc" << "active"
                        << (QApplication::activeWindow() == window) << "focus"
                        << bool(window->focusWidget());
                window->activateWindow();
                QTRY_VERIFY(QApplication::activeWindow() == window && window->focusWidget());
                QTest::keyClick(window->focusWidget(), Qt::Key_Escape);
                QTRY_VERIFY(!routing(window));
                QTRY_VERIFY(home(true) && entry()->hasFocus());
            };
            const auto finish = [&](unsigned count, RouteMode target, bool online, bool success) {
                QTRY_COMPARE(commands.changes.size(), count);
                const auto& command = commands.changes.back();
                const auto& payload = std::get<SetRouteMode>(command.payload);
                QVERIFY(command.sdkInstanceId == instance && payload.routeMode == target &&
                        payload.catalogRevision.value == data.versions.catalogRevision &&
                        payload.runtimeRevision.value == data.versions.runtimeRevision);
                const auto id = command.requestId.value;
                QTRY_VERIFY(session::result(sdk, instance, id).validTerminal());
                const auto result = session::result(sdk, instance, id);
                QVERIFY(result.operationKind == OperationKind::setRouteMode &&
                        result.targetRouteMode == target && !result.targetNodeId &&
                        !result.targetProfileId);
                if (success) {
                    QCOMPARE(result.status, RequestStatus::succeeded);
                    ++data.versions.runtimeRevision;
                    data.routeMode =
                        target == RouteMode::proxy ? ControlMode::Global : ControlMode::Rule;
                } else {
                    QVERIFY(result.status == RequestStatus::failed && result.error);
                }
                QTRY_VERIFY(rows(online) && feedback(window) == (success ? QString{} : failed));
                QVERIFY(consistent(online));
                QVERIFY(online ? checkService() : runtime.idle());
            };
            if (!restart) {
                runtime.failGlobalBinding = true;
                QVERIFY(choose(window, 1, false));
                finish(1, RouteMode::proxy, true, false);
                if (QTest::currentTestFailed())
                    return;
                QCOMPARE(runtime.reloadWrites.load(), 2u);
                QVERIFY(capture(window, english, "failed"));
                runtime.pauseReloadReadback = true;
                QVERIFY(choose(window, 1, true));
                QTRY_VERIFY(runtime.reloadWaiting.load() && rows(true, true) &&
                            feedback(window) == pending);
                QCOMPARE(commands.changes.size(), 2u);
                const auto waiting = session::snapshot(sdk);
                const auto progress =
                    session::result(sdk, instance, commands.changes.back().requestId.value);
                // 服务已接受新计划，匹配回读之前不能提前持久化或更新已确认的模式。
                QVERIFY(progress.validPending() && progress.targetRouteMode == RouteMode::proxy &&
                        waiting.routeMode == RouteMode::profile &&
                        waiting.runtimeRevision == live.runtimeRevision &&
                        waiting.catalogRevision == live.catalogRevision &&
                        reader.readCatalog() == data &&
                        runtime.routeMode.load() == ControlMode::Global &&
                        runtime.requestFor(routingProbeDomain) == 3 && old.request() == 3);
                QVERIFY(capture(window, english, "waiting"));
                runtime.resumeReload();
                finish(2, RouteMode::proxy, true, true);
                if (QTest::currentTestFailed())
                    return;
                QCOMPARE(runtime.reloadWrites.load(), 3u);
                QVERIFY(capture(window, english, "proxy"));
                backToHome();
                if (QTest::currentTestFailed())
                    return;
                QTRY_VERIFY(control(window, names[1]) && control(window, names[1])->isEnabled());
                QTest::mouseClick(control(window, names[1]), Qt::LeftButton);
                QTRY_VERIFY(QApplication::activeModalWidget());
                auto* dialog = QApplication::activeModalWidget();
                QCOMPARE(dialog->objectName(), "connectionDetails");
                QStringList lines;
                for (auto* label : dialog->findChildren<QLabel*>())
                    if (label->isVisible() && label->text().contains('\n'))
                        lines = label->text().split('\n');
                QCOMPARE(lines.size(), 4);
                QCOMPARE(lines[0].simplified(),
                         (english ? "Selected node " : "所选节点 ") + names[1]);
                QCOMPARE(lines[1].simplified(),
                         (english ? "Active node " : "实际出口 ") + names[1]);
                QCOMPARE(lines[2].simplified(), english ? "Routing Proxy" : "路由 代理");
                QVERIFY(capture(dialog, english, "details"));
                QTest::keyClick(dialog, Qt::Key_Escape);
                QTRY_VERIFY(!QApplication::activeModalWidget() && home(true));
                QTest::mouseClick(entry(), Qt::LeftButton);
                QTRY_VERIFY(rows(true));
                runtime.failModeReadback = true;
                QVERIFY(choose(window, 0, true));
                finish(3, RouteMode::profile, true, false);
                if (QTest::currentTestFailed())
                    return;
                QCOMPARE(runtime.reloadWrites.load(), 5u);
                QVERIFY(capture(window, english, "retained"));
                QVERIFY(choose(window, 0, false));
                finish(4, RouteMode::profile, true, true);
                if (QTest::currentTestFailed())
                    return;
                QCOMPARE(runtime.reloadWrites.load(), 6u);
                QCOMPARE(runtime.reloadPreflights.load(), 4u);
                QVERIFY(capture(window, english, "restored"));
            }
            backToHome();
            if (QTest::currentTestFailed())
                return;
            QTest::mouseClick(power(), Qt::LeftButton);
            QTRY_VERIFY(runtime.idle() && home(false) && !old.request() && consistent(false));
            QVERIFY(runtime.routeFor(routingProbeDomain).empty() &&
                    !runtime.requestFor(routingProbeDomain));
            QCOMPARE(runtime.stops.load(), 1u);
            QCOMPARE(runtime.restores.load(), 1u);
            if (!restart) {
                QTest::mouseClick(entry(), Qt::LeftButton);
                QTRY_VERIFY(rows(false));
                QVERIFY(choose(window, 1, true));
                finish(5, RouteMode::proxy, false, true);
                if (QTest::currentTestFailed())
                    return;
                QCOMPARE(runtime.reloadWrites.load(), 6u);
                QVERIFY(capture(window, english, "offline"));
            } else {
                QVERIFY(commands.changes.empty() && !runtime.reloadWrites.load());
            }
            qInfo() << "D13.1" << "restart" << restart << "mode_commands" << commands.changes.size()
                    << "reload_writes" << runtime.reloadWrites.load() << "catalog_revision"
                    << data.versions.catalogRevision << "runtime_revision"
                    << data.versions.runtimeRevision << "requests" << runtime.requests.load()
                    << "stops" << runtime.stops.load();
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
        }
    }
};

QTEST_MAIN(DesktopRouteModeTests)
#include "desktop-route-mode.e2e-tests.moc"
