// D22.1–2 · HOME-11、E2E-14。pauseConnection 核对归还和到期，resumeConnection 验重建与撤销。
// 仅使用临时 SQLite、受控会话和注入的 UTC 毫秒时钟。不会等待五分钟或更改系统时间。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "sqlite-catalog-store.hpp"

#include <QDateTime>
#include <QDialog>
#include <QPointer>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <atomic>
#include <filesystem>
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

class DesktopPauseConnectionTests final : public QObject {
    Q_OBJECT

private slots:
    void pauseConnection_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void pauseConnection() {
        QFETCH(bool, english);
        exercise(english, false);
    }

    void resumeConnection_data() { pauseConnection_data(); }

    void resumeConnection() {
        QFETCH(bool, english);
        exercise(english, true);
    }

private:
    static void exercise(bool english, bool rebuild) {
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("pause.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        const LocalCatalog data{{2, 2}, {{2, "edge.invalid", 8080, "Edge 01", true}}, 2};
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, data.versions}, data), CommitState::Committed);
        constexpr std::uint64_t start = 1800000015123ULL;
        constexpr auto deadline = start + 300000;
        std::atomic_uint64_t now{start};
        const auto paused = [&](std::uint64_t due) {
            const auto local = QDateTime::fromMSecsSinceEpoch(qint64(due)).toString("HH:mm");
            return (english ? "Paused until " : "暂停至 ") + local;
        };
        const QString failure =
            english ? "System proxy restoration unconfirmed." : "系统代理恢复未确认";
        const QString prefix = QApplication::platformName() == "windows" ? "native-" : "offscreen-";
        const QString folder = prefix + (rebuild ? "resume-connection/" : "pause-connection/");

        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
        VerifiedSession verified{runtime};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(path), nullptr, nullptr,
                nullptr, &runtime, &runtime),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
            endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker, {}, {}, {},
            [&] { return now.load(); });
        Commands commands(sdk);
        bool released{};
        std::unique_ptr<DesktopBinding> binding;
        QWidget* window{};
        const auto show = [&] {
            binding = std::make_unique<DesktopBinding>(
                DesktopPorts{commands, sdk, sdk}, log,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            binding->show();
            window = binding->window();
            window->resize(996, 662);
            window->activateWindow();
        };
        show();
        const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
        const auto home = [&](bool connected) {
            auto* target = control(window, "Edge 01");
            return !QApplication::activeModalWidget() && feedback(window).isEmpty() && power() &&
                   power()->isEnabled() && power()->isChecked() == connected && target &&
                   target->objectName() == "connectionTarget" && target->isEnabled() == connected &&
                   node(window, 0).data(Qt::CheckStateRole).toInt() == Qt::Checked;
        };
        QTRY_VERIFY(binding->synchronized() && home(false));
        const auto initial = session::snapshot(sdk);
        const auto instance = initial.sdkInstanceId;
        const auto consistent = [&](const DesktopSnapshot& state) {
            return state.sdkInstanceId == instance && state.pendingRequestIds.empty() &&
                   state.catalogRevision == initial.catalogRevision &&
                   state.runtimeRevision == initial.runtimeRevision &&
                   state.selectedNodeId == NodeId{2} && !state.interruptedNodeId &&
                   !runtime.selectionWrites.load() && !runtime.reloadWrites.load() &&
                   reader.readCatalog() == data;
        };
        const auto off = [&](const DesktopSnapshot& state) {
            return consistent(state) && !state.connectionEnabled && !state.activeNodeId &&
                   !state.runtimeGeneration && state.connectionState == ConnectionState::off &&
                   state.proxyLeaseState == ProxyLeaseState::none && !state.pauseId &&
                   !state.resumeAtUtc && runtime.idle() && !runtime.request();
        };
        const auto online = [&](const DesktopSnapshot& state) {
            return consistent(state) && state.connectionEnabled && state.runtimeGeneration &&
                   state.runtimeGeneration->value == runtime.generation.load() &&
                   state.connectionState == ConnectionState::on &&
                   state.proxyLeaseState == ProxyLeaseState::held &&
                   state.activeNodeId == NodeId{2} && !state.pauseId && !state.resumeAtUtc &&
                   runtime.request() == 2;
        };
        const auto pause = [&](RuntimeGeneration generation, bool first) {
            const auto count = commands.sent.size();
            QTest::mouseClick(control(window, "Edge 01"), Qt::LeftButton);
            QTRY_VERIFY(QApplication::activeModalWidget());
            auto* details = QApplication::activeModalWidget();
            QCOMPARE(details->objectName(), "connectionDetails");
            auto* button = details->findChild<QAbstractButton*>("pauseConnection");
            // 原生窗口先注册模态页，次级按钮在下一次布局事件后才可交互。
            QTRY_VERIFY(button && button->isVisible() && button->isEnabled());
            QCOMPARE(button->accessibleName(), english ? "Pause for 5 minutes" : "暂停 5 分钟");
            if (first) {
                if (!rebuild)
                    QVERIFY(capture(details, english, "details", folder));
                QTest::mouseClick(button, Qt::LeftButton);
            } else {
                button->setFocus();
                QTRY_COMPARE(details->focusWidget(), button);
                QTest::keyClick(button, Qt::Key_Space);
            }
            QTRY_VERIFY(!QApplication::activeModalWidget() && commands.sent.size() == count + 1);
            const auto& command = commands.sent.back();
            const auto* payload = std::get_if<PauseConnection>(&command.payload);
            QVERIFY(command.sdkInstanceId == instance && command.validPayload() && payload &&
                    payload->runtimeGeneration == generation && payload->durationSeconds == 300);
        };
        const auto pauseResult = [&] {
            return session::result(sdk, instance, commands.sent.back().requestId.value);
        };
        QVERIFY(off(initial) && commands.sent.empty());
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(home(true));
        const auto live = session::snapshot(sdk);
        QVERIFY(online(live) && commands.sent.size() == 1);
        const auto stream = runtime.openRequest();
        pause(*live.runtimeGeneration, true);
        if (QTest::currentTestFailed())
            return;
        const auto resting = [&](std::uint64_t due) {
            auto* target = control(window, paused(due));
            return target && target->objectName() == "connectionTarget" && target->isEnabled() &&
                   power() && power()->isChecked() && power()->isEnabled() &&
                   feedback(window).isEmpty() &&
                   node(window, 0).data(Qt::CheckStateRole).toInt() == Qt::Checked;
        };
        QTRY_VERIFY(resting(deadline));
        const auto stopped = session::snapshot(sdk);
        const auto safePause = [&](const DesktopSnapshot& state, const DesktopSnapshot& expected,
                                   std::uint64_t due, unsigned cycle) {
            return consistent(state) && state.connectionEnabled && !state.runtimeGeneration &&
                   !state.activeNodeId && !state.connectedAtUnixMs &&
                   state.connectionState == ConnectionState::paused &&
                   state.proxyLeaseState == ProxyLeaseState::none && state.pauseId &&
                   state.pauseId == expected.pauseId && state.resumeAtUtc == due &&
                   runtime.idle() && !stream.request() && !runtime.request() &&
                   runtime.restores.load() == cycle && runtime.permitDeliveries.load() == cycle &&
                   runtime.stops.load() == cycle && runtime.guardChecks.load() == cycle &&
                   runtime.plans.load() == cycle && runtime.acquisitions.load() == cycle;
        };
        QVERIFY(safePause(stopped, stopped, deadline, 1));
        const auto success = pauseResult();
        QVERIFY(success.validTerminal() &&
                success.operationKind == OperationKind::pauseConnection &&
                success.status == RequestStatus::succeeded);

        if (rebuild) {
            // 只销毁窗口和 M12 投影，不提交宿主退出。计划和单次执行权仍属于同一 SDK。
            QPointer<QWidget> previous(window);
            binding.reset();
            QTRY_VERIFY(previous.isNull());
            now = start + 60000;
            sdk.checkResumeDeadline();
            QVERIFY(!released && safePause(session::afterStart(sdk), stopped, deadline, 1));
            show();
            QTRY_VERIFY(binding->synchronized() && resting(deadline));
            QVERIFY(safePause(session::snapshot(sdk), stopped, deadline, 1));
            QCOMPARE(commands.sent.size(), 2u);
            QVERIFY(capture(window, english, "reopened", folder));
            QTest::mouseClick(control(window, paused(deadline)), Qt::LeftButton);
            QTRY_VERIFY(home(true));
            QCOMPARE(commands.sent.size(), 3u);
            const auto& manual = commands.sent.back();
            const auto* resume = std::get_if<ResumeConnection>(&manual.payload);
            QVERIFY(manual.sdkInstanceId == instance && manual.validPayload() && resume &&
                    resume->pauseId == stopped.pauseId);
            const auto result = session::result(sdk, instance, manual.requestId.value);
            QVERIFY(result.validTerminal() &&
                    result.operationKind == OperationKind::resumeConnection &&
                    result.status == RequestStatus::succeeded);
            const auto early = session::snapshot(sdk);
            QVERIFY(online(early) && *early.runtimeGeneration > *live.runtimeGeneration &&
                    runtime.acquisitions.load() == 2 && runtime.plans.load() == 2 &&
                    !stream.request());
            QVERIFY(capture(window, english, "early", folder));

            // 再次暂停，首份计划的旧截止仍早于当前计划。旧唤醒只能复核新截止。
            const auto secondDue = now.load() + 300000;
            pause(*early.runtimeGeneration, false);
            if (QTest::currentTestFailed())
                return;
            QTRY_VERIFY(resting(secondDue));
            const auto second = session::snapshot(sdk);
            QVERIFY(second.pauseId != stopped.pauseId && safePause(second, second, secondDue, 2));
            now = deadline;
            sdk.checkResumeDeadline();
            QVERIFY(safePause(session::afterStart(sdk), second, secondDue, 2) &&
                    resting(secondDue));
            QVERIFY(capture(window, english, "old-wakeup", folder));

            QTest::mouseClick(power(), Qt::LeftButton);
            QTRY_VERIFY(home(false));
            QCOMPARE(commands.sent.size(), 5u);
            const auto& cancel = commands.sent.back();
            const auto* disabled = std::get_if<SetConnectionEnabled>(&cancel.payload);
            QVERIFY(cancel.validPayload() && disabled && *disabled == SetConnectionEnabled{false});
            const auto cancelled = session::result(sdk, instance, cancel.requestId.value);
            QVERIFY(cancelled.validTerminal() && cancelled.status == RequestStatus::succeeded &&
                    cancelled.operationKind == OperationKind::setConnectionEnabled);
            QVERIFY(off(session::snapshot(sdk)));
            now = secondDue + 1;
            sdk.checkResumeDeadline();
            sdk.checkResumeDeadline();
            QVERIFY(off(session::afterStart(sdk)) && home(false) && runtime.plans.load() == 2 &&
                    runtime.acquisitions.load() == 2 && runtime.stops.load() == 2);
            QVERIFY(capture(window, english, "cancelled", folder));

            QTest::mouseClick(power(), Qt::LeftButton);
            QTRY_VERIFY(home(true));
            const auto restarted = session::snapshot(sdk);
            QVERIFY(online(restarted) && commands.sent.size() == 6);
            const auto thirdDue = now.load() + 300000;
            pause(*restarted.runtimeGeneration, false);
            if (QTest::currentTestFailed())
                return;
            QTRY_VERIFY(resting(thirdDue));
            const auto third = session::snapshot(sdk);
            QVERIFY(third.pauseId != stopped.pauseId && third.pauseId != second.pauseId &&
                    safePause(third, third, thirdDue, 3));
            now = thirdDue - 60000;
            sdk.checkResumeDeadline();
            QVERIFY(safePause(session::afterStart(sdk), third, thirdDue, 3) && resting(thirdDue));

            // 模拟休眠跨越截止，唤醒与原定时器重复到达。自动恢复不生成新的用户命令。
            now = thirdDue + 3600000;
            sdk.checkResumeDeadline();
            sdk.checkResumeDeadline();
            QTRY_VERIFY(home(true));
            const auto late = session::snapshot(sdk);
            QVERIFY(online(late) && *late.runtimeGeneration > *restarted.runtimeGeneration);
            sdk.checkResumeDeadline();
            const auto repeated = session::afterStart(sdk);
            QVERIFY(online(repeated) && repeated.runtimeGeneration == late.runtimeGeneration &&
                    runtime.plans.load() == 4 && runtime.acquisitions.load() == 4 &&
                    commands.sent.size() == 7);
            QVERIFY(capture(window, english, "late", folder));
            QTest::mouseClick(power(), Qt::LeftButton);
            QTRY_VERIFY(home(false));
            QVERIFY(off(session::snapshot(sdk)) && commands.sent.size() == 8);
            QVERIFY(!window->close());
            QTRY_VERIFY(released && runtime.idle());
            QCOMPARE(runtime.permitDeliveries.load(), 4u);
            QCOMPARE(runtime.stops.load(), 4u);
            QVERIFY(reader.readCatalog() == data);
            qInfo() << "D22.2" << "plans" << runtime.plans.load() << "acquisitions"
                    << runtime.acquisitions.load() << "stops" << runtime.stops.load() << "commands"
                    << commands.sent.size();
            return;
        }

        QVERIFY(capture(window, english, "paused", folder));

        // 以同一 SDK 决策队列的查询跨过唤醒，不能仅凭触发之前的界面判断没有启动。
        now = deadline - 1;
        sdk.checkResumeDeadline();
        QVERIFY(safePause(session::afterStart(sdk), stopped, deadline, 1) && resting(deadline));
        now = deadline;
        sdk.checkResumeDeadline();
        sdk.checkResumeDeadline();
        QTRY_VERIFY(home(true));
        const auto resumed = session::snapshot(sdk);
        QVERIFY(online(resumed) && *resumed.runtimeGeneration > *live.runtimeGeneration &&
                !stream.request());
        now = deadline + 1;
        sdk.checkResumeDeadline();
        const auto duplicate = session::afterStart(sdk);
        QVERIFY(online(duplicate) && duplicate.runtimeGeneration == resumed.runtimeGeneration &&
                commands.sent.size() == 2 && runtime.plans.load() == 2 &&
                runtime.acquisitions.load() == 2 && runtime.stops.load() == 1);
        QVERIFY(capture(window, english, "resumed", folder));

        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(home(false));
        QCOMPARE(commands.sent.size(), 3u);
        const auto* stop = std::get_if<SetConnectionEnabled>(&commands.sent.back().payload);
        QVERIFY(stop && *stop == SetConnectionEnabled{false} && off(session::snapshot(sdk)));
        now += 300001;
        sdk.checkResumeDeadline();
        QVERIFY(off(session::afterStart(sdk)) && home(false) && runtime.plans.load() == 2 &&
                runtime.stops.load() == 2 && runtime.permitDeliveries.load() == 2);
        QVERIFY(capture(window, english, "disconnected", folder));

        // 许可移交前外部引用重现。故障期间保留服务，不能预约下一轮或发放停止许可。
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(home(true));
        const auto again = session::snapshot(sdk);
        QVERIFY(online(again) && commands.sent.size() == 4);
        runtime.reappearAtInspection = true;
        pause(*again.runtimeGeneration, false);
        if (QTest::currentTestFailed())
            return;
        QTRY_VERIFY(feedback(window) == failure && power() && !power()->isEnabled() &&
                    !power()->isChecked() && control(window, english ? "Checking" : "正在核查"));
        const auto failed = pauseResult();
        QVERIFY(failed.validTerminal() && failed.operationKind == OperationKind::pauseConnection &&
                failed.status == RequestStatus::failed && failed.error &&
                failed.error->code == "RUNTIME.UNCONFIRMED" && failed.error->stage == "pause");
        const auto fault = [&](const DesktopSnapshot& state) {
            return consistent(state) && state.connectionState == ConnectionState::fault &&
                   state.proxyLeaseState == ProxyLeaseState::unknown && !state.pauseId &&
                   !state.resumeAtUtc && runtime.endpointReferenced.load() &&
                   runtime.liveServices.load() == 1 && runtime.liveGuards.load() == 1 &&
                   runtime.plans.load() == 3 && runtime.acquisitions.load() == 3 &&
                   runtime.permitDeliveries.load() == 2 && runtime.stops.load() == 2 &&
                   !runtime.request() && commands.sent.size() == 5;
        };
        QVERIFY(fault(session::snapshot(sdk)));
        now += 300001;
        sdk.checkResumeDeadline();
        QVERIFY(fault(session::afterStart(sdk)));
        QVERIFY(capture(window, english, "unconfirmed", folder));
        runtime.endpointReferenced = false;
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
        QCOMPARE(runtime.permitDeliveries.load(), 3u);
        QCOMPARE(runtime.stops.load(), 3u);
        QVERIFY(reader.readCatalog() == data);
        qInfo() << "D22.1" << "pause_ms" << stopped.resumeAtUtc - start << "plans"
                << runtime.plans.load() << "acquisitions" << runtime.acquisitions.load()
                << "permits" << runtime.permitDeliveries.load() << "stops" << runtime.stops.load();
    }
};

QTEST_MAIN(DesktopPauseConnectionTests)
#include "desktop-pause-connection.e2e-tests.moc"
