// D21.1 · HOME-10、E2E-06。interruptionRetry 验证原连接行重试与另选的不同后果。
// 只用临时 SQLite，平台和出口由受控端口报告。无真实联网、进程或租约写入。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "sqlite-catalog-store.hpp"

#include <QDialog>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::contract;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
using tests::routingActions::capture;
using tests::routingActions::control;
using tests::routingActions::feedback;
namespace session = nuclearboat::tests::session;

namespace {
struct Platform final : NetworkStatusMonitor {
    std::atomic<NetworkState> network{NetworkState::Unknown};
    mutable std::atomic_uint reads{};
    mutable std::atomic<std::promise<void>*> completed{};

    std::optional<NetworkSample> latest() const noexcept override {
        // 无中断不发布新事件。等工作者投递完本轮裁定再查快照，避免下一份报告被合并。
        if (auto* signal = completed.exchange(nullptr))
            signal->set_value_at_thread_exit();
        return NetworkSample{network.load(), ++reads};
    }
};

struct Commands final : DesktopCommands {
    explicit Commands(DesktopCommands& sink) : sink(sink) {}
    DesktopCommands& sink;
    std::vector<DesktopCommand> sent;
    void submitCommand(DesktopCommand command,
                       std::function<void(CommandReceipt)> receive) override {
        sent.push_back(command);
        sink.submitCommand(std::move(command), std::move(receive));
    }
};

QDialog* options() {
    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
    return dialog && dialog->objectName() == "interruptedConnection" ? dialog : nullptr;
}
} // namespace

class DesktopInterruptionRetryTests final : public QObject {
    Q_OBJECT

private slots:
    void interruptionRetry_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void interruptionRetry() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("retry.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        const NodeId first{2}, other{3};
        LocalCatalog data{{2, 2}, {{2, "first.invalid", 8080, "Edge 01", true}}, 2};
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        ++data.versions.catalogRevision;
        data.nodes.push_back({3, "other.invalid", 8081, "Edge 02"});
        QCOMPARE(reader.saveCatalog({"other", {2, 2}, data.versions}, data),
                 CommitState::Committed);
        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-interruption-retry/"
                                   : "offscreen-interruption-retry/";
        const QString interrupted =
            english ? "Connection interrupted · Edge 01" : "连接已中断 · Edge 01";
        const QString unconfirmed =
            english ? "System proxy restoration unconfirmed." : "系统代理恢复未确认";

        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        VerifiedSession verified{runtime};
        auto platform = std::make_shared<Platform>();
        std::promise<void> unknownDone, timeoutDone;
        std::atomic_uint probes{}, inspections{};
        std::atomic_bool invalid{};
        ActiveExitCheck checks;
        checks.monitor = platform;
        checks.inspect = [&] {
            ++inspections;
            return ActiveExitFacts{runtime.generation.load(), runtime.activeNode.load(),
                                   runtime.liveServices.load() == 1, runtime.held.load()};
        };
        checks.probe.execute = [&](const ProbeTask& task, std::stop_token stop) {
            const auto& id = task.identity;
            if (stop.stop_requested() || id.purpose != ProbePurpose::ActiveExit ||
                id.method != ProbeMethod::Http || id.generation != runtime.generation.load() ||
                id.catalogRevision != 3 || task.target.nodeId != runtime.activeNode.load() ||
                !runtime.held.load() || task.deadline <= std::chrono::steady_clock::now())
                invalid = true;
            const auto call = ++probes;
            if (call == 1)
                return LatencyResult{id, LatencyStatus::Timeout, {}};
            if (call == 2)
                return LatencyResult{id, LatencyStatus::Success, 42};
            return LatencyResult{id, LatencyStatus::Failed, {}};
        };
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr,
                nullptr, &runtime, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
            endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker, {}, {},
            std::move(checks));
        Commands commands(sdk);
        bool released{};
        DesktopBinding binding(
            {commands, sdk, sdk}, log,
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
        const auto home = [&](bool online, bool retry = false) {
            const bool original = data.selected == first.value;
            const auto* target = control(window, retry      ? interrupted
                                                 : original ? "Edge 01"
                                                            : "Edge 02");
            return !QApplication::activeModalWidget() && feedback(window).isEmpty() && power() &&
                   power()->objectName() == "connectionSwitch" && power()->isEnabled() &&
                   power()->isChecked() == online && target &&
                   target->objectName() == "connectionTarget" &&
                   target->isEnabled() == (online || retry) &&
                   node(window, 0).data(Qt::CheckStateRole).toInt() ==
                       (original ? Qt::Checked : Qt::Unchecked) &&
                   node(window, 1).data(Qt::CheckStateRole).toInt() ==
                       (original ? Qt::Unchecked : Qt::Checked);
        };
        QTRY_VERIFY(binding.synchronized() && home(false));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        const auto consistent = [&](const DesktopSnapshot& state) {
            return state.sdkInstanceId == instance && state.pendingRequestIds.empty() &&
                   state.catalogRevision.value == data.versions.catalogRevision &&
                   state.runtimeRevision.value == data.versions.runtimeRevision &&
                   state.selectedNodeId == NodeId{*data.selected} && state.catalogAvailable &&
                   state.routeMode == RouteMode::profile && !state.selectedScene &&
                   !runtime.selectionWrites.load() && !runtime.reloadWrites.load() &&
                   !invalid.load() && reader.readCatalog() == data;
        };
        QVERIFY(consistent(initial) && !initial.interruptedNodeId && runtime.idle() &&
                commands.sent.empty());
        RuntimeGeneration generation{};
        const auto online = [&] {
            const auto state = session::snapshot(sdk);
            return consistent(state) && !state.interruptedNodeId && state.connectionEnabled &&
                   state.connectionState == ConnectionState::on &&
                   state.runtimeGeneration == generation &&
                   state.proxyLeaseState == ProxyLeaseState::held &&
                   state.activeNodeId == state.selectedNodeId &&
                   runtime.generation.load() == generation.value && runtime.held.load() &&
                   runtime.request() == *data.selected;
        };
        const auto started = [&](unsigned count, unsigned attempts) {
            QTRY_VERIFY(home(true));
            QCOMPARE(commands.sent.size(), count);
            const auto& command = commands.sent.back();
            const SetConnectionEnabled expected{true, NodeId{*data.selected},
                                                initial.catalogRevision,
                                                RuntimeRevision{data.versions.runtimeRevision}};
            QVERIFY(command.sdkInstanceId == instance && command.validPayload() &&
                    std::get_if<SetConnectionEnabled>(&command.payload) &&
                    std::get<SetConnectionEnabled>(command.payload) == expected);
            const auto result = session::result(sdk, instance, command.requestId.value);
            QVERIFY(result.validTerminal() && result.status == RequestStatus::succeeded &&
                    result.targetNodeId == expected.nodeId);
            const auto state = session::snapshot(sdk);
            QVERIFY(state.runtimeGeneration && *state.runtimeGeneration > generation);
            generation = *state.runtimeGeneration;
            QVERIFY(online());
            QCOMPARE(runtime.acquisitions.load(), attempts);
            QCOMPARE(runtime.stops.load(), attempts - 1);
        };
        QTest::mouseClick(power(), Qt::LeftButton);
        started(1, 1);
        if (QTest::currentTestFailed())
            return;
        const auto original = runtime.openRequest();
        const auto live = session::snapshot(sdk);
        QVERIFY(!probes.load() && !platform->reads.load() && photo("online"));
        const auto unchanged = [&](std::promise<void>& done, unsigned count) {
            auto ready = done.get_future();
            platform->completed = &done;
            sdk.reportExitConcern(generation, first);
            QTRY_VERIFY(ready.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
            const auto state = session::snapshot(sdk);
            QVERIFY(state.eventSequence == live.eventSequence && home(true) && online() &&
                    original.request() == first.value && !runtime.restores.load() &&
                    commands.sent.size() == 1);
            QCOMPARE(probes.load(), count);
        };
        unchanged(unknownDone, 0);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(photo("unknown"));
        platform->network = NetworkState::Online;
        unchanged(timeoutDone, 2);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(photo("timeout"));

        const auto interrupt = [&](unsigned round) {
            sdk.reportExitConcern(generation, first);
            QTRY_VERIFY(home(false, true));
            const auto state = session::snapshot(sdk);
            QVERIFY(consistent(state) && !state.connectionEnabled && !state.activeNodeId &&
                    state.interruptedNodeId == first &&
                    state.connectionState == ConnectionState::off && !state.runtimeGeneration &&
                    !state.connectedAtUnixMs && state.proxyLeaseState == ProxyLeaseState::none &&
                    runtime.idle() && !original.request() && !runtime.request());
            QCOMPARE(runtime.restores.load(), round);
            QCOMPARE(runtime.permitDeliveries.load(), round);
            QCOMPARE(runtime.stops.load(), round);
            QCOMPARE(runtime.guardChecks.load(), round);
            QCOMPARE(commands.sent.size(), round);
            QCOMPARE(probes.load(), 2 + 2 * round);
        };
        const auto open = [&] {
            QTest::mouseClick(control(window, interrupted), Qt::LeftButton);
            QTRY_VERIFY(options());
            auto* dialog = options();
            auto* title = dialog->findChild<QLabel*>("interruptedNode");
            auto* retry = dialog->findChild<QAbstractButton*>("confirmAction");
            auto* cancel = dialog->findChild<QAbstractButton*>("cancelAction");
            auto* choices = dialog->findChild<QTreeView*>("interruptionChoices");
            QVERIFY(title && title->text() == interrupted && retry && retry->isEnabled() &&
                    retry->accessibleName() == (english ? "Retry original node" : "重试原节点") &&
                    cancel && cancel->isEnabled() && choices && choices->isVisible());
            QCOMPARE(choices->accessibleName(), english ? "Choose another node" : "选择其他节点");
            QCOMPARE(choices->model()->rowCount(), 1);
            const auto choice = choices->model()->index(0, 0);
            QVERIFY(choice.data().toString() == "Edge 02" &&
                    choice.flags().testFlag(Qt::ItemIsEnabled));
            QTRY_COMPARE(dialog->focusWidget(), cancel);
        };
        interrupt(1);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(photo("interrupted"));
        open();
        if (QTest::currentTestFailed())
            return;
        QVERIFY(capture(options(), english, "options", folder));
        QTest::keyClick(options(), Qt::Key_Escape);
        QTRY_VERIFY(home(false, true));
        QVERIFY(commands.sent.size() == 1 && runtime.idle() &&
                session::snapshot(sdk).interruptedNodeId == first);
        open();
        if (QTest::currentTestFailed())
            return;
        const auto previous = generation;
        QTest::mouseClick(options()->findChild<QAbstractButton*>("confirmAction"), Qt::LeftButton);
        started(2, 2);
        if (QTest::currentTestFailed())
            return;
        // 旧代报告与错误节点均不得发起核验，也不能把上一条连接复活。
        const auto reads = platform->reads.load();
        sdk.reportExitConcern(previous, first);
        QVERIFY(online());
        sdk.reportExitConcern(generation, other);
        QVERIFY(online() && !original.request() && reads == platform->reads.load() &&
                probes.load() == 4 && photo("retried"));
        interrupt(2);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(photo("again"));
        open();
        if (QTest::currentTestFailed())
            return;
        auto* choices = options()->findChild<QTreeView*>("interruptionChoices");
        choices->setFocus();
        QTRY_VERIFY(choices->hasFocus());
        QVERIFY(capture(options(), english, "choice", folder));
        QTest::keyClick(choices, Qt::Key_Return);
        QTRY_COMPARE(commands.sent.size(), 3u);
        const auto& selection = commands.sent.back();
        const SelectNode expected{other, initial.catalogRevision, initial.runtimeRevision};
        QVERIFY(selection.validPayload() && std::get_if<SelectNode>(&selection.payload) &&
                std::get<SelectNode>(selection.payload) == expected);
        data.selected = other.value;
        ++data.versions.runtimeRevision;
        QTRY_VERIFY(home(false));
        const auto selected = session::snapshot(sdk);
        QVERIFY(consistent(selected) && !selected.interruptedNodeId && !selected.activeNodeId &&
                !selected.runtimeGeneration && selected.connectionState == ConnectionState::off &&
                selected.proxyLeaseState == ProxyLeaseState::none && runtime.idle());
        QCOMPARE(session::result(sdk, instance, selection.requestId.value).status,
                 RequestStatus::succeeded);
        QCOMPARE(runtime.acquisitions.load(), 2u);
        QVERIFY(photo("selected"));
        QTest::mouseClick(power(), Qt::LeftButton);
        started(4, 3);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(photo("connected-other"));

        // 许可移交前再现外部引用。未确认归还时不显示原节点重试，也不能再次接管。
        runtime.reappearAtInspection = true;
        sdk.reportExitConcern(generation, other);
        QTRY_VERIFY(feedback(window) == unconfirmed && power() && !power()->isEnabled());
        const auto fault = session::snapshot(sdk);
        QVERIFY(consistent(fault) && fault.connectionState == ConnectionState::fault &&
                fault.proxyLeaseState == ProxyLeaseState::unknown && !fault.interruptedNodeId &&
                !fault.activeNodeId && !fault.runtimeGeneration &&
                runtime.endpointReferenced.load() && runtime.liveServices.load() == 1 &&
                runtime.permitDeliveries.load() == 2 && runtime.acquisitions.load() == 3 &&
                commands.sent.size() == 4);
        QCOMPARE(probes.load(), 8u);
        QVERIFY(photo("unconfirmed"));
        runtime.endpointReferenced = false;
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
        QCOMPARE(runtime.permitDeliveries.load(), 3u);
        QCOMPARE(runtime.stops.load(), 3u);
        QVERIFY(reader.readCatalog() == data && !invalid.load());
        qInfo() << "D21.1" << "observations" << platform->reads.load() << "inspections"
                << inspections.load() << "probes" << probes.load() << "acquisitions"
                << runtime.acquisitions.load() << "stops" << runtime.stops.load();
    }
};

QTEST_MAIN(DesktopInterruptionRetryTests)
#include "desktop-interruption-retry.e2e-tests.moc"
