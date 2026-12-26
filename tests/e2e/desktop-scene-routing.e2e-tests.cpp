// D20.1 · HOME-09。sceneRouting 在真实桌面核对所选场景、三个映射和已确认的实际去向。
// 只用临时 SQLite 和受控请求，不读取设备网络身份，不修改系统或启动内核。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "sqlite-catalog-store.hpp"

#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <array>
#include <filesystem>
#include <memory>
#include <optional>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::contract;
using namespace nuclearboat::sdk::application;
using namespace nuclearboat::tests::routingActions;
using tests::nodeEditor::endpointPreferences;
namespace session = nuclearboat::tests::session;

namespace {
constexpr std::array scenes{SceneId::home, SceneId::office, SceneId::publicNetwork};
constexpr std::array modes{RouteMode::profile, RouteMode::proxy, RouteMode::direct};
constexpr std::array controls{ControlMode::Rule, ControlMode::Global, ControlMode::Direct};
enum class Attempt { succeed, mismatch, pause };

int row(ControlMode mode) {
    return mode == ControlMode::Rule ? 0 : mode == ControlMode::Global ? 1 : 2;
}

struct SceneView {
    QWidget* window;
    bool english;
    const LocalCatalog& saved;
    QStringList labels{english ? "Home Wi-Fi" : "家庭 Wi-Fi",
                       english ? "Office network" : "办公网络",
                       english ? "Public Wi-Fi" : "公共 Wi-Fi"};
    QStringList names = modeNames(english);
    QString selected = english ? "Selected" : "已选择";
    QString active = english ? "Active" : "生效中";

    bool home(bool online) const {
        const auto* power = control(window, english ? "Connect" : "连接");
        const auto* entry = control(window, english ? "Global routing" : "全局路由");
        QString description = names[row(saved.routeMode)];
        if (saved.selectedScene)
            description.prepend(labels[*saved.selectedScene] + " · ");
        return power && power->isEnabled() && power->isChecked() == online && entry &&
               entry->isEnabled() && entry->accessibleDescription() == description &&
               tests::nodeEditor::node(window, 0).data(Qt::CheckStateRole).toInt() == Qt::Checked;
    }

    bool routes() const {
        if (!saved.selectedScene)
            return showsModes(window, english, row(saved.routeMode), true);
        auto* tree = routing(window);
        if (!tree || tree->model()->rowCount() != 4)
            return false;
        for (int i = 0; i < 3; ++i) {
            const auto item = tree->model()->index(i, 0);
            const auto expected = i == row(saved.routeMode) ? active : QString{};
            if (item.data().toString() != names[i] || !item.flags().testFlag(Qt::ItemIsEnabled) ||
                item.data(Qt::AccessibleDescriptionRole).toString() != expected)
                return false;
        }
        const auto scene = tree->model()->index(3, 0);
        return scene.data().toString() == (english ? "Scene" : "场景") &&
               scene.flags().testFlag(Qt::ItemIsEnabled) &&
               scene.data(Qt::AccessibleDescriptionRole).toString() ==
                   labels[*saved.selectedScene] + " · " + selected;
    }

    bool choices() const {
        auto* tree = routing(window, "sceneActions");
        if (!tree || tree->model()->rowCount() != 3)
            return false;
        for (int i = 0; i < 3; ++i) {
            const auto item = tree->model()->index(i, 0);
            const auto edit = item.siblingAtColumn(1);
            const bool current = saved.selectedScene == std::size_t(i);
            auto description = names[row(saved.sceneModes[i])];
            if (current)
                description += " · " + selected + " · " + active;
            if (item.data().toString() != labels[i] ||
                item.data(Qt::AccessibleDescriptionRole).toString() != description ||
                item.flags().testFlag(Qt::ItemIsEnabled) == current ||
                !edit.flags().testFlag(Qt::ItemIsEnabled) ||
                edit.data(Qt::AccessibleTextRole).toString() !=
                    labels[i] + (english ? ", edit policy" : "，编辑策略"))
                return false;
        }
        return true;
    }

    bool policies(int scene, bool waiting = false) const {
        auto* tree = routing(window, "sceneModeActions");
        if (!tree || tree->model()->rowCount() != 3)
            return false;
        for (int i = 0; i < 3; ++i) {
            const auto item = tree->model()->index(i, 0);
            const bool mapped = saved.sceneModes[scene] == controls[i];
            QString description = mapped ? selected : QString{};
            if (mapped && saved.selectedScene == std::size_t(scene))
                description += " · " + active;
            if (item.data().toString() != names[i] ||
                item.data(Qt::AccessibleDescriptionRole).toString() != description ||
                item.flags().testFlag(Qt::ItemIsEnabled) != (!waiting && !mapped))
                return false;
        }
        return true;
    }
};
} // namespace

class DesktopSceneRoutingTests final : public QObject {
    Q_OBJECT

private slots:
    void sceneRouting_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void sceneRouting() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("scene.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        LocalCatalog data{{2, 2}, {{2, "proxy.invalid", 8080, "Edge 01"}}, 2};
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        data.profiles.push_back(
            {3, "Work.conf", "DOMAIN,profile-probe.invalid,DIRECT\nMATCH,PROXY\n", 1700000000});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"profile", {2, 2}, data.versions}, data),
                 CommitState::Committed);
        data.activeProfileId = 3;
        ++data.versions.runtimeRevision;
        QCOMPARE(reader.saveCatalog({"activate", {3, 2}, data.versions}, data),
                 CommitState::Committed);
        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-scene-routing/"
                                   : "offscreen-scene-routing/";
        const QString pending = english ? "Switching routing mode" : "正在切换路由";
        const QString failed =
            english ? "Could not switch routing mode. Try again." : "无法切换路由，请重试";
        SdkInstanceId previous;
        for (bool restart : {false, true}) {
            foundation::DiagnosticBuffer diagnostics(8);
            tests::ControlledSessionRuntime runtime;
            runtime.initialMembers = {2};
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
            SceneView view{window, english, data};
            const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
            const auto photo = [&](const QString& phase) {
                return capture(window, english, phase, folder);
            };
            QTRY_VERIFY(binding.synchronized() && view.home(false));
            const auto instance = session::snapshot(sdk).sdkInstanceId;
            const auto consistent = [&](bool online) {
                const auto state = session::snapshot(sdk);
                const bool active = online && data.routeMode != ControlMode::Direct;
                const auto selected =
                    data.selectedScene ? std::optional{scenes[*data.selectedScene]} : std::nullopt;
                for (int i = 0; i < 3; ++i)
                    if (state.sceneModes[i] != modes[row(data.sceneModes[i])])
                        return false;
                return state.sdkInstanceId == instance && state.selectedScene == selected &&
                       state.routeMode == modes[row(data.routeMode)] && state.catalogAvailable &&
                       state.catalogRevision.value == data.versions.catalogRevision &&
                       state.runtimeRevision.value == data.versions.runtimeRevision &&
                       state.activeRoutingProfileId == 3 && state.defaultRoutingProfileId == 1 &&
                       state.pendingRequestIds.empty() && state.selectedNodeId == NodeId{2} &&
                       (active ? state.activeNodeId == NodeId{2} : !state.activeNodeId) &&
                       state.connectionEnabled == online &&
                       state.runtimeGeneration.has_value() == online &&
                       state.proxyLeaseState ==
                           (online ? ProxyLeaseState::held : ProxyLeaseState::none) &&
                       reader.readCatalog() == data && commands.selections.empty();
            };
            QVERIFY(instance != previous && consistent(false) && runtime.idle() &&
                    data.selectedScene.has_value() == restart);
            previous = instance;
            if (restart)
                QVERIFY(photo("reopened"));
            QTest::mouseClick(power(), Qt::LeftButton);
            QTRY_VERIFY(view.home(true));
            const auto live = session::snapshot(sdk);
            QVERIFY(consistent(true) && live.runtimeGeneration);
            const auto lease = runtime.inspectReload({}).binding;
            const auto service = [&] {
                const auto facts = runtime.inspectReload({});
                const auto details = session::read<ConnectionDetails>(
                    sdk, GetConnectionDetails{QueryId{804}, instance, *live.runtimeGeneration});
                const bool proxy = data.routeMode == ControlMode::Global;
                const bool direct = data.routeMode == ControlMode::Direct;
                const auto hits = runtime.requests.load();
                // 同一对请求可以区分三种行为。配置一条直连一条代理，全局模式则统一处理。
                return facts.binding == lease && facts.loopbackOwned && facts.held &&
                       facts.routeMode == data.routeMode && facts.activeProfileId == 3 &&
                       facts.routingRules == data.profiles.front().rules && facts.selectedId == 2 &&
                       facts.activeNodeId == (direct ? 0u : 2u) && facts.requestSucceeded &&
                       details.routeMode == modes[row(data.routeMode)] &&
                       details.selectedNodeId == NodeId{2} &&
                       (direct ? !details.activeNodeId : details.activeNodeId == NodeId{2}) &&
                       runtime.routeFor(routingProbeDomain) == (proxy ? "PROXY" : "DIRECT") &&
                       runtime.requestFor(routingProbeDomain) == (proxy ? 2u : 0u) &&
                       runtime.routeFor("other.invalid") == (direct ? "DIRECT" : "PROXY") &&
                       runtime.requestFor("other.invalid") == (direct ? 0u : 2u) &&
                       runtime.requests.load() == hits + (direct  ? 0u
                                                          : proxy ? 2u
                                                                  : 1u) &&
                       runtime.acquisitions.load() == 1 && !runtime.restores.load() &&
                       !runtime.selectionWrites.load();
            };
            QVERIFY(service());
            QTest::mouseClick(control(window, english ? "Global routing" : "全局路由"),
                              Qt::LeftButton);
            QTRY_VERIFY(view.routes());
            QVERIFY(choose(window, 3, false));
            QTRY_VERIFY(view.choices());
            const auto back = [&](const QString& page, int index, int column) {
                window->activateWindow();
                QTRY_VERIFY(QApplication::activeWindow() == window && window->focusWidget());
                QTest::keyClick(window->focusWidget(), Qt::Key_Escape);
                QTRY_VERIFY(routing(window, page) && routing(window, page)->hasFocus() &&
                            routing(window, page)->currentIndex() ==
                                routing(window, page)->model()->index(index, column));
            };
            unsigned submitted{};
            const auto change = [&](std::optional<int> scene, RouteMode mode,
                                    Attempt attempt = Attempt::succeed) {
                const bool select = mode == RouteMode::scene;
                const bool edit = scene && !select;
                const auto target = scene ? std::optional{scenes[*scene]} : std::nullopt;
                const auto catalog = CatalogRevision{data.versions.catalogRevision};
                const auto revision = RuntimeRevision{data.versions.runtimeRevision};
                const auto writes = runtime.reloadWrites.load();
                const auto checks = runtime.reloadPreflights.load();
                const auto reads = runtime.reloadReads.load();
                const auto before = data.routeMode;
                const auto page = select ? "sceneActions"
                                  : edit ? "sceneModeActions"
                                         : "routingActions";
                runtime.failModeReadback = attempt == Attempt::mismatch;
                runtime.pauseReloadReadback = attempt == Attempt::pause;
                QVERIFY(choose(window, select ? *scene : int(mode), submitted % 2 == 0, page));
                ++submitted;
                QTRY_COMPARE(commands.changes.size(), submitted);
                const auto& command = commands.changes.back();
                QVERIFY(command.sdkInstanceId == instance && command.validPayload());
                if (edit) {
                    const SetSceneRouteMode expected{*target, mode, catalog, revision};
                    QVERIFY(std::get_if<SetSceneRouteMode>(&command.payload) &&
                            std::get<SetSceneRouteMode>(command.payload) == expected);
                } else {
                    const SetRouteMode expected{mode, catalog, revision, target};
                    QVERIFY(std::get_if<SetRouteMode>(&command.payload) &&
                            std::get<SetRouteMode>(command.payload) == expected);
                }
                const auto id = command.requestId.value;
                if (attempt == Attempt::pause) {
                    QTRY_VERIFY(runtime.reloadWaiting.load() && view.policies(*scene, true) &&
                                feedback(window) == pending);
                    const auto progress = session::result(sdk, instance, id);
                    const auto snapshot = session::snapshot(sdk);
                    QVERIFY(progress.validPending() && progress.targetSceneId == target &&
                            progress.targetRouteMode == mode &&
                            snapshot.runtimeRevision == revision &&
                            snapshot.routeMode == modes[row(before)] &&
                            snapshot.sceneModes[*scene] == modes[row(before)] &&
                            reader.readCatalog() == data &&
                            runtime.routeMode.load() == ControlMode::Global);
                    QVERIFY(photo("waiting"));
                    runtime.resumeReload();
                }
                QTRY_VERIFY(session::result(sdk, instance, id).validTerminal());
                const auto result = session::result(sdk, instance, id);
                QVERIFY(result.targetRouteMode == mode && result.targetSceneId == target &&
                        result.operationKind == (edit ? OperationKind::setSceneRouteMode
                                                      : OperationKind::setRouteMode));
                if (attempt == Attempt::mismatch) {
                    QVERIFY(result.status == RequestStatus::failed && result.error);
                    QCOMPARE(runtime.reloadWrites.load(), writes + 2);
                } else {
                    QCOMPARE(result.status, RequestStatus::succeeded);
                    ++data.versions.runtimeRevision;
                    if (edit) {
                        data.sceneModes[*scene] = controls[int(mode)];
                        if (data.selectedScene == std::size_t(*scene))
                            data.routeMode = data.sceneModes[*scene];
                    } else {
                        data.selectedScene = scene;
                        data.routeMode = select ? data.sceneModes[*scene] : controls[int(mode)];
                    }
                    const unsigned reload = before != data.routeMode;
                    QCOMPARE(runtime.reloadWrites.load(), writes + reload);
                    QCOMPARE(runtime.reloadPreflights.load(), checks + reload);
                    // 非当前映射不访问服务。切入或切出相同策略仍须核实一次现有出口。
                    if (!reload)
                        QCOMPARE(runtime.reloadReads.load(), reads + (edit ? 0u : 1u));
                }
                QTRY_VERIFY(feedback(window) ==
                                (attempt == Attempt::mismatch ? failed : QString{}) &&
                            (select ? view.choices()
                             : edit ? view.policies(*scene)
                                    : view.routes()));
                QVERIFY(consistent(true) && service());
            };
            if (!restart) {
                const QStringList keys{"home", "office", "public"};
                const QStringList policies{"profile", "proxy", "direct"};
                QVERIFY(photo("initial"));
                for (int i = 0; i < 3; ++i) {
                    // 预先给非当前场景分配映射，只推进持久化版本，不得重载在用线路。
                    if (i) {
                        QVERIFY(choose(window, i, true, "sceneActions", 1));
                        QTRY_VERIFY(view.policies(i));
                        change(i, modes[i]);
                        if (QTest::currentTestFailed())
                            return;
                        if (i == 1)
                            QVERIFY(photo("inactive"));
                        back("sceneActions", i, 1);
                        QTRY_VERIFY(view.choices());
                    }
                    change(i, RouteMode::scene);
                    if (QTest::currentTestFailed())
                        return;
                    QVERIFY(choose(window, i, false, "sceneActions", 1));
                    QTRY_VERIFY(view.policies(i));
                    if (!i) {
                        change(i, RouteMode::proxy, Attempt::mismatch);
                        if (QTest::currentTestFailed())
                            return;
                        QVERIFY(photo("failed"));
                    }
                    for (int step = 1; step <= 3; ++step) {
                        const int mode = (i + step) % 3;
                        change(i, modes[mode], !i && step == 1 ? Attempt::pause : Attempt::succeed);
                        if (QTest::currentTestFailed())
                            return;
                        QVERIFY(photo(keys[i] + "-" + policies[mode]));
                    }
                    back("sceneActions", i, 1);
                    QTRY_VERIFY(view.choices());
                }
                QVERIFY(data.sceneModes == controls);
                QVERIFY(photo("mapped"));
                back("routingActions", 3, 0);
                QTRY_VERIFY(view.routes());
                QVERIFY(photo("effective"));
                // 切出时即使选择相同的实际模式，也要清除场景，保留三份策略。
                change(std::nullopt, RouteMode::direct);
                if (QTest::currentTestFailed())
                    return;
                QVERIFY(!data.selectedScene && photo("ordinary"));
                QVERIFY(choose(window, 3, true));
                QTRY_VERIFY(view.choices());
                change(2, RouteMode::scene);
                if (QTest::currentTestFailed())
                    return;
            } else {
                QVERIFY(commands.changes.empty() && !runtime.reloadWrites.load() &&
                        data.sceneModes == controls && data.selectedScene == 2);
                QVERIFY(photo("reconnected"));
            }
            back("routingActions", 3, 0);
            QTRY_VERIFY(view.routes());
            QTest::keyClick(routing(window), Qt::Key_Escape);
            QTRY_VERIFY(view.home(true));
            QTest::mouseClick(power(), Qt::LeftButton);
            QTRY_VERIFY(view.home(false) && runtime.idle() && consistent(false));
            QCOMPARE(runtime.stops.load(), 1u);
            QCOMPARE(runtime.restores.load(), 1u);
            qInfo() << "D20.1" << "restart" << restart << "commands" << commands.changes.size()
                    << "reloads" << runtime.reloadWrites.load() << "runtime_revision"
                    << data.versions.runtimeRevision << "catalog_revision"
                    << data.versions.catalogRevision;
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
        }
    }
};

QTEST_MAIN(DesktopSceneRoutingTests)
#include "desktop-scene-routing.e2e-tests.moc"
