// D16.2 · HOME-07、E2E-17。deleteSubscription 通过订阅详情限定删除对象。
// 临时 SQLite 和 DPAPI 保留未涉及的成员、来源和配置。刷新与连接均为受控端口。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "sqlite-catalog-store.hpp"

#include <QDialog>
#include <QScopeGuard>
#include <QSemaphore>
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
using tests::nodeEditor::endpointPreferences;
using tests::routingActions::capture;
using tests::routingActions::control;
using tests::routingActions::feedback;
namespace session = nuclearboat::tests::session;

namespace {
constexpr auto studioUrl = "https://studio.invalid/list";

struct Feed final : RemoteSourceReader {
    std::atomic_uint calls{};
    std::atomic_bool waiting{}, timedOut{};
    QSemaphore resume;
    RemoteReadResult readRemote(const RemoteSource& source, std::stop_token stop) override {
        if (++calls != 1 || source.url != studioUrl || stop.stop_requested())
            return RemoteReadFailure::InvalidInput;
        waiting = true;
        timedOut = !resume.tryAcquire(1, 8000);
        waiting = false;
        return RemoteReadFailure::Unavailable;
    }
};

struct Commands final : DesktopCommands {
    explicit Commands(DesktopRequests& sdk) : sdk(sdk) {}
    DesktopRequests& sdk;
    std::vector<DesktopCommand> deletions;
    std::vector<RequestId> refreshes;
    unsigned unexpected{};
    void submitCommand(DesktopCommand command,
                       std::function<void(CommandReceipt)> receive) override {
        if (std::holds_alternative<DeleteNodeSubscription>(command.payload))
            deletions.push_back(command);
        else if (std::holds_alternative<RefreshNodeSubscription>(command.payload))
            refreshes.push_back(command.requestId);
        else if (command.isStop() || std::holds_alternative<ClearAllNodes>(command.payload) ||
                 std::holds_alternative<SelectNode>(command.payload))
            ++unexpected;
        sdk.submitCommand(std::move(command), std::move(receive));
    }
};

QTreeView* list(QWidget* window) {
    for (auto* tree : window->findChildren<QTreeView*>("nodeList"))
        if (tree->isVisible())
            return tree;
    return nullptr;
}

QModelIndex cell(QWidget* window, std::uint64_t groupId, int column) {
    if (auto* tree = list(window))
        for (int i = 0; i < tree->model()->rowCount(); ++i) {
            const auto index = tree->model()->index(i, 0);
            if (index.data(Qt::UserRole).toULongLong() == groupId)
                return index.siblingAtColumn(column);
        }
    return {};
}

bool trigger(QWidget* window, std::uint64_t id, int column, bool keyboard) {
    const auto index = cell(window, id, column);
    auto* tree = list(window);
    if (!tree || !index.isValid() || !index.flags().testFlag(Qt::ItemIsEnabled))
        return false;
    if (keyboard) {
        tree->setCurrentIndex(index);
        tree->setFocus();
        QTest::keyClick(tree, Qt::Key_Return);
    } else {
        const auto box = tree->visualRect(index);
        if (!box.isValid() || tree->indexAt(box.center()) != index)
            return false;
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, box.center());
    }
    return true;
}

QDialog* dialog(const QString& name) {
    auto* sheet = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    return sheet && sheet->objectName() == name ? sheet : nullptr;
}

bool shows(QWidget* window, const LocalCatalog& data) {
    if (QApplication::activeModalWidget() || !list(window) || !feedback(window).isEmpty())
        return false;
    auto* model = list(window)->model();
    if (model->rowCount() != int(data.subscriptions.size()) + 1 ||
        cell(window, 1, 2).flags().testFlag(Qt::ItemIsEnabled))
        return false;
    for (int i = 0; i < model->rowCount(); ++i) {
        const auto group = model->index(i, 0);
        const auto id = i == 0 ? 0 : data.subscriptions[i - 1].id;
        if (group.data(Qt::UserRole).toULongLong() != (id ? id : 1) ||
            (id &&
             group.data().toString() != QString::fromStdString(data.subscriptions[i - 1].name)))
            return false;
        int row{};
        for (const auto& node : data.nodes) {
            if (node.subscriptionId != id)
                continue;
            const auto item = model->index(row++, 0, group);
            if (item.data(Qt::UserRole).toULongLong() != node.id ||
                item.data().toString() != QString::fromStdString(node.name) ||
                item.data(Qt::UserRole + 2).toBool() != node.favorite ||
                item.data(Qt::CheckStateRole).toInt() !=
                    (data.selected == node.id ? Qt::Checked : Qt::Unchecked))
                return false;
        }
        if (row != model->rowCount(group))
            return false;
    }
    return true;
}

DeleteNodeSubscription removal(const DesktopSnapshot& state, SubscriptionId group) {
    return {group,
            state.catalogRevision,
            state.runtimeRevision,
            {group, state.catalogRevision, state.runtimeRevision, state.runtimeGeneration,
             state.selectedNodeId, state.activeNodeId}};
}
} // namespace

class DesktopDeleteSubscriptionTests final : public QObject {
    Q_OBJECT

private slots:
    void deleteSubscription_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void deleteSubscription() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("deletion.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        const auto pacific =
            reader.protectSubscriptionSource(2, "https://pacific.invalid/feed", "", "", 500);
        const auto studio = reader.protectSubscriptionSource(3, studioUrl, "", "", 500);
        const auto river =
            reader.protectSubscriptionSource(5, "https://river.invalid/list", "", "", 500);
        QVERIFY(pacific && studio && river);
        LocalCatalog data{
            {2, 2},
            {{2, "one.invalid", 8080, "Edge One", true}, {3, "two.invalid", 8081, "Edge Two"}},
            2};
        data.nodes[0].subscriptionId = data.nodes[1].subscriptionId = 2;
        data.subscriptions.push_back({2, "Pacific", 1700000000, *pacific});
        QCOMPARE(reader.saveCatalog({"first", {1, 1}, data.versions}, data),
                 CommitState::Committed);
        data.nodes.push_back({4, "studio.invalid", 8443, "Studio 01"});
        data.nodes.back().subscriptionId = 3;
        data.subscriptions.push_back({3, "Studio", 1700100000, *studio});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"studio", {2, 2}, data.versions}, data),
                 CommitState::Committed);
        data.nodes.push_back({5, "local.invalid", 8082, "Local 01", true});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"local", {3, 2}, data.versions}, data),
                 CommitState::Committed);
        data.nodes.push_back({6, "river.invalid", 8083, "River 01", true});
        data.nodes.back().subscriptionId = 5;
        const auto login = reader.protectAuthentication(data.nodes.back(), "test", "fixture");
        QVERIFY(login);
        data.nodes.back().authentication = *login;
        data.subscriptions.push_back({5, "River", 1700200000, *river});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"river", {4, 2}, data.versions}, data),
                 CommitState::Committed);
        data.profiles.push_back({6, "Work.conf", "MATCH,PROXY\n", 1700300000});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"profile", {5, 2}, data.versions}, data),
                 CommitState::Committed);
        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-delete-subscription/"
                                   : "offscreen-delete-subscription/";
        const QString title = english ? "Delete subscription" : "删除订阅";
        const QString deleting = english ? "Deleting subscription" : "正在删除订阅";
        const QString failed = english ? "Update failed" : "更新失败";
        const QString updating = english ? "Updating" : "更新中";
        SdkInstanceId previous;
        for (bool restart : {false, true}) {
            foundation::DiagnosticBuffer diagnostics(8);
            tests::ControlledSessionRuntime runtime;
            for (const auto& node : data.nodes)
                runtime.initialMembers.push_back(node.id);
            VerifiedSession verified{runtime};
            auto feed = std::make_shared<Feed>();
            DesktopRequests sdk(
                [&] { return verified.stop(); },
                std::make_unique<OfflineCatalog>(
                    std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr,
                    feed, &runtime, &runtime),
                [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
                endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
            Commands commands(sdk);
            bool released{};
            DesktopBinding binding(
                {commands, sdk, sdk}, diagnostics,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            const auto unblock = qScopeGuard([&] {
                feed->resume.release();
                runtime.resumeReload();
            });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            window->activateWindow();
            const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
            const auto ready = [&](bool online) {
                return power() && power()->isChecked() == online &&
                       power()->isEnabled() == data.selected.has_value() && shows(window, data);
            };
            QTRY_VERIFY(binding.synchronized() && ready(false));
            const auto initial = session::snapshot(sdk);
            const auto instance = initial.sdkInstanceId;
            QVERIFY(instance != previous && reader.readCatalog() == data && runtime.idle());
            previous = instance;
            const auto consistent = [&](bool online) {
                const auto state = session::snapshot(sdk);
                if (state.catalogRevision.value != data.versions.catalogRevision ||
                    state.runtimeRevision.value != data.versions.runtimeRevision ||
                    state.sdkInstanceId != instance || state.connectionEnabled != online ||
                    state.runtimeGeneration.has_value() != online ||
                    state.proxyLeaseState !=
                        (online ? ProxyLeaseState::held : ProxyLeaseState::none) ||
                    (online ? state.activeNodeId != NodeId{2} : state.activeNodeId.has_value()) ||
                    (data.selected ? state.selectedNodeId != NodeId{2}
                                   : state.selectedNodeId.has_value()) ||
                    !state.pendingRequestIds.empty() ||
                    state.nodeGroups.size() != data.subscriptions.size() + 1 ||
                    state.routingProfiles != initial.routingProfiles ||
                    state.preferences != initial.preferences ||
                    state.defaultRoutingProfileId != 1 || state.activeRoutingProfileId != 1 ||
                    state.nodeGroups.front().groupId != GroupId{1})
                    return false;
                for (std::size_t i = 0; i < data.subscriptions.size(); ++i) {
                    const auto& saved = data.subscriptions[i];
                    const auto& group = state.nodeGroups[i + 1];
                    if (group.subscriptionId != SubscriptionId{saved.id} ||
                        group.updatedAtUtc != saved.updatedAtUtc || group.displayName != saved.name)
                        return false;
                }
                return reader.readCatalog() == data;
            };
            const auto open = [&](std::uint64_t id, bool keyboard, bool disconnect,
                                  const QString& phase) {
                const auto group = cell(window, id, 0);
                QVERIFY(group.isValid());
                const auto name = group.data().toString();
                const int count = group.model()->rowCount(group);
                QVERIFY(count > 0);
                QTRY_VERIFY(cell(window, id, 2).flags().testFlag(Qt::ItemIsEnabled));
                QVERIFY(trigger(window, id, 2, keyboard));
                const QString kind = restart ? "renameSubscription" : "subscriptionDetails";
                QTRY_VERIFY(dialog(kind));
                auto* details = dialog(kind);
                auto* remove = details->findChild<QAbstractButton*>("deleteSubscription");
                QVERIFY(remove && remove->isVisible() && remove->isEnabled() &&
                        remove->accessibleName() == title);
                if (phase == "unrelated")
                    QVERIFY(capture(details, english, "details", folder));
                QTest::mouseClick(remove, Qt::LeftButton);
                QTRY_VERIFY(dialog("deleteSubscriptionConfirmation"));
                auto* confirm = dialog("deleteSubscriptionConfirmation");
                const QString question =
                    english
                        ? (disconnect ? QStringLiteral("Disconnect first, then delete subscription "
                                                       "“%1” and its %2 nodes?")
                                      : QStringLiteral("Delete subscription “%1” and its %2 node?"))
                              .arg(name)
                              .arg(count)
                        : (disconnect
                               ? QStringLiteral("先断开连接，再删除订阅“%1”及其中的 %2 个节点？")
                               : QStringLiteral("删除订阅“%1”及其中的 %2 个节点？"))
                              .arg(name)
                              .arg(count);
                QVERIFY(std::ranges::any_of(confirm->findChildren<QLabel*>(), [&](auto* label) {
                    return label->isVisible() && label->text() == question;
                }));
                auto* accept = confirm->findChild<QAbstractButton*>("confirmAction");
                auto* cancel = confirm->findChild<QAbstractButton*>("cancelAction");
                QVERIFY(accept && accept->isEnabled() && cancel && cancel->isEnabled());
                QCOMPARE(accept->accessibleName(),
                         disconnect ? (english ? "Disconnect and delete" : "断开并删除")
                                    : (english ? "Delete" : "删除"));
                QCOMPARE(cancel->accessibleName(), english ? "Cancel" : "取消");
                QTRY_COMPARE(confirm->focusWidget(), cancel);
                if (!phase.isEmpty())
                    QVERIFY(capture(confirm, english, phase, folder));
            };
            const auto submit = [&](SubscriptionId id) {
                const auto before = session::snapshot(sdk);
                const auto count = commands.deletions.size();
                auto* sheet = dialog("deleteSubscriptionConfirmation");
                QVERIFY(sheet);
                QTest::mouseClick(sheet->findChild<QAbstractButton*>("confirmAction"),
                                  Qt::LeftButton);
                QTRY_COMPARE(commands.deletions.size(), count + 1);
                const auto& request = commands.deletions.back();
                QVERIFY(request.sdkInstanceId == instance && request.validPayload() &&
                        std::get<DeleteNodeSubscription>(request.payload) == removal(before, id));
            };
            const auto committed = [&](std::uint64_t id, bool selected, bool online) {
                const auto request = commands.deletions.back().requestId;
                QTRY_VERIFY(session::result(sdk, instance, request.value).validTerminal());
                const auto result = session::result(sdk, instance, request.value);
                QVERIFY(result.status == RequestStatus::succeeded &&
                        result.operationKind == OperationKind::deleteNodeSubscription &&
                        result.targetSubscriptionId == SubscriptionId{id} && !result.targetNodeId);
                // 删除编号的水位独立于剩余成员。连续删除低编号组不得倒退。
                for (const auto& node : data.nodes)
                    if (node.subscriptionId == id)
                        data.highestRemovedNodeId = std::max(data.highestRemovedNodeId, node.id);
                std::erase_if(data.nodes,
                              [&](const auto& node) { return node.subscriptionId == id; });
                std::erase_if(data.subscriptions,
                              [&](const auto& group) { return group.id == id; });
                ++data.versions.catalogRevision;
                if (selected) {
                    data.selected.reset();
                    ++data.versions.runtimeRevision;
                }
                QTRY_VERIFY(ready(online));
                QVERIFY(consistent(online) && !cell(window, id, 0).isValid());
                QVERIFY(!commands.unexpected);
            };
            if (restart) {
                QVERIFY(!data.selected && consistent(false) && data.subscriptions.size() == 1 &&
                        data.nodes.size() == 2 && runtime.idle());
                QVERIFY(capture(window, english, "reopened", folder));
                open(5, true, false, "offline");
                if (QTest::currentTestFailed())
                    return;
                submit(SubscriptionId{5});
                if (QTest::currentTestFailed())
                    return;
                committed(5, false, false);
                if (QTest::currentTestFailed())
                    return;
                QVERIFY(!runtime.acquisitions.load() && !runtime.restores.load() &&
                        !runtime.reloadWrites.load() && !feed->calls.load() && runtime.idle() &&
                        data.nodes.size() == 1 && data.nodes.front().favorite);
                QVERIFY(capture(window, english, "remaining", folder));
            } else {
                QTest::mouseClick(power(), Qt::LeftButton);
                QTRY_VERIFY(ready(true));
                const auto live = session::snapshot(sdk);
                QVERIFY(consistent(true) && live.onlineProfileActivationAvailable &&
                        live.subscriptionRefreshAvailable && live.runtimeGeneration);
                const auto old = runtime.openRequest();
                const auto lease = runtime.inspectReload({}).binding;
                const auto unchanged = [&] {
                    return runtime.held.load() && runtime.acquisitions.load() == 1 &&
                           runtime.generation.load() == live.runtimeGeneration->value &&
                           runtime.controlPort.load() == lease.controlPort &&
                           runtime.httpPort.load() == lease.httpPort && !runtime.restores.load() &&
                           !runtime.stops.load() && runtime.request() == 2 && old.request() == 2;
                };
                QVERIFY(unchanged() && capture(window, english, "initial", folder));
                // 刷新持有同组的工作时，另一客户端即使持有当前确认也不能越过忙状态。
                QVERIFY(trigger(window, 3, 1, false));
                QTRY_VERIFY(
                    feed->waiting.load() &&
                    cell(window, 3, 0).data(Qt::UserRole + 1).toString().endsWith(updating));
                QCOMPARE(commands.refreshes.size(), 1u);
                const auto conflict = session::submit(
                    sdk, {instance, RequestId{908}, removal(live, SubscriptionId{3})});
                QVERIFY(!conflict.accepted() && conflict.error &&
                        conflict.error->code == "REQUEST.BUSY");
                QVERIFY(unchanged() && reader.readCatalog() == data &&
                        !runtime.reloadWrites.load());
                QVERIFY(capture(window, english, "conflict", folder));
                feed->resume.release();
                QTRY_VERIFY(ready(true) &&
                            cell(window, 3, 0).data(Qt::UserRole + 1).toString().endsWith(failed));
                QCOMPARE(session::result(sdk, instance, commands.refreshes.front().value).status,
                         RequestStatus::failed);
                QVERIFY(consistent(true) && unchanged());

                open(2, false, true, {});
                if (QTest::currentTestFailed())
                    return;
                QTest::keyClick(dialog("deleteSubscriptionConfirmation"), Qt::Key_Escape);
                QTRY_VERIFY(ready(true));
                QVERIFY(commands.deletions.empty() && consistent(true) && unchanged() &&
                        !runtime.reloadWrites.load());
                QVERIFY(capture(window, english, "cancelled", folder));
                open(3, true, false, "unrelated");
                if (QTest::currentTestFailed())
                    return;
                runtime.pauseReloadReadback = true;
                submit(SubscriptionId{3});
                if (QTest::currentTestFailed())
                    return;
                QTRY_VERIFY(runtime.reloadWaiting.load() && feedback(window) == deleting);
                const auto pending =
                    session::result(sdk, instance, commands.deletions.back().requestId.value);
                QVERIFY(
                    pending.validPending() && pending.targetSubscriptionId == SubscriptionId{3} &&
                    session::snapshot(sdk).catalogRevision == live.catalogRevision && unchanged() &&
                    reader.readCatalog() == data && cell(window, 3, 0).isValid());
                QVERIFY(capture(window, english, "reloading", folder));
                runtime.resumeReload();
                committed(3, false, true);
                if (QTest::currentTestFailed())
                    return;
                const std::vector<std::uint64_t> survivors{2, 3, 5, 6};
                const auto applied = runtime.inspectReload({});
                QVERIFY(applied.binding == lease && applied.memberIds == survivors &&
                        applied.selectedId == 2 && applied.activeNodeId == 2 &&
                        applied.catalogRevision == data.versions.catalogRevision &&
                        applied.runtimeRevision == live.runtimeRevision.value && unchanged());
                QCOMPARE(runtime.reloadWrites.load(), 1u);
                QVERIFY(capture(window, english, "retained", folder));
                open(2, false, true, "selected");
                if (QTest::currentTestFailed())
                    return;
                submit(SubscriptionId{2});
                if (QTest::currentTestFailed())
                    return;
                committed(2, true, false);
                if (QTest::currentTestFailed())
                    return;
                QVERIFY(!runtime.request() && !old.request() && runtime.idle() &&
                        control(window, english ? "No node selected" : "未选择节点"));
                QCOMPARE(runtime.stops.load(), 1u);
                QCOMPARE(runtime.restores.load(), 1u);
                QCOMPARE(runtime.permitDeliveries.load(), 1u);
                QCOMPARE(runtime.reloadWrites.load(), 1u);
                QCOMPARE(commands.deletions.size(), 2u);
                QVERIFY(!feed->timedOut.load() && feed->calls.load() == 1);
                QVERIFY(capture(window, english, "disconnected", folder));
            }
            qInfo() << "D16.2" << "restart" << restart << "deletions" << commands.deletions.size()
                    << "catalog_revision" << data.versions.catalogRevision << "runtime_revision"
                    << data.versions.runtimeRevision << "reloads" << runtime.reloadWrites.load()
                    << "stops" << runtime.stops.load();
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
        }
    }
};

QTEST_MAIN(DesktopDeleteSubscriptionTests)
#include "desktop-delete-subscription.e2e-tests.moc"
