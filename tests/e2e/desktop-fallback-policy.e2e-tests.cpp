// D21.2 · HOME-10。fallbackPolicy 验证用户授权的分组范围、撤权及重开后的持久选择。
// 临时 SQLite 和受控服务独立核对双版本与流量。此步不触发故障或自动换线。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "sqlite-catalog-store.hpp"

#include <QDialog>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::contract;
using namespace nuclearboat::sdk::application;
using namespace nuclearboat::tests::routingActions;
using tests::nodeEditor::endpointPreferences;
namespace session = nuclearboat::tests::session;

namespace {
struct Commands final : DesktopCommands {
    explicit Commands(DesktopCommands& sink) : sink(sink) {}
    DesktopCommands& sink;
    std::vector<DesktopCommand> policies, removals;
    unsigned unexpected{};
    void submitCommand(DesktopCommand command,
                       std::function<void(CommandReceipt)> receive) override {
        if (std::holds_alternative<SetFallbackPolicy>(command.payload))
            policies.push_back(command);
        else if (std::holds_alternative<DeleteNodeSubscription>(command.payload))
            removals.push_back(command);
        else if (!std::holds_alternative<SetConnectionEnabled>(command.payload))
            ++unexpected;
        sink.submitCommand(std::move(command), std::move(receive));
    }
};

QDialog* dialog(const QString& name) {
    auto* sheet = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    return sheet && sheet->objectName() == name ? sheet : nullptr;
}

struct PolicyView {
    QWidget* window;
    bool english;
    const LocalCatalog& data;
    const QString current = english ? "Current node’s group" : "当前节点所在分组";
    const QString local = english ? "Local nodes" : "本地";

    QString name(std::uint64_t id) const {
        if (!id)
            return current;
        if (id == 1)
            return local;
        for (const auto& group : data.subscriptions)
            if (group.id == id)
                return QString::fromStdString(group.name);
        return {};
    }

    bool policy(bool online) const {
        auto* list = routing(window, "fallbackActions");
        if (!list || list->model()->rowCount() != (data.fallbackEnabled ? 2 : 1) ||
            !feedback(window).isEmpty() || !showsModes(window, english, 0, online))
            return false;
        const auto toggle = list->model()->index(0, 0);
        const QString state =
            data.fallbackEnabled ? (english ? "On" : "开启") : (english ? "Off" : "关闭");
        if (toggle.data().toString() != (english ? "Enable fallback" : "启用回退") ||
            toggle.flags().testFlag(Qt::ItemIsEnabled) != data.selected.has_value() ||
            toggle.data(Qt::AccessibleDescriptionRole).toString() != state)
            return false;
        if (!data.fallbackEnabled)
            return true;
        const auto scope = list->model()->index(1, 0);
        return scope.flags().testFlag(Qt::ItemIsEnabled) &&
               scope.data().toString() == (english ? "Fallback scope" : "回退范围") &&
               scope.data(Qt::AccessibleDescriptionRole).toString() ==
                   name(data.fallbackGroupId.value_or(0));
    }

    std::uint64_t group(int row) const {
        return row < 2 ? std::uint64_t(row) : data.subscriptions.at(row - 2).id;
    }

    bool groups() const {
        auto* list = routing(window, "groupActions");
        if (!list || !feedback(window).isEmpty() ||
            list->model()->rowCount() != int(data.subscriptions.size()) + 2)
            return false;
        const QString mark = english ? "Selected" : "已选择";
        for (int row = 0; row < list->model()->rowCount(); ++row) {
            const auto index = list->model()->index(row, 0);
            const bool selected = group(row) == data.fallbackGroupId.value_or(0);
            if (index.data().toString() != name(group(row)) ||
                index.flags().testFlag(Qt::ItemIsEnabled) == selected ||
                index.data(Qt::AccessibleDescriptionRole).toString() !=
                    (selected ? mark : QString{}))
                return false;
        }
        return true;
    }
};
} // namespace

class DesktopFallbackPolicyTests final : public QObject {
    Q_OBJECT

private slots:
    void fallbackPolicy_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void fallbackPolicy() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("fallback.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        const auto studio =
            reader.protectSubscriptionSource(2, "https://studio.invalid/list", "", "", 500);
        const auto river =
            reader.protectSubscriptionSource(4, "https://river.invalid/list", "", "", 500);
        QVERIFY(studio && river);
        LocalCatalog data{
            {2, 2},
            {{2, "first.invalid", 8080, "Studio 01"}, {3, "second.invalid", 8081, "Studio 02"}},
            2};
        data.nodes[0].subscriptionId = data.nodes[1].subscriptionId = 2;
        data.subscriptions.push_back({2, "Studio", 1700000000, *studio});
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        data.nodes.push_back({4, "local.invalid", 8082, "Local 01", true});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"local", {2, 2}, data.versions}, data),
                 CommitState::Committed);
        data.nodes.push_back({5, "river.invalid", 8083, "River 01"});
        data.nodes.back().subscriptionId = 4;
        data.subscriptions.push_back({4, "River", 1700100000, *river});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"river", {3, 2}, data.versions}, data),
                 CommitState::Committed);

        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-fallback-policy/"
                                   : "offscreen-fallback-policy/";
        SdkInstanceId previous;
        for (bool restart : {false, true}) {
            foundation::DiagnosticBuffer diagnostics(8);
            tests::ControlledSessionRuntime runtime;
            runtime.initialMembers = {2, 3, 4, 5};
            VerifiedSession verified{runtime};
            DesktopRequests sdk(
                [&] { return verified.stop(); },
                std::make_unique<OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr,
                    nullptr, &runtime, &runtime),
                [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
                endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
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
            const PolicyView view{window, english, data};
            const auto photo = [&](const QString& phase) {
                return capture(window, english, phase, folder);
            };
            const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
            const auto entry = [&] {
                return control(window, english ? "Global routing" : "全局路由");
            };
            bool online{};
            const auto home = [&] {
                return !QApplication::activeModalWidget() && routing(window, "nodeList") &&
                       power() && power()->isEnabled() == data.selected.has_value() &&
                       power()->isChecked() == online && entry() && entry()->isEnabled() &&
                       feedback(window).isEmpty();
            };
            QTRY_VERIFY(binding.synchronized() && home());
            const auto instance = session::snapshot(sdk).sdkInstanceId;
            std::optional<RuntimeGeneration> generation;
            const auto consistent = [&] {
                const auto state = session::snapshot(sdk);
                const auto scope = data.fallbackGroupId
                                       ? std::optional{GroupId{*data.fallbackGroupId}}
                                       : std::nullopt;
                return state.sdkInstanceId == instance && state.catalogAvailable &&
                       state.catalogRevision.value == data.versions.catalogRevision &&
                       state.runtimeRevision.value == data.versions.runtimeRevision &&
                       state.pendingRequestIds.empty() &&
                       state.fallbackEnabled == data.fallbackEnabled &&
                       state.fallbackGroupId == scope && !state.interruptedNodeId &&
                       state.routeMode == RouteMode::profile && !state.selectedScene &&
                       (data.selected ? state.selectedNodeId == NodeId{2}
                                      : !state.selectedNodeId) &&
                       state.connectionEnabled == online && state.runtimeGeneration == generation &&
                       state.proxyLeaseState ==
                           (online ? ProxyLeaseState::held : ProxyLeaseState::none) &&
                       (online ? state.activeNodeId == NodeId{2} && runtime.request() == 2
                               : !state.activeNodeId && runtime.idle()) &&
                       !commands.unexpected && !runtime.selectionWrites.load() &&
                       !runtime.reloadPreflights.load() && !runtime.reloadWrites.load() &&
                       reader.readCatalog() == data;
            };
            QVERIFY(previous != instance && data.fallbackEnabled == restart && consistent());
            previous = instance;
            const auto routes = [&] {
                QTest::mouseClick(entry(), Qt::LeftButton);
                QTRY_VERIFY(view.policy(online));
            };
            const auto openGroups = [&] {
                QVERIFY(choose(window, 1, true, "fallbackActions"));
                QTRY_VERIFY(view.groups());
            };
            const auto back = [&](bool fromGroup) {
                window->activateWindow();
                QTRY_VERIFY(QApplication::activeWindow() == window && window->focusWidget());
                QTest::keyClick(window->focusWidget(), Qt::Key_Escape);
                if (fromGroup) {
                    QTRY_VERIFY(view.policy(online) &&
                                routing(window, "fallbackActions")->hasFocus() &&
                                routing(window, "fallbackActions")->currentIndex().row() == 1);
                } else {
                    QTRY_VERIFY(home() && entry()->hasFocus());
                }
            };
            const auto change = [&](std::optional<int> row = {}) {
                const bool enabled = row || !data.fallbackEnabled;
                const auto group = row ? view.group(*row) : 0;
                const auto target = group ? std::optional{GroupId{group}} : std::nullopt;
                const SetFallbackPolicy expected{enabled, target,
                                                 CatalogRevision{data.versions.catalogRevision},
                                                 RuntimeRevision{data.versions.runtimeRevision}};
                const auto count = commands.policies.size();
                QVERIFY(choose(window, row.value_or(0), count % 2 != 0,
                               row ? "groupActions" : "fallbackActions"));
                QTRY_COMPARE(commands.policies.size(), count + 1);
                const auto& command = commands.policies.back();
                QVERIFY(command.sdkInstanceId == instance && command.validPayload() &&
                        std::get<SetFallbackPolicy>(command.payload) == expected);
                const auto id = command.requestId.value;
                QTRY_VERIFY(session::result(sdk, instance, id).validTerminal());
                const auto result = session::result(sdk, instance, id);
                QVERIFY(result.operationKind == OperationKind::setFallbackPolicy &&
                        result.targetFallbackEnabled == enabled &&
                        result.targetFallbackGroupId == target && !result.targetRouteMode &&
                        !result.targetNodeId && result.status == RequestStatus::succeeded);
                ++data.versions.runtimeRevision;
                data.fallbackEnabled = enabled;
                data.fallbackGroupId = group ? std::optional{group} : std::nullopt;
                QTRY_VERIFY(row ? view.groups() : view.policy(online));
                QVERIFY(consistent());
            };
            routes();
            if (QTest::currentTestFailed())
                return;
            if (!restart) {
                QVERIFY(photo("off"));
                change();
                if (QTest::currentTestFailed())
                    return;
                QVERIFY(photo("current"));
                openGroups();
                QVERIFY(view.groups() && photo("groups"));
                change(1);
                QVERIFY(view.groups() && photo("local"));
                // 指定 Studio 和动态当前组此时包含同一批节点，持久化授权不可混淆。
                change(2);
                back(true);
                QVERIFY(view.policy(false) && photo("studio"));
                back(false);
                if (QTest::currentTestFailed())
                    return;
                QTest::mouseClick(power(), Qt::LeftButton);
                online = true;
                QTRY_VERIFY(home());
                generation = session::snapshot(sdk).runtimeGeneration;
                QVERIFY(generation && consistent());
                const auto old = runtime.openRequest();
                const auto lease = runtime.inspectReload({}).binding;
                routes();
                openGroups();
                change(3);
                QVERIFY(view.groups() && photo("live"));
                change(0);
                back(true);
                QVERIFY(view.policy(true) && photo("current-online"));
                change();
                QVERIFY(!data.fallbackEnabled && !data.fallbackGroupId && photo("revoked"));
                change();
                openGroups();
                change(3);
                back(true);
                if (QTest::currentTestFailed())
                    return;
                const auto service = runtime.inspectReload({});
                QVERIFY(service.binding == lease && service.memberIds == runtime.initialMembers &&
                        service.activeNodeId == 2 && service.selectedId == 2 && service.held &&
                        old.request() == 2 && runtime.acquisitions.load() == 1 &&
                        !runtime.restores.load() && commands.policies.size() == 8);
                QVERIFY(photo("authorized"));
                back(false);
                if (QTest::currentTestFailed())
                    return;
                QTest::mouseClick(power(), Qt::LeftButton);
                online = false;
                generation.reset();
                QTRY_VERIFY(home() && consistent());
                QVERIFY(!old.request() && runtime.stops.load() == 1 &&
                        runtime.restores.load() == 1);
            } else {
                QVERIFY(data.fallbackGroupId == 4 && commands.policies.empty() &&
                        photo("reopened"));
                openGroups();
                QVERIFY(view.groups() && photo("persisted"));
                back(true);
                back(false);
                if (QTest::currentTestFailed())
                    return;
                const auto remove = [&](std::uint64_t id) {
                    auto* tree = routing(window, "nodeList");
                    QVERIFY(tree);
                    QModelIndex details;
                    for (int row = 0; row < tree->model()->rowCount(); ++row) {
                        const auto item = tree->model()->index(row, 0);
                        if (item.data(Qt::UserRole).toULongLong() == id)
                            details = item.siblingAtColumn(2);
                    }
                    QVERIFY(details.flags().testFlag(Qt::ItemIsEnabled));
                    tree->setCurrentIndex(details);
                    tree->setFocus();
                    QTest::keyClick(tree, Qt::Key_Return);
                    QTRY_VERIFY(dialog("renameSubscription"));
                    auto* button = dialog("renameSubscription")
                                       ->findChild<QAbstractButton*>("deleteSubscription");
                    QVERIFY(button && button->isEnabled());
                    QTest::mouseClick(button, Qt::LeftButton);
                    QTRY_VERIFY(dialog("deleteSubscriptionConfirmation"));
                    auto* confirm = dialog("deleteSubscriptionConfirmation")
                                        ->findChild<QAbstractButton*>("confirmAction");
                    QVERIFY(confirm && confirm->isEnabled());
                    const auto count = commands.removals.size();
                    const auto policies = commands.policies.size();
                    QTest::mouseClick(confirm, Qt::LeftButton);
                    QTRY_COMPARE(commands.removals.size(), count + 1);
                    const auto request = commands.removals.back().requestId;
                    QTRY_VERIFY(session::result(sdk, instance, request.value).validTerminal());
                    const auto result = session::result(sdk, instance, request.value);
                    QVERIFY(result.status == RequestStatus::succeeded &&
                            result.targetSubscriptionId == SubscriptionId{id});
                    // 与删组同一事务撤权。仅当删去所选时，运行版本才随目录版本推进。
                    ++data.versions.catalogRevision;
                    data.fallbackEnabled = false;
                    data.fallbackGroupId.reset();
                    std::erase_if(data.subscriptions,
                                  [&](const auto& group) { return group.id == id; });
                    std::erase_if(data.nodes, [&](const auto& item) {
                        if (item.subscriptionId != id)
                            return false;
                        data.highestRemovedNodeId = std::max(data.highestRemovedNodeId, item.id);
                        if (data.selected == item.id) {
                            ++data.versions.runtimeRevision;
                            data.selected.reset();
                        }
                        return true;
                    });
                    QTRY_VERIFY(home() && consistent());
                    QCOMPARE(commands.policies.size(), policies);
                };
                remove(4);
                if (QTest::currentTestFailed())
                    return;
                routes();
                QVERIFY(view.policy(false) && photo("removed"));
                change();
                back(false);
                if (QTest::currentTestFailed())
                    return;
                remove(2);
                if (QTest::currentTestFailed())
                    return;
                routes();
                QVERIFY(!data.selected && view.policy(false) && photo("unselected"));
                back(false);
                QVERIFY(!runtime.acquisitions.load() && data.nodes.size() == 1 &&
                        data.nodes.front().favorite && commands.policies.size() == 1);
            }
            qInfo() << "D21.2" << "restart" << restart << "policies" << commands.policies.size()
                    << "reloads" << runtime.reloadWrites.load() << "catalog_revision"
                    << data.versions.catalogRevision << "runtime_revision"
                    << data.versions.runtimeRevision;
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
        }
    }
};

QTEST_MAIN(DesktopFallbackPolicyTests)
#include "desktop-fallback-policy.e2e-tests.moc"
