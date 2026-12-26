// D21.3 · HOME-10/06/07、E2E-17/20。fallbackExit 在同一窗口区分所选、出口与授权。
// 用真实临时目录和 Qt 命令，代理、HTTP 测量和刷新来源均受控，不访问外网或系统设置。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "sqlite-catalog-store.hpp"

#include <QComboBox>
#include <QDialog>
#include <QLineEdit>
#include <QMenu>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::contract;
using namespace nuclearboat::sdk::application;
using namespace nuclearboat::tests::routingActions;
using tests::nodeEditor::action;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
namespace session = nuclearboat::tests::session;

namespace {
constexpr auto studioUrl = "https://studio.invalid/list";
struct Feed final : RemoteSourceReader {
    std::atomic_uint calls{};
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        if (stop.stop_requested() || source.url != studioUrl)
            return RemoteReadFailure::InvalidInput;
        ++calls;
        return std::string{
            "proxies:\n  - {name: Studio New, type: http, server: studio.invalid, port: 8080}\n"};
    }
};

struct Platform final : NetworkStatusMonitor {
    std::optional<NetworkSample> latest() const noexcept override {
        return NetworkSample{NetworkState::Online, 1};
    }
};

struct Commands final : DesktopCommands {
    explicit Commands(DesktopCommands& sink) : sink(sink) {}
    DesktopCommands& sink;
    std::vector<RequestId> appends, refreshes;
    std::vector<DeleteNodeSubscription> deletions;
    unsigned unexpected{};
    void submitCommand(DesktopCommand command,
                       std::function<void(CommandReceipt)> receive) override {
        if (std::holds_alternative<CommitImport>(command.payload))
            appends.push_back(command.requestId);
        else if (std::holds_alternative<RefreshNodeSubscription>(command.payload))
            refreshes.push_back(command.requestId);
        else if (auto* remove = std::get_if<DeleteNodeSubscription>(&command.payload))
            deletions.push_back(*remove);
        else if (std::holds_alternative<SelectNode>(command.payload) ||
                 std::holds_alternative<SetRouteMode>(command.payload) || command.isStop())
            ++unexpected;
        sink.submitCommand(std::move(command), std::move(receive));
    }
};

QDialog* dialog(const QString& name) {
    auto* sheet = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    return sheet && sheet->objectName() == name ? sheet : nullptr;
}

bool onlyOriginalChecked(QWidget* window) {
    auto* list = routing(window, "nodeList");
    if (!list)
        return false;
    auto* model = list->model();
    int checked{};
    for (int g = 0; g < model->rowCount(); ++g) {
        const auto group = model->index(g, 0);
        for (int i = 0; i < model->rowCount(group); ++i) {
            const auto item = model->index(i, 0, group);
            if (item.data(Qt::CheckStateRole).toInt() == Qt::Checked) {
                if (item.data(Qt::UserRole).toULongLong() != 2)
                    return false;
                ++checked;
            }
        }
    }
    return checked == 1;
}
} // namespace

class DesktopFallbackExitTests final : public QObject {
    Q_OBJECT

private slots:
    void fallbackExit_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void fallbackExit() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("exit.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        const auto river =
            reader.protectSubscriptionSource(3, "https://river.invalid/list", "", "", 500);
        const auto studio = reader.protectSubscriptionSource(4, studioUrl, "", "", 500);
        QVERIFY(river && studio);
        LocalCatalog data{{2, 2}, {{2, "local.invalid", 8080, "Edge A", true}}, 2};
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        for (int i = 0; i < 3; ++i) {
            data.nodes.push_back({std::uint64_t(3 + i), "river.invalid", 8090 + i,
                                  "River 0" + std::to_string(i + 1)});
            data.nodes.back().subscriptionId = 3;
        }
        data.subscriptions.push_back({3, "River", 1700000000, *river});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"river", {2, 2}, data.versions}, data),
                 CommitState::Committed);
        data.nodes.push_back({6, "studio.invalid", 8080, "Studio 01"});
        data.nodes.back().subscriptionId = 4;
        data.subscriptions.push_back({4, "Studio", 1700100000, *studio});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"studio", {3, 2}, data.versions}, data),
                 CommitState::Committed);
        data.fallbackEnabled = true;
        data.fallbackGroupId = 3;
        ++data.versions.runtimeRevision;
        QCOMPARE(reader.saveCatalog({"policy", {4, 2}, data.versions}, data),
                 CommitState::Committed);

        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-fallback-exit/"
                                   : "offscreen-fallback-exit/";
        const QString fallback = english ? "Fallback · River 02" : "回退 · River 02";
        const QString interrupted =
            english ? "Connection interrupted · Edge A" : "连接已中断 · Edge A";
        const NodeId selected{2}, active{4};
        foundation::DiagnosticBuffer diagnostics(8);
        tests::ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3, 4, 5, 6};
        VerifiedSession verified{runtime};
        auto feed = std::make_shared<Feed>();
        std::atomic_uint manual{}, checks{}, candidates{};
        std::atomic_bool invalid{};
        ProbeService measure;
        measure.execute = [&](const ProbeTask& task, std::stop_token) {
            const auto& id = task.identity;
            if (id.purpose != ProbePurpose::Manual || id.method != ProbeMethod::Http ||
                task.target.nodeId != 2 || id.generation)
                invalid = true;
            ++manual;
            return LatencyResult{id, LatencyStatus::Failed, {}};
        };
        ActiveExitCheck exit;
        exit.monitor = std::make_shared<Platform>();
        exit.inspect = [&] {
            return ActiveExitFacts{runtime.generation.load(), runtime.activeNode.load(),
                                   runtime.liveServices.load() == 1, runtime.held.load()};
        };
        exit.probe.execute = [&](const ProbeTask& task, std::stop_token stop) {
            const auto& id = task.identity;
            if (stop.stop_requested() || id.purpose != ProbePurpose::ActiveExit ||
                id.method != ProbeMethod::Http || id.generation != runtime.generation.load() ||
                task.target.nodeId != 2 || !runtime.held.load())
                invalid = true;
            ++checks;
            return LatencyResult{id, LatencyStatus::Failed, {}};
        };
        exit.fallbackTargetId = 61;
        exit.fallbackProbe.execute = [&](const ProbeTask& task, std::stop_token stop) {
            const auto& id = task.identity;
            const auto number = ++candidates;
            const auto member = task.target.nodeId;
            if (stop.stop_requested() || id.purpose != ProbePurpose::Fallback ||
                id.probeTargetId != 61 || id.method != ProbeMethod::Http ||
                id.generation != runtime.generation.load() || !runtime.held.load() ||
                id.catalogRevision != (number <= 3 ? 4u : 7u) ||
                member != (number <= 3 ? number + 2 : 7u))
                invalid = true;
            // 指定组有两个等快成员。按目录顺序选中第二个，不跨组找更快成员。
            if (member == 7)
                return LatencyResult{id, LatencyStatus::Timeout, {}};
            return LatencyResult{id, LatencyStatus::Success, member == 3 ? 83u : 21u};
        };
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr, feed,
                &runtime, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {},
            measure, endpointPreferences(english, ProbeMethod::Http), SessionExecution::worker, {},
            {}, std::move(exit));
        Commands commands(sdk);
        bool released{};
        DesktopBinding binding(
            {commands, sdk, sdk}, diagnostics,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        window->activateWindow();
        const auto photo = [&](const QString& phase) {
            return capture(window, english, phase, folder);
        };
        const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
        const auto home = [&](const QString& name, bool live) {
            const auto* target = control(window, name);
            return !QApplication::activeModalWidget() && feedback(window).isEmpty() && power() &&
                   power()->isEnabled() && power()->isChecked() == live && target &&
                   target->isEnabled() == (live || name == interrupted) &&
                   onlyOriginalChecked(window);
        };
        QTRY_VERIFY(binding.synchronized() && home("Edge A", false));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        const auto consistent = [&](const DesktopSnapshot& state) {
            const auto group =
                data.fallbackGroupId ? std::optional{GroupId{*data.fallbackGroupId}} : std::nullopt;
            return state.sdkInstanceId == instance && state.catalogAvailable &&
                   state.pendingRequestIds.empty() && state.selectedNodeId == selected &&
                   state.runtimeRevision.value == data.versions.runtimeRevision &&
                   state.catalogRevision.value == data.versions.catalogRevision &&
                   state.fallbackEnabled == data.fallbackEnabled &&
                   state.fallbackGroupId == group && state.routeMode == RouteMode::profile &&
                   !state.selectedScene && !commands.unexpected && !invalid.load() &&
                   reader.readCatalog() == data;
        };
        QVERIFY(consistent(initial) && initial.measurementAvailable && runtime.idle());
        auto* tree = routing(window, "nodeList");
        const auto test = node(window, 0, 1);
        QVERIFY(test.flags().testFlag(Qt::ItemIsEnabled));
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          tree->visualRect(test).center());
        QTRY_COMPARE(node(window, 0, 1).data().toString(), english ? "Failed" : "失败");
        QTRY_VERIFY(home("Edge A", false));
        QVERIFY(manual.load() == 1 && !checks.load() && !candidates.load() &&
                !runtime.selectionWrites.load() && runtime.idle() &&
                consistent(session::snapshot(sdk)));
        QVERIFY(photo("manual"));
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(home("Edge A", true));
        const auto live = session::snapshot(sdk);
        QVERIFY(consistent(live) && live.runtimeGeneration && live.activeNodeId == selected &&
                runtime.request() == 2 && !candidates.load());
        const auto generation = *live.runtimeGeneration;
        const auto lease = runtime.inspectReload({}).binding;
        const auto old = runtime.openRequest();
        QVERIFY(photo("connected"));
        sdk.reportExitConcern(generation, selected);
        QTRY_VERIFY(home(fallback, true));
        const auto viaRiver = [&] {
            const auto state = session::snapshot(sdk);
            return consistent(state) && state.connectionEnabled &&
                   state.runtimeGeneration == generation && state.activeNodeId == active &&
                   state.proxyLeaseState == ProxyLeaseState::held && !state.interruptedNodeId &&
                   runtime.generation.load() == generation.value &&
                   runtime.selectedNode.load() == 2 && runtime.activeNode.load() == 4 &&
                   runtime.controlPort.load() == lease.controlPort &&
                   runtime.httpPort.load() == lease.httpPort && runtime.request() == 4 &&
                   old.request() == 2 && runtime.held.load() && runtime.acquisitions.load() == 1 &&
                   !runtime.restores.load() && runtime.selectionWrites.load() == 1 &&
                   checks.load() == 2 && candidates.load() == 3;
        };
        QVERIFY(viaRiver() && photo("fallback"));
        const auto details = session::read<ConnectionDetails>(
            sdk, GetConnectionDetails{QueryId{84}, instance, generation});
        QVERIFY(details.activeNodeId == active && details.selectedNodeId == selected &&
                details.routeMode == RouteMode::profile && details.runtimeGeneration == generation);
        QTest::mouseClick(control(window, fallback), Qt::LeftButton);
        QTRY_VERIFY(dialog("connectionDetails"));
        auto* sheet = dialog("connectionDetails");
        QStringList lines;
        for (auto* label : sheet->findChildren<QLabel*>())
            if (label->isVisible() && label->text().contains('\n'))
                lines = label->text().split('\n');
        QCOMPARE(lines.size(), 4);
        QCOMPARE(lines[0].simplified(), english ? "Selected node Edge A" : "所选节点 Edge A");
        QCOMPARE(lines[1].simplified(), english ? "Active node River 02" : "实际出口 River 02");
        auto* use = sheet->findChild<QAbstractButton*>("confirmAction");
        QVERIFY(use && use->isVisible() && use->isEnabled());
        QCOMPARE(use->accessibleName(), english ? "Use selected node" : "切回所选节点");
        QVERIFY(capture(sheet, english, "details", folder));
        QTest::keyClick(sheet, Qt::Key_Escape);
        QTRY_VERIFY(home(fallback, true));
        window->activateWindow();
        QTRY_VERIFY(QApplication::activeWindow() == window && window->focusWidget());
        // 原生窗口从模态页返回时，焦点窗口的快捷键上下文可能仍在切换。
        auto* toolbar = window->findChild<QWidget*>("nodeToolbar");
        QVERIFY(toolbar);
        auto* searchButton = action(toolbar, english ? "Search" : "搜索");
        QVERIFY(searchButton && searchButton->isEnabled());
        QTest::mouseClick(searchButton, Qt::LeftButton);
        auto* search = window->findChild<QLineEdit*>("nodeSearch");
        QTRY_VERIFY(search && search->isVisible());
        QTest::keyClicks(search, "River");
        QTRY_VERIFY(!onlyOriginalChecked(window));
        auto* more = action(toolbar, english ? "More" : "更多");
        QVERIFY(more && more->isEnabled());
        QTest::mouseClick(more, Qt::LeftButton);
        QTRY_VERIFY(qobject_cast<QMenu*>(QApplication::activePopupWidget()));
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        auto* locate = menu->actions().front();
        QCOMPARE(locate->text(), english ? "Locate current node" : "定位当前节点");
        QVERIFY(locate->isEnabled());
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                          menu->actionGeometry(locate).center());
        QTRY_VERIFY(home(fallback, true) && search->isHidden() && search->text().isEmpty());
        tree = routing(window, "nodeList");
        QTRY_VERIFY(tree && tree->hasFocus() && tree->currentIndex() == node(window, 0) &&
                    tree->isExpanded(tree->currentIndex().parent()) &&
                    tree->viewport()->rect().contains(tree->visualRect(tree->currentIndex())));
        QVERIFY(viaRiver() && photo("located"));

        // D07.5 与 D11.1 均在回退后先制造一次不一致的回读。撤回和重试必须沿用出口 B。
        auto* add = window->findChild<QToolButton*>("titleAdd");
        QVERIFY(add && add->isVisible() && add->isEnabled());
        QTest::mouseClick(add, Qt::LeftButton);
        auto* type = window->findChild<QComboBox*>("nodeType");
        QVERIFY(type && type->findText("HTTP") >= 0);
        type->setCurrentText("HTTP");
        const auto input = [&](const QString& key) { return window->findChild<QLineEdit*>(key); };
        QTRY_VERIFY(input("httpServer") && input("httpServer")->isVisible());
        QVERIFY(input("httpPort") && input("httpRemark"));
        input("httpServer")->setText("127.0.0.1");
        input("httpPort")->setText("18182");
        input("httpRemark")->setText("Edge C");
        const auto save = [&] { return action(window, english ? "Save" : "保存"); };
        for (int attempt = 0; attempt < 2; ++attempt) {
            QTRY_VERIFY(save() && save()->isEnabled());
            QTest::mouseClick(save(), Qt::LeftButton);
            QTRY_VERIFY(dialog("httpPreview"));
            auto* confirm = dialog("httpPreview")->findChild<QAbstractButton*>("confirmAction");
            QVERIFY(confirm && confirm->isEnabled());
            runtime.failReloadReadback = !attempt;
            QTest::mouseClick(confirm, Qt::LeftButton);
            QTRY_COMPARE(commands.appends.size(), std::size_t(attempt + 1));
            const auto request = commands.appends.back().value;
            QTRY_VERIFY(session::result(sdk, instance, request).validTerminal());
            const auto result = session::result(sdk, instance, request);
            if (!attempt) {
                QCOMPARE(result.status, RequestStatus::failed);
                const QString failed =
                    english ? "Could not add the node. Try again." : "添加节点失败，请重试";
                QTRY_VERIFY(feedback(window) == failed && save() && save()->isEnabled());
                QVERIFY(viaRiver() && runtime.reloadWrites.load() == 2 && photo("append-failed"));
            } else {
                QCOMPARE(result.status, RequestStatus::succeeded);
                ++data.versions.catalogRevision;
                data.nodes.push_back({7, "127.0.0.1", 18182, "Edge C"});
                QTRY_VERIFY(home(fallback, true) && node(window, 1).data().toString() == "Edge C");
                QVERIFY(viaRiver() && runtime.reloadWrites.load() == 3 && photo("appended"));
            }
        }
        for (int attempt = 0; attempt < 2; ++attempt) {
            runtime.failReloadReadback = !attempt;
            QVERIFY(choose(window, 2, true, "nodeList", 1));
            QTRY_COMPARE(commands.refreshes.size(), std::size_t(attempt + 1));
            const auto request = commands.refreshes.back().value;
            QTRY_VERIFY(session::result(sdk, instance, request).validTerminal());
            const auto result = session::result(sdk, instance, request);
            QVERIFY(result.targetSubscriptionId == SubscriptionId{4});
            const auto studioRow = [&] {
                return routing(window, "nodeList")->model()->index(2, 0);
            };
            if (!attempt) {
                QCOMPARE(result.status, RequestStatus::failed);
                const QString failed = english ? "Update failed" : "更新失败";
                QTRY_VERIFY(home(fallback, true) &&
                            studioRow().data(Qt::UserRole + 1).toString().endsWith(failed));
                QVERIFY(viaRiver() && runtime.reloadWrites.load() == 5 && photo("refresh-failed"));
            } else {
                QCOMPARE(result.status, RequestStatus::succeeded);
                const auto after = session::snapshot(sdk);
                QCOMPARE(after.nodeGroups.size(), 3u);
                const auto updated = after.nodeGroups.back().updatedAtUtc;
                QVERIFY(updated > data.subscriptions.back().updatedAtUtc);
                data.subscriptions.back().updatedAtUtc = updated;
                data.nodes[4].name = "Studio New";
                ++data.versions.catalogRevision;
                QTRY_VERIFY(home(fallback, true) &&
                            studioRow().model()->index(0, 0, studioRow()).data().toString() ==
                                "Studio New");
                QVERIFY(viaRiver() && runtime.reloadWrites.load() == 6 && photo("refreshed"));
            }
        }
        QCOMPARE(feed->calls.load(), 2u);
        const auto facts = runtime.inspectReload({});
        QVERIFY(facts.binding == lease && facts.activeNodeId == 4 && facts.selectedId == 2 &&
                facts.catalogRevision == data.versions.catalogRevision &&
                facts.memberIds.size() == data.nodes.size());

        // 删除仅命中出口的订阅。确认必须绑定所选与实际两个不同的身份。
        QVERIFY(choose(window, 1, true, "nodeList", 2));
        QTRY_VERIFY(dialog("subscriptionDetails"));
        auto* remove =
            dialog("subscriptionDetails")->findChild<QAbstractButton*>("deleteSubscription");
        QVERIFY(remove && remove->isEnabled());
        QTest::mouseClick(remove, Qt::LeftButton);
        QTRY_VERIFY(dialog("deleteSubscriptionConfirmation"));
        auto* removal = dialog("deleteSubscriptionConfirmation");
        auto* confirm = removal->findChild<QAbstractButton*>("confirmAction");
        QVERIFY(confirm && confirm->isEnabled());
        QCOMPARE(confirm->accessibleName(), english ? "Disconnect and delete" : "断开并删除");
        const QString question =
            english ? "Disconnect first, then delete subscription “River” and its 3 nodes?"
                    : "先断开连接，再删除订阅“River”及其中的 3 个节点？";
        QVERIFY(std::ranges::any_of(removal->findChildren<QLabel*>(), [&](auto* label) {
            return label->isVisible() && label->text() == question;
        }));
        QVERIFY(viaRiver() && capture(removal, english, "confirm-delete", folder));
        QTest::mouseClick(confirm, Qt::LeftButton);
        QTRY_COMPARE(commands.deletions.size(), 1u);
        const auto& scope = commands.deletions.front().confirmation;
        QVERIFY(scope.subscriptionId == SubscriptionId{3} && scope.selectedNodeId == selected &&
                scope.activeNodeId == active && scope.generation == generation &&
                scope.catalogRevision.value == data.versions.catalogRevision &&
                scope.runtimeRevision.value == data.versions.runtimeRevision);
        data.subscriptions.erase(data.subscriptions.begin());
        std::erase_if(data.nodes, [](const auto& item) { return item.subscriptionId == 3; });
        ++data.versions.catalogRevision;
        data.highestRemovedNodeId = 5;
        data.fallbackEnabled = false;
        data.fallbackGroupId.reset();
        QTRY_VERIFY(home("Edge A", false) && consistent(session::snapshot(sdk)));
        const auto stopped = session::snapshot(sdk);
        QVERIFY(stopped.connectionState == ConnectionState::off && !stopped.activeNodeId &&
                !stopped.runtimeGeneration && !stopped.interruptedNodeId &&
                stopped.proxyLeaseState == ProxyLeaseState::none && runtime.idle() &&
                runtime.restores.load() == 1 && runtime.stops.load() == 1 &&
                runtime.permitDeliveries.load() == 1 && !old.request() && photo("deleted"));

        // 重新授权当前本地组。C 核验失败时不能把仍在的 Studio 纳入范围。
        auto* entry = control(window, english ? "Global routing" : "全局路由");
        QVERIFY(entry && entry->isEnabled());
        QTest::mouseClick(entry, Qt::LeftButton);
        QTRY_VERIFY(routing(window, "fallbackActions"));
        QVERIFY(choose(window, 0, false, "fallbackActions"));
        ++data.versions.runtimeRevision;
        data.fallbackEnabled = true;
        QTRY_VERIFY(routing(window, "fallbackActions") &&
                    routing(window, "fallbackActions")->model()->rowCount() == 2 &&
                    consistent(session::snapshot(sdk)));
        window->activateWindow();
        QTRY_VERIFY(window->isActiveWindow() && window->focusWidget());
        QTest::keyClick(window->focusWidget(), Qt::Key_Escape);
        QTRY_VERIFY(home("Edge A", false));
        runtime.initialMembers = {2, 6, 7};
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(home("Edge A", true));
        const auto next = session::snapshot(sdk);
        QVERIFY(next.runtimeGeneration && *next.runtimeGeneration > generation &&
                next.activeNodeId == selected && consistent(next) && runtime.request() == 2 &&
                photo("reconnected"));
        sdk.reportExitConcern(*next.runtimeGeneration, selected);
        QTRY_VERIFY(home(interrupted, false));
        const auto lost = session::snapshot(sdk);
        QVERIFY(consistent(lost) && lost.interruptedNodeId == selected && !lost.activeNodeId &&
                !lost.runtimeGeneration && lost.connectionState == ConnectionState::off &&
                lost.proxyLeaseState == ProxyLeaseState::none && runtime.idle() &&
                !runtime.request() && runtime.acquisitions.load() == 2 &&
                runtime.restores.load() == 2 && runtime.permitDeliveries.load() == 2);
        QCOMPARE(runtime.selectionWrites.load(), 1u);
        QCOMPARE(checks.load(), 4u);
        QCOMPARE(candidates.load(), 4u);
        QVERIFY(photo("interrupted"));
        qInfo() << "D21.3" << "manual" << manual.load() << "checks" << checks.load() << "candidates"
                << candidates.load() << "switches" << runtime.selectionWrites.load() << "reloads"
                << runtime.reloadWrites.load() << "stops" << runtime.stops.load();
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
        QVERIFY(reader.readCatalog() == data);
    }
};

QTEST_MAIN(DesktopFallbackExitTests)
#include "desktop-fallback-exit.e2e-tests.moc"
