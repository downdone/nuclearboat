// D16.0 · HOME-07、DATA-03。removalConfirmation 冻结全量确认，并分别拒绝归还和存储。
// 仅使用内存目录和受控租约。在线写入在目录线程暂停，检查断开事实先于删除终态。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"

#include <QDialog>
#include <QScopeGuard>
#include <QSemaphore>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <memory>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::contract;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::action;
using tests::nodeEditor::endpointPreferences;
using tests::routingActions::capture;
using tests::routingActions::control;
using tests::routingActions::feedback;
namespace session = nuclearboat::tests::session;

namespace {
struct Attempts {
    std::atomic_uint writes{};
    std::atomic_bool invalid{}, waiting{}, timedOut{};
    QSemaphore resume;
};

class RefusingStore final : public LocalCatalogStore {
    const LocalCatalog original_;
    const tests::ControlledSessionRuntime& runtime_;
    Attempts& attempts_;

public:
    RefusingStore(const tests::ControlledSessionRuntime& runtime, Attempts& attempts)
        : original_([] {
              LocalCatalog data{{4, 2},
                                {{2, "one.invalid", 8080, "Pacific 01", true},
                                 {3, "two.invalid", 8081, "Pacific 02"}},
                                2};
              data.nodes.back().subscriptionId = 3;
              data.subscriptions.push_back({3, "East", 1700000000, {1}});
              data.profiles.push_back({4, "Work.conf", "MATCH,PROXY\n", 1700000000});
              return data;
          }()),
          runtime_(runtime), attempts_(attempts) {}

    std::optional<LocalCatalog> readCatalog() override { return original_; }
    std::optional<CommitReceipt> inspectCommit(std::string_view) const override { return {}; }
    CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& candidate) override {
        ++attempts_.writes;
        auto cleared = original_;
        cleared.nodes.clear();
        cleared.selected.reset();
        cleared.subscriptions.clear();
        ++cleared.versions.catalogRevision;
        ++cleared.versions.runtimeRevision;
        if (!runtime_.idle() || write.changeId.empty() || write.expected != original_.versions ||
            write.proposed != cleared.versions || candidate != cleared)
            attempts_.invalid = true;
        if (runtime_.acquisitions.load()) {
            attempts_.waiting = true;
            attempts_.timedOut = !attempts_.resume.tryAcquire(1, 8000);
            attempts_.waiting = false;
        }
        return CommitState::NotCommitted;
    }
};

struct ObservedCommands final : DesktopCommands {
    explicit ObservedCommands(DesktopRequests& sdk) : sdk(sdk) {}
    DesktopRequests& sdk;
    std::vector<DesktopCommand> removals;
    unsigned extraStops{};
    void submitCommand(DesktopCommand command,
                       std::function<void(CommandReceipt)> receive) override {
        if (std::holds_alternative<ClearAllNodes>(command.payload))
            removals.push_back(command);
        else if (command.isStop())
            ++extraStops;
        sdk.submitCommand(std::move(command), std::move(receive));
    }
};

QTreeView* actions(QWidget* window) {
    for (auto* tree : window->findChildren<QTreeView*>("dataActions"))
        if (tree->isVisible())
            return tree;
    return nullptr;
}

QDialog* confirmation() {
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    return dialog && dialog->objectName() == "clearNodes" ? dialog : nullptr;
}

bool preserved(const DesktopSnapshot& current, const DesktopSnapshot& initial) {
    return current.sdkInstanceId == initial.sdkInstanceId &&
           current.catalogRevision == initial.catalogRevision &&
           current.runtimeRevision == initial.runtimeRevision &&
           current.selectedNodeId == NodeId{2} && current.preferences == initial.preferences &&
           current.routingProfiles == initial.routingProfiles &&
           current.defaultRoutingProfileId == 1 && current.activeRoutingProfileId == 1 &&
           current.nodeGroups.size() == 2 && current.nodeGroups[0].groupId == GroupId{1} &&
           current.nodeGroups[0].nodes.size() == 1 &&
           current.nodeGroups[0].nodes.front().nodeId == NodeId{2} &&
           current.nodeGroups[0].nodes.front().favorite &&
           current.nodeGroups[1].nodes.size() == 1 &&
           current.nodeGroups[1].nodes.front().nodeId == NodeId{3} &&
           current.nodeGroups[1].subscriptionId == SubscriptionId{3} &&
           current.nodeGroups[1].displayName == "East" &&
           current.nodeGroups[1].updatedAtUtc == 1700000000;
}

bool disconnected(const DesktopSnapshot& state) {
    return !state.connectionEnabled && !state.runtimeGeneration && !state.activeNodeId &&
           state.connectionState == ConnectionState::off &&
           state.proxyLeaseState == ProxyLeaseState::none;
}
} // namespace

class DesktopRemovalConfirmationTests final : public QObject {
    Q_OBJECT

    static void exercise(bool english, bool uncertain) {
        foundation::DiagnosticBuffer diagnostics(8);
        tests::ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        VerifiedSession verified{runtime};
        Attempts attempts;
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::make_unique<RefusingStore>(runtime, attempts)),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
            endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
        ObservedCommands commands(sdk);
        bool released{};
        DesktopBinding binding(
            {commands, sdk, sdk}, diagnostics,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        const auto unblock = qScopeGuard([&] {
            runtime.endpointReferenced = false;
            attempts.resume.release();
        });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        window->activateWindow();
        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-removal-confirmation/"
                                   : "offscreen-removal-confirmation/";
        const QString data = english ? "Data" : "数据";
        const QString home = english ? "Home" : "首页";
        const QString power = english ? "Connect" : "连接";
        const QString title = english ? "Delete all nodes" : "删除所有节点";
        const QString failed = english ? "Could not delete nodes. Try again." : "删除失败，请重试";
        const QString unknown =
            english ? "System proxy restoration unconfirmed." : "系统代理恢复未确认";
        const QString deleting = english ? "Deleting nodes" : "正在删除节点";
        const auto toggle = [&] { return control(window, power); };
        const auto homeReady = [&](bool online) {
            return toggle() && toggle()->isEnabled() && toggle()->isChecked() == online &&
                   control(window, "Pacific 01") && action(window, data);
        };
        QTRY_VERIFY(binding.synchronized() && homeReady(false));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        QVERIFY(preserved(initial, initial) && disconnected(initial) &&
                initial.routingProfiles.size() == 2);
        const auto row = [&] {
            auto* tree = actions(window);
            if (!tree)
                return QModelIndex{};
            auto* model = tree->model();
            const auto found =
                model->match(model->index(0, 0), Qt::DisplayRole, title, 1, Qt::MatchExactly);
            return found.isEmpty() ? QModelIndex{} : found.front();
        };
        const auto available = [&] {
            return !QApplication::activeModalWidget() && row().flags().testFlag(Qt::ItemIsEnabled);
        };
        const auto open = [&](bool online, bool keyboard) {
            QTRY_VERIFY(available());
            auto* tree = actions(window);
            const auto index = row();
            if (keyboard) {
                tree->setCurrentIndex(index);
                tree->setFocus();
                QTest::keyClick(tree, Qt::Key_Return);
            } else {
                const auto cell = tree->visualRect(index);
                QVERIFY(cell.isValid() && tree->indexAt(cell.center()) == index);
                QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, cell.center());
            }
            QTRY_VERIFY(confirmation());
            auto* sheet = confirmation();
            QCOMPARE(sheet->windowTitle(), title);
            const QString question =
                online ? (english ? "Disconnect first, then delete all 2 nodes and all groups?"
                                  : "先断开连接，再删除全部 2 个节点和所有分组？")
                       : (english ? "Delete all 2 nodes and all groups?"
                                  : "删除全部 2 个节点和所有分组？");
            QVERIFY(std::ranges::any_of(sheet->findChildren<QLabel*>(), [&](auto* label) {
                return label->isVisible() && label->text() == question;
            }));
            auto* cancel = sheet->findChild<QAbstractButton*>("cancelAction");
            auto* confirm = sheet->findChild<QAbstractButton*>("confirmAction");
            QVERIFY(cancel && cancel->isEnabled() && confirm && confirm->isEnabled());
            QCOMPARE(cancel->accessibleName(), english ? "Cancel" : "取消");
            QCOMPARE(confirm->accessibleName(),
                     online ? (english ? "Disconnect and delete" : "断开并删除")
                            : (english ? "Delete" : "删除"));
            QTRY_VERIFY(sheet->focusWidget() == cancel);
        };
        const auto submit = [&](const DesktopSnapshot& before) {
            const auto count = commands.removals.size();
            QTest::mouseClick(confirmation()->findChild<QAbstractButton*>("confirmAction"),
                              Qt::LeftButton);
            QTRY_VERIFY(!QApplication::activeModalWidget() &&
                        commands.removals.size() == count + 1);
            const auto& command = commands.removals.back();
            const auto& clear = std::get<ClearAllNodes>(command.payload);
            const NodeRemovalConfirmation expected{{},
                                                   before.catalogRevision,
                                                   before.runtimeRevision,
                                                   before.runtimeGeneration,
                                                   before.selectedNodeId,
                                                   before.activeNodeId};
            QVERIFY(command.validPayload() && command.sdkInstanceId == instance &&
                    clear.catalogRevision == before.catalogRevision &&
                    clear.runtimeRevision == before.runtimeRevision &&
                    clear.confirmation == expected && !commands.extraStops);
        };
        const auto terminal = [&](bool unconfirmed) {
            const auto id = commands.removals.back().requestId;
            QTRY_VERIFY(session::result(sdk, instance, id.value).validTerminal());
            const auto result = session::result(sdk, instance, id.value);
            QVERIFY(result.operationKind == OperationKind::clearAllNodes &&
                    result.status == RequestStatus::failed && result.error &&
                    result.error->requestId == id &&
                    result.error->code ==
                        (unconfirmed ? "RUNTIME.UNCONFIRMED" : "SERVICE.UNAVAILABLE") &&
                    result.error->stage == (unconfirmed ? "stop" : "catalog"));
            const auto current = session::snapshot(sdk);
            QVERIFY(current.pendingRequestIds.empty() && preserved(current, initial) &&
                    !current.catalogVerification);
            QCOMPARE(
                std::ranges::count(current.recentRequestResults, id, &RequestResult::requestId), 1);
            QTRY_VERIFY(feedback(window) == (unconfirmed ? unknown : failed));
            if (unconfirmed) {
                QVERIFY(row().isValid() && !row().flags().testFlag(Qt::ItemIsEnabled));
            } else {
                QTRY_VERIFY(available() && actions(window)->currentIndex() == row());
            }
            QVERIFY(!attempts.invalid.load() && !attempts.timedOut.load());
        };
        if (!uncertain) {
            QTest::mouseClick(action(window, data), Qt::LeftButton);
            open(false, true);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(capture(confirmation(), english, "offline", folder));
            QTest::keyClick(confirmation(), Qt::Key_Escape);
            QTRY_VERIFY(available());
            QVERIFY(commands.removals.empty() && runtime.idle() && !attempts.writes.load() &&
                    preserved(session::snapshot(sdk), initial));
            QVERIFY(capture(window, english, "cancelled", folder));
            open(false, false);
            if (QTest::currentTestFailed())
                return;
            submit(initial);
            if (QTest::currentTestFailed())
                return;
            terminal(false);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(disconnected(session::snapshot(sdk)) && runtime.idle() &&
                    !runtime.stops.load() && !runtime.restores.load() &&
                    attempts.writes.load() == 1);
            QVERIFY(capture(window, english, "offline-failed", folder));

            // 另一调用方启动会话，双版本不动。原离线确认不能获得新代的断开权限。
            open(false, true);
            if (QTest::currentTestFailed())
                return;
            QPointer<QDialog> stale = confirmation();
            QVERIFY(session::submit(sdk, {instance, RequestId{901},
                                          SetConnectionEnabled{true, initial.selectedNodeId,
                                                               initial.catalogRevision,
                                                               initial.runtimeRevision}})
                        .accepted());
            QTRY_VERIFY(session::result(sdk, instance, 901).status == RequestStatus::succeeded);
            QTRY_VERIFY(available());
            if (stale)
                stale->accept();
            const auto old = std::get<ClearAllNodes>(commands.removals.front().payload);
            QVERIFY(!session::submit(sdk, {instance, RequestId{902}, old}).accepted());
            QVERIFY(commands.removals.size() == 1 && attempts.writes.load() == 1 &&
                    runtime.held.load() && !runtime.restores.load() && !runtime.stops.load());
            QVERIFY(capture(window, english, "expired", folder));
        } else {
            QTest::mouseClick(toggle(), Qt::LeftButton);
            QTRY_VERIFY(homeReady(true));
            QTest::mouseClick(action(window, data), Qt::LeftButton);
        }
        const auto live = session::snapshot(sdk);
        QVERIFY(preserved(live, initial) && live.connectionEnabled && live.runtimeGeneration &&
                live.activeNodeId == NodeId{2} && runtime.request() == 2);
        if (!uncertain) {
            open(true, false);
            if (QTest::currentTestFailed())
                return;
            QVERIFY(capture(confirmation(), english, "online", folder));
            QTest::mouseClick(confirmation()->findChild<QAbstractButton*>("cancelAction"),
                              Qt::LeftButton);
            QTRY_VERIFY(available());
            QVERIFY(commands.removals.size() == 1 && attempts.writes.load() == 1 &&
                    runtime.request() == 2 && !runtime.stops.load() && !runtime.restores.load());
            QTest::mouseClick(action(window, home), Qt::LeftButton);
            QTRY_VERIFY(homeReady(true));
            QVERIFY(capture(window, english, "kept", folder));
            QTest::mouseClick(action(window, data), Qt::LeftButton);
        }
        open(true, true);
        if (QTest::currentTestFailed())
            return;
        runtime.reappearAtInspection = uncertain;
        submit(live);
        if (QTest::currentTestFailed())
            return;
        if (uncertain) {
            terminal(true);
            if (QTest::currentTestFailed())
                return;
            const auto fault = session::snapshot(sdk);
            QVERIFY(fault.connectionState == ConnectionState::fault &&
                    fault.proxyLeaseState == ProxyLeaseState::unknown &&
                    fault.runtimeGeneration == live.runtimeGeneration);
            QVERIFY(!attempts.writes.load() && runtime.endpointReferenced.load() &&
                    !runtime.permitDeliveries.load() && !runtime.stops.load() &&
                    runtime.liveServices.load() == 1 && runtime.liveGuards.load() == 1);
            QCOMPARE(runtime.returnChecks.load(), 1u);
            QVERIFY(capture(window, english, "unconfirmed", folder));
            // 只解除受控端口的外部引用，随后关窗只核实归还，不重放删除。
            runtime.endpointReferenced = false;
        } else {
            QTRY_VERIFY(attempts.waiting.load() && feedback(window) == deleting);
            const auto releasedState = session::snapshot(sdk);
            const auto id = commands.removals.back().requestId;
            const auto pending = session::result(sdk, instance, id.value);
            QVERIFY(preserved(releasedState, initial) && disconnected(releasedState) &&
                    releasedState.eventSequence > live.eventSequence && runtime.idle() &&
                    pending.validPending() && !pending.cancellable &&
                    pending.operationKind == OperationKind::clearAllNodes);
            QCOMPARE(attempts.writes.load(), 2u);
            QCOMPARE(runtime.permitDeliveries.load(), 1u);
            QVERIFY(capture(window, english, "released", folder));
            attempts.resume.release();
            terminal(false);
            if (QTest::currentTestFailed())
                return;
            const auto after = session::snapshot(sdk);
            QVERIFY(disconnected(after) && after.eventSequence > releasedState.eventSequence &&
                    runtime.idle());
            QVERIFY(capture(window, english, "failed", folder));
            QTest::mouseClick(action(window, home), Qt::LeftButton);
            QTRY_VERIFY(homeReady(false));
            QVERIFY(capture(window, english, "disconnected", folder));
        }
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
        QCOMPARE(runtime.acquisitions.load(), 1u);
        QCOMPARE(runtime.stops.load(), 1u);
        QCOMPARE(runtime.restores.load(), uncertain ? 2u : 1u);
        QCOMPARE(runtime.permitDeliveries.load(), 1u);
        QCOMPARE(attempts.writes.load(), uncertain ? 0u : 2u);
        QCOMPARE(commands.removals.size(), uncertain ? 1u : 2u);
        QVERIFY(!commands.extraStops);
        qInfo() << "D16.0" << "return_unconfirmed" << uncertain << "removals"
                << commands.removals.size() << "storage_attempts" << attempts.writes.load()
                << "restores" << runtime.restores.load() << "stops" << runtime.stops.load()
                << "acquisitions" << runtime.acquisitions.load();
    }

private slots:
    void removalConfirmation_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void removalConfirmation() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        exercise(english, false);
        if (!QTest::currentTestFailed())
            exercise(english, true);
    }
};

QTEST_MAIN(DesktopRemovalConfirmationTests)
#include "desktop-removal-confirmation.e2e-tests.moc"
