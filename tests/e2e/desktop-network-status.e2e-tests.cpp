// D23.1–2 · HOME-12、E2E-06。networkStatus 验工作暂停，networkResume 验联网恢复与撤销。
// 临时 SQLite 和受控端口只观测任务、会话和归还，不调用外网、内核或系统代理。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "sqlite-catalog-store.hpp"

#include <QTemporaryDir>
#include <QtTest/QTest>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::contract;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
using tests::routingActions::capture;
using tests::routingActions::control;
using tests::routingActions::routing;
namespace session = nuclearboat::tests::session;

namespace {
struct Feed final : RemoteSourceReader {
    std::atomic_uint reads{};
    RemoteReadResult readRemote(const RemoteSource&, std::stop_token) override {
        ++reads;
        return RemoteReadFailure::Unavailable;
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
} // namespace

class DesktopNetworkStatusTests final : public QObject {
    Q_OBJECT

private slots:
    void networkStatus_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void networkStatus() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("network.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        const auto source =
            reader.protectSubscriptionSource(3, "https://river.invalid/list", "", "", 500);
        QVERIFY(source);
        LocalCatalog data{{2, 2}, {{2, "edge.invalid", 8080, "Edge 01", true}}, 2};
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        data.nodes.push_back({3, "river.invalid", 8081, "River 01"});
        data.nodes.back().subscriptionId = 3;
        data.subscriptions.push_back({3, "River", 1700000000, *source});
        ++data.versions.catalogRevision;
        QCOMPARE(reader.saveCatalog({"river", {2, 2}, data.versions}, data),
                 CommitState::Committed);

        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-network-status/"
                                   : "offscreen-network-status/";
        const QString unknown = english ? "Network unknown · Edge 01" : "网络状态未知 · Edge 01";
        const QString offline = english ? "Offline · Edge 01" : "已离线 · Edge 01";
        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
        runtime.initialMembers = {2, 3};
        VerifiedSession verified{runtime};
        auto feed = std::make_shared<Feed>();
        std::atomic_uint probes{};
        std::atomic_bool invalid{}, waiting{}, cancelled{};
        ProbeService measure;
        measure.method = ProbeMethod::Tcp;
        measure.execute = [&](const ProbeTask& task, std::stop_token stop) {
            const auto& id = task.identity;
            if (id.purpose != ProbePurpose::Manual || id.method != ProbeMethod::Tcp ||
                id.catalogRevision != 3 || task.target.nodeId != 2)
                invalid = true;
            const auto call = ++probes;
            if (call == 1)
                return LatencyResult{id, LatencyStatus::Failed, {}};
            if (call == 3) {
                // 端口在收到取消后仍交付旧成功，SDK 不能用它覆盖先前有效的 42 ms。
                std::condition_variable_any wake;
                std::mutex mutex;
                std::unique_lock lock(mutex);
                waiting = true;
                wake.wait_for(lock, stop, std::chrono::seconds(8), [] { return false; });
                cancelled = stop.stop_requested();
                waiting = false;
                return LatencyResult{id, LatencyStatus::Success, 91u};
            }
            return LatencyResult{id, LatencyStatus::Success, call == 2 ? 42u : 28u};
        };
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr, feed,
                &runtime, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {},
            measure, endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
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
        QTRY_VERIFY(binding.synchronized() && node(window, 0).isValid());
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        const auto photo = [&](const QString& phase) {
            return capture(window, english, phase, folder);
        };
        const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
        const auto testAll = [&] {
            return control(window, english ? "Connectivity test" : "连通性测试");
        };
        const auto refreshAll = [&]() -> QAbstractButton* {
            for (auto* button : window->findChildren<QAbstractButton*>("refreshAll"))
                if (button->isVisible() &&
                    button->accessibleName() == (english ? "Refresh all" : "全部更新"))
                    return button;
            return nullptr;
        };
        const auto refresh = [&] {
            auto* tree = routing(window, "nodeList");
            return tree ? tree->model()->index(1, 1) : QModelIndex{};
        };
        const auto home = [&](const QString& title, bool available) {
            auto* target = control(window, title);
            const auto latency = node(window, 0, 1);
            const auto update = refresh();
            return target && target->objectName() == "connectionTarget" && !target->isEnabled() &&
                   power() && !power()->isChecked() && power()->isEnabled() == available &&
                   testAll() && testAll()->isEnabled() == available && refreshAll() &&
                   refreshAll()->isEnabled() == available && update.isValid() &&
                   update.flags().testFlag(Qt::ItemIsEnabled) == available && latency.isValid() &&
                   latency.flags().testFlag(Qt::ItemIsEnabled) == available &&
                   node(window, 0).data(Qt::CheckStateRole).toInt() == Qt::Checked;
        };
        const auto unchanged = [&](const DesktopSnapshot& state) {
            return state.sdkInstanceId == instance && state.pendingRequestIds.empty() &&
                   state.catalogRevision.value == data.versions.catalogRevision &&
                   state.runtimeRevision.value == data.versions.runtimeRevision &&
                   state.selectedNodeId == NodeId{2} && !state.interruptedNodeId &&
                   !state.connectionEnabled && state.connectionState == ConnectionState::off &&
                   state.proxyLeaseState == ProxyLeaseState::none && !state.runtimeGeneration &&
                   !state.activeNodeId && state.nodeGroups.size() == 2 &&
                   state.nodeGroups.front().nodes.size() == 1 &&
                   state.nodeGroups.front().nodes.front().nodeId == NodeId{2} &&
                   state.nodeGroups.back().subscriptionId == SubscriptionId{3} &&
                   state.nodeGroups.back().updatedAtUtc ==
                       data.subscriptions.front().updatedAtUtc &&
                   runtime.idle() && !runtime.plans.load() && !runtime.acquisitions.load() &&
                   !feed->reads.load() && !invalid.load() && reader.readCatalog() == data;
        };
        const auto measured = [&](const DesktopSnapshot& state, NetworkAvailability status,
                                  unsigned milliseconds) {
            if (!unchanged(state) || state.networkStatus != status)
                return false;
            const auto& result = state.nodeGroups.front().nodes.front();
            return result.latencyMilliseconds == milliseconds && !result.measurementFailure &&
                   node(window, 0, 1).data().toString() == QString::number(milliseconds) + " ms";
        };
        const auto click = [&](const QModelIndex& index) {
            auto* tree = routing(window, "nodeList");
            if (!tree || !index.isValid())
                return false;
            const auto point = tree->visualRect(index).center();
            if (tree->indexAt(point) != index)
                return false;
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, point);
            return true;
        };
        const auto terminal = [&](unsigned count, RequestStatus status) {
            if (commands.sent.size() != count || probes.load() != count)
                return false;
            const auto& command = commands.sent.back();
            const auto* test = std::get_if<TestNodeLatency>(&command.payload);
            if (command.sdkInstanceId != instance || !command.validPayload() || !test ||
                test->nodeIds != std::vector<NodeId>{NodeId{2}})
                return false;
            const auto result = session::result(sdk, instance, command.requestId.value);
            return result.validTerminal() &&
                   result.operationKind == OperationKind::testNodeLatency &&
                   result.status == status;
        };

        QTRY_VERIFY(home("Edge 01", true));
        QVERIFY(unchanged(initial) && !initial.networkStatus && commands.sent.empty());
        sdk.reportNetworkStatus({NetworkState::Online, 10});
        QTRY_VERIFY(session::snapshot(sdk).networkStatus == NetworkAvailability::online);
        QVERIFY(click(node(window, 0, 1)));
        QTRY_COMPARE(node(window, 0, 1).data().toString(), english ? "Failed" : "失败");
        QTRY_VERIFY(home("Edge 01", true));
        const auto failed = session::snapshot(sdk);
        QVERIFY(unchanged(failed) && failed.networkStatus == NetworkAvailability::online &&
                failed.nodeGroups.front().nodes.front().measurementFailure ==
                    MeasurementFailure::failed &&
                terminal(1, RequestStatus::succeeded));
        QVERIFY(photo("failed"));

        sdk.reportNetworkStatus({NetworkState::Unknown, 20});
        QTRY_VERIFY(home(unknown, true));
        QCOMPARE(node(window, 0, 1).data().toString(), english ? "Failed" : "失败");
        QVERIFY(click(node(window, 0, 1)));
        QTRY_COMPARE(node(window, 0, 1).data().toString(), "42 ms");
        QTRY_VERIFY(home(unknown, true));
        QVERIFY(measured(session::snapshot(sdk), NetworkAvailability::unknown, 42) &&
                terminal(2, RequestStatus::succeeded) && photo("unknown"));

        QVERIFY(click(node(window, 0, 1)));
        QTRY_VERIFY(waiting.load());
        sdk.reportNetworkStatus({NetworkState::Offline, 30});
        QTRY_VERIFY(cancelled.load() && !waiting.load() && home(offline, false));
        QVERIFY(terminal(3, RequestStatus::cancelled));
        const auto lost = session::snapshot(sdk);
        QVERIFY(measured(lost, NetworkAvailability::offline, 42));
        QVERIFY(photo("offline"));

        // 同水位重复通知和较旧的联网通知不得解禁，也不得因尝试点击禁用控件发出新命令。
        sdk.reportNetworkStatus({NetworkState::Offline, 30});
        sdk.reportNetworkStatus({NetworkState::Online, 29});
        QTest::mouseClick(power(), Qt::LeftButton);
        QTest::mouseClick(testAll(), Qt::LeftButton);
        QTest::mouseClick(refreshAll(), Qt::LeftButton);
        QVERIFY(click(node(window, 0, 1)));
        QVERIFY(click(refresh()));
        const auto stale = session::afterStart(sdk);
        QVERIFY(stale.eventSequence == lost.eventSequence && home(offline, false) &&
                measured(stale, NetworkAvailability::offline, 42) && commands.sent.size() == 3 &&
                probes.load() == 3);

        sdk.reportNetworkStatus({NetworkState::Online, 40});
        QTRY_VERIFY(home("Edge 01", true));
        sdk.reportNetworkStatus({NetworkState::Online, 40});
        sdk.reportNetworkStatus({NetworkState::Offline, 35});
        QVERIFY(measured(session::afterStart(sdk), NetworkAvailability::online, 42) &&
                probes.load() == 3 && commands.sent.size() == 3 && photo("online"));
        QVERIFY(click(node(window, 0, 1)));
        QTRY_COMPARE(node(window, 0, 1).data().toString(), "28 ms");
        QTRY_VERIFY(home("Edge 01", true));
        QVERIFY(terminal(4, RequestStatus::succeeded) &&
                measured(session::snapshot(sdk), NetworkAvailability::online, 28));
        QVERIFY(photo("measured"));
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
        QVERIFY(!feed->reads.load() && !runtime.plans.load() && reader.readCatalog() == data);
        qInfo() << "D23.1" << "manual_probes" << probes.load() << "cancelled" << cancelled.load()
                << "starts" << runtime.plans.load() << "reads" << feed->reads.load();
    }

    void networkResume_data() { networkStatus_data(); }

    void networkResume() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("resume.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        const LocalCatalog data{{2, 2}, {{2, "edge.invalid", 8080, "Edge 01", true}}, 2};
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-network-resume/"
                                   : "offscreen-network-resume/";
        const QString waiting = english ? "Waiting for network · Edge 01" : "等待联网 · Edge 01";
        const QString cancel = english ? "Cancel automatic reconnect" : "取消自动重连";
        const QString offline = english ? "Offline · Edge 01" : "已离线 · Edge 01";
        const QString interrupted =
            english ? "Connection interrupted · Edge 01" : "连接已中断 · Edge 01";
        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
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
            {commands, sdk, sdk}, log,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        window->activateWindow();
        const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
        const auto photo = [&](const QString& phase) {
            return capture(window, english, phase, folder);
        };
        const auto home = [&](const QString& title, bool checked) {
            auto* target = control(window, title);
            const bool canOpen = (checked && title == "Edge 01") || title == interrupted;
            return target && target->objectName() == "connectionTarget" &&
                   target->isEnabled() == canOpen && power() &&
                   power()->isEnabled() == (title != offline) && power()->isChecked() == checked &&
                   (title != waiting ||
                    (power()->accessibleDescription() == cancel && power()->toolTip() == cancel)) &&
                   tests::routingActions::feedback(window).isEmpty() &&
                   node(window, 0).data(Qt::CheckStateRole).toInt() == Qt::Checked;
        };
        QTRY_VERIFY(binding.synchronized() && home("Edge 01", false));
        const auto instance = session::snapshot(sdk).sdkInstanceId;
        const auto consistent = [&](const DesktopSnapshot& state, NetworkAvailability network) {
            return state.sdkInstanceId == instance && state.networkStatus == network &&
                   state.pendingRequestIds.empty() && state.catalogAvailable &&
                   state.catalogRevision.value == data.versions.catalogRevision &&
                   state.runtimeRevision.value == data.versions.runtimeRevision &&
                   state.selectedNodeId == NodeId{2} && !state.pauseId && !state.resumeAtUtc &&
                   !runtime.selectionWrites.load() && !runtime.reloadWrites.load() &&
                   reader.readCatalog() == data;
        };
        const auto connected = [&](const DesktopSnapshot& state, unsigned count) {
            return consistent(state, NetworkAvailability::online) && state.connectionEnabled &&
                   state.connectionState == ConnectionState::on && !state.interruptedNodeId &&
                   state.runtimeGeneration &&
                   state.runtimeGeneration->value == runtime.generation.load() &&
                   state.proxyLeaseState == ProxyLeaseState::held &&
                   state.activeNodeId == NodeId{2} && runtime.request() == 2 &&
                   runtime.plans.load() == count && runtime.acquisitions.load() == count &&
                   runtime.stops.load() == count - 1;
        };
        const auto idle = [&](const DesktopSnapshot& state, NetworkAvailability network,
                              bool pending, unsigned attempts) {
            return consistent(state, network) && !state.runtimeGeneration && !state.activeNodeId &&
                   !state.connectedAtUnixMs && state.proxyLeaseState == ProxyLeaseState::none &&
                   state.connectionEnabled == pending &&
                   state.connectionState ==
                       (pending ? ConnectionState::waitingNetwork : ConnectionState::off) &&
                   runtime.idle() && !runtime.request() && runtime.plans.load() == attempts &&
                   runtime.restores.load() == attempts &&
                   runtime.permitDeliveries.load() == attempts &&
                   runtime.stops.load() == attempts && runtime.guardChecks.load() == attempts;
        };
        const auto disconnectNetwork = [&](std::uint64_t time, unsigned count) {
            sdk.reportNetworkStatus({NetworkState::Offline, time});
            QTRY_VERIFY(home(waiting, true));
            const auto state = session::snapshot(sdk);
            QVERIFY(idle(state, NetworkAvailability::offline, true, count) &&
                    !state.interruptedNodeId && runtime.acquisitions.load() == count);
        };

        sdk.reportNetworkStatus({NetworkState::Online, 10});
        QTRY_VERIFY(consistent(session::snapshot(sdk), NetworkAvailability::online));
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(home("Edge 01", true));
        const auto first = session::snapshot(sdk);
        QVERIFY(connected(first, 1) && commands.sent.size() == 1);
        const auto original = runtime.openRequest();
        disconnectNetwork(20, 1);
        if (QTest::currentTestFailed())
            return;
        QVERIFY(!original.request() && photo("waiting"));
        sdk.reportNetworkStatus({NetworkState::Unknown, 30});
        sdk.reportNetworkStatus({NetworkState::Online, 29});
        const auto unknown = session::afterStart(sdk);
        QVERIFY(idle(unknown, NetworkAvailability::unknown, true, 1) && !unknown.interruptedNodeId);
        QTRY_VERIFY(home(waiting, true));
        QVERIFY(commands.sent.size() == 1 && photo("unknown"));

        // 相邻联网通知和完成后的重复通知均复用一次意图。旧请求不能跨代复活。
        sdk.reportNetworkStatus({NetworkState::Online, 40});
        sdk.reportNetworkStatus({NetworkState::Online, 41});
        QTRY_VERIFY(home("Edge 01", true));
        const auto restored = session::snapshot(sdk);
        QVERIFY(connected(restored, 2) && *restored.runtimeGeneration > *first.runtimeGeneration);
        sdk.reportNetworkStatus({NetworkState::Online, 42});
        const auto duplicate = session::afterStart(sdk);
        QVERIFY(connected(duplicate, 2) &&
                duplicate.runtimeGeneration == restored.runtimeGeneration && !original.request() &&
                commands.sent.size() == 1 && photo("resumed"));

        disconnectNetwork(50, 2);
        if (QTest::currentTestFailed())
            return;
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(home(offline, false));
        QCOMPARE(commands.sent.size(), 2u);
        const auto& close = commands.sent.back();
        const auto* payload = std::get_if<SetConnectionEnabled>(&close.payload);
        QVERIFY(close.validPayload() && payload && *payload == SetConnectionEnabled{false});
        const auto result = session::result(sdk, instance, close.requestId.value);
        QVERIFY(result.validTerminal() && result.status == RequestStatus::succeeded &&
                result.operationKind == OperationKind::setConnectionEnabled);
        const auto cancelled = session::snapshot(sdk);
        QVERIFY(idle(cancelled, NetworkAvailability::offline, false, 2) &&
                !cancelled.interruptedNodeId && photo("cancelled"));
        sdk.reportNetworkStatus({NetworkState::Online, 60});
        sdk.reportNetworkStatus({NetworkState::Online, 61});
        QTRY_VERIFY(home("Edge 01", false));
        const auto online = session::afterStart(sdk);
        QVERIFY(idle(online, NetworkAvailability::online, false, 2) && !online.interruptedNodeId &&
                commands.sent.size() == 2 && photo("online-off"));

        // 再次手动开启，恢复时拒绝所选端点。释放新服务但不接管，也不因后续联网重复尝试。
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(home("Edge 01", true));
        QVERIFY(connected(session::snapshot(sdk), 3) && commands.sent.size() == 3);
        disconnectNetwork(70, 3);
        if (QTest::currentTestFailed())
            return;
        runtime.rejectedNode = 2;
        sdk.reportNetworkStatus({NetworkState::Online, 80});
        QTRY_VERIFY(home(interrupted, false));
        runtime.rejectedNode = 0;
        sdk.reportNetworkStatus({NetworkState::Online, 81});
        const auto failed = session::afterStart(sdk);
        QVERIFY(idle(failed, NetworkAvailability::online, false, 4) &&
                failed.interruptedNodeId == NodeId{2} && runtime.acquisitions.load() == 3 &&
                runtime.writes.load() == 6 && commands.sent.size() == 3);
        QVERIFY(photo("interrupted"));
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
        QVERIFY(reader.readCatalog() == data);
        qInfo() << "D23.2" << "attempts" << runtime.plans.load() << "acquisitions"
                << runtime.acquisitions.load() << "permits" << runtime.permitDeliveries.load()
                << "stops" << runtime.stops.load() << "commands" << commands.sent.size();
    }
};

QTEST_MAIN(DesktopNetworkStatusTests)
#include "desktop-network-status.e2e-tests.moc"
