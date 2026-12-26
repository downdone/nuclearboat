// B10 · 协议替身接入窗口，等到宿主收到整轮就绪才能关闭。
// 验证　CTest · B10-bootstrap-to-ui-presentation.integration-tests
#include "../support/desktop-protocol-double.hpp"
#include "desktop-binding.hpp"
#include "resume-deadline-filter.hpp"

#include <QtTest/QTest>

#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QPointer>
#include <QStackedWidget>
#include <QThread>
#include <QToolButton>
#include <QTreeView>
#include <QWidget>

#include <algorithm>
#include <array>
#include <functional>
#include <stdexcept>
#include <thread>
#include <utility>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using Task = DesktopLifecycle::Task;

class WindowBindingTests final : public QObject {
    Q_OBJECT

private slots:
    void platformNotificationsOnlyAskForDeadlineReview() {
        int reviews = 0;
        ResumeDeadlineFilter filter([&] { ++reviews; });
        MSG event{};
        event.message = WM_POWERBROADCAST;
        event.wParam = PBT_APMSUSPEND;
        QVERIFY(!filter.nativeEventFilter("windows_generic_MSG", &event, nullptr));
        event.wParam = PBT_APMRESUMEAUTOMATIC;
        QVERIFY(!filter.nativeEventFilter("other", &event, nullptr));
        QCOMPARE(reviews, 0);
        QVERIFY(!filter.nativeEventFilter("windows_generic_MSG", &event, nullptr));
        QCOMPARE(reviews, 1);
        event.message = WM_TIMECHANGE;
        QVERIFY(!filter.nativeEventFilter("windows_generic_MSG", &event, nullptr));
        QCOMPARE(reviews, 2);
    }

    void windowRecreationReleasesPendingQueriesAndIgnoresPostedEvents() {
        using namespace contract;
        tests::DesktopProtocolDouble server;
        server.delayResult = true;
        server.snapshot.catalogRevision = CatalogRevision{2};
        server.snapshot.runtimeRevision = RuntimeRevision{2};
        server.snapshot.catalogAvailable = true;
        server.snapshot.pendingRequestIds = {RequestId{57}};
        foundation::DiagnosticBuffer log(2);
        int shutdowns = 0;
        const auto instance = server.snapshot.sdkInstanceId;
        auto begin = [&](Task) { ++shutdowns; };
        {
            DesktopBinding first({server, server, server}, log, begin, [] {});
            first.show();
            QTRY_COMPARE(server.activeResultQueries, 1);
            server.publish({instance, 41, ResyncRequired{}});
        }
        QCOMPARE(server.released, 1);
        QCOMPARE(server.activeResultQueries, 0);
        const auto stale = server.pendingReplies.at(57);
        {
            DesktopBinding second({server, server, server}, log, begin, [] {});
            second.show();
            QTRY_COMPARE(server.activeResultQueries, 1);
            stale({RequestId{57}, RequestStatus::expired});
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            QCOMPARE(server.activeResultQueries, 1);
            server.pendingReplies.at(57)({RequestId{57}, RequestStatus::expired});
            QTRY_COMPARE(server.activeResultQueries, 0);
            auto* feedback = second.window()->findChild<QLabel*>("catalogFeedback");
            QVERIFY(feedback && feedback->isVisible() && feedback->text().contains("未确认"));
            QCOMPARE(server.snapshots, 2);
            QCOMPARE(server.resultQueries, 2);
        }
        QCOMPARE(server.released, 2);
        QCOMPARE(server.writes, 0);
        QCOMPARE(shutdowns, 0);
    }

    void fiftyWindowRebuildsReleaseEverySubscription() {
        using namespace contract;
        tests::DesktopProtocolDouble server;
        server.useFirstLaunchSnapshot();
        auto& state = server.snapshot;
        state.nodeGroups = {
            {GroupId{1}, "Local", {{NodeId{1}, "A", "HTTP"}, {NodeId{2}, "B", "HTTP"}}}};
        foundation::DiagnosticBuffer log(1);
        std::function<void(DesktopEvent)> late;
        int failures = 0, shutdowns = 0, approvals = 0;
        std::array<qint64, 50> samples{};
        DWORD baseline{}, handles{};
        QVERIFY(GetProcessHandleCount(GetCurrentProcess(), &baseline));
        DWORD peak = baseline;
        int round = 0;
        for (auto& elapsed : samples) {
            const int selected = round % 2;
            ++round;
            state.selectedNodeId = selected ? NodeId{2} : NodeId{1};
            ++state.eventSequence;
            state.runtimeRevision = RuntimeRevision{state.eventSequence};
            const DesktopEvent stale{state.sdkInstanceId, state.eventSequence + 1,
                                     ResyncRequired{}};
            QPointer<QWidget> window;
            bool current = false;
            QElapsedTimer timer;
            timer.start();
            {
                DesktopBinding binding(
                    {server, server, server}, log, [&](Task) { ++shutdowns; },
                    [&] { ++approvals; });
                window = binding.window();
                binding.show();
                server.drain();
                QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
                // 复用同一实例，旧订阅若触达新窗口，会多查一份快照并使同步失效。
                if (late)
                    late(stale);
                QCoreApplication::processEvents();
                auto* tree = window->findChild<QTreeView*>("nodeList");
                if (tree && tree->isVisible() && tree->model()) {
                    auto* model = tree->model();
                    const auto group = model->index(0, 0);
                    const auto chosen = model->index(selected, 0, group);
                    const auto other = model->index(1 - selected, 0, group);
                    current = binding.synchronized() && server.subscriptions == round &&
                              server.released == round - 1 && server.publish &&
                              server.lastSubscription.afterEventSequence == state.eventSequence &&
                              server.lastSubscription.sdkInstanceId == state.sdkInstanceId &&
                              group.isValid() && model->rowCount(group) == 2 &&
                              chosen.data().toString() ==
                                  (selected ? QStringLiteral("B") : QStringLiteral("A")) &&
                              chosen.data(Qt::CheckStateRole).toInt() == Qt::Checked &&
                              other.data(Qt::CheckStateRole).isValid() &&
                              other.data(Qt::CheckStateRole).toInt() == Qt::Unchecked;
                }
                // 已排队的通知越过销毁边界，下一轮还会直接调用这份旧回调。
                late = server.publish;
                if (late)
                    late(stale);
            }
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            elapsed = timer.nsecsElapsed() / 1000;
            const bool released = window.isNull() && server.released == round && !server.publish &&
                                  server.snapshots == round && server.queue.empty();
            const bool ok = current && released && !server.writes && !server.cancellations &&
                            !shutdowns && !approvals;
            failures += !ok;
            QVERIFY(GetProcessHandleCount(GetCurrentProcess(), &handles));
            peak = (std::max)(peak, handles);
            qInfo() << "D28.3 window" << round << "us" << elapsed << "current" << current
                    << "released" << released << "handles" << handles << "ok" << ok;
        }
        std::ranges::sort(samples);
        const auto median = (samples[24] + samples[25]) / 2.0;
        const auto p95 = samples[47];
        qInfo() << "D28.3 windows" << round << "medianUs" << median << "p95Us" << p95 << "peakUs"
                << samples.back() << "failures" << failures << "cancellations"
                << server.cancellations << "subscriptions" << server.subscriptions << "releases"
                << server.released << "baselineHandles" << baseline << "peakHandles" << peak
                << "finalHandles" << handles;
        QCOMPARE(failures, 0);
        QCOMPARE(server.cancellations, 0);
        QCOMPARE(server.subscriptions, 50);
        QCOMPARE(server.released, 50);
        QVERIFY(p95 <= 1000000);
    }

    void firstLaunch_projectsOneQueuedSnapshotAcrossFourPagesWithoutCommands() {
        tests::DesktopProtocolDouble control;
        control.useFirstLaunchSnapshot();
        auto ports = DesktopPorts::bind({}, control, control, control);
        QVERIFY(ports);
        foundation::DiagnosticBuffer log(1);
        int shutdowns = 0, released = 0;
        {
            DesktopBinding binding(
                *ports, log,
                [&](Task ready) {
                    ++shutdowns;
                    ready();
                },
                [&] { ++released; });
            binding.show();
            auto* window = binding.window();
            auto* sidebar = window->findChild<QWidget*>("sidebar");
            auto* title = window->findChild<QLabel*>("pageTitle");
            auto* body = window->findChild<QStackedWidget*>();
            QVERIFY(sidebar && title && body);
            QVERIFY(!window->isVisible()); // 偏好未交付前不可闪现错误语言。
            // 在工作线程交付。GUI 队列尚未运行时，M12 不得直接订阅或更新窗口。
            std::jthread worker([&] { control.drain(); });
            worker.join();
            QVERIFY(!binding.synchronized());
            QCOMPARE(control.subscriptions, 0);
            QTRY_VERIFY(binding.synchronized());
            QVERIFY(window->isVisible());
            QCOMPARE(control.subscriptions, 1);
            QVERIFY(control.lastSubscription.sdkInstanceId == control.snapshot.sdkInstanceId);
            QCOMPARE(control.lastSubscription.afterEventSequence, control.snapshot.eventSequence);
            QCOMPARE(body->currentWidget()->accessibleName(), QStringLiteral("节点导入"));
            const auto entries = sidebar->findChildren<QToolButton*>();
            QCOMPARE(entries.size(), 4);
            for (int index : {1, 2, 3, 0}) {
                auto* button = entries.at(index);
                QTest::mouseClick(button, Qt::LeftButton);
                QCOMPARE(title->accessibleName(),
                         index == 0 ? QStringLiteral("nuclearboat") : button->accessibleName());
                QCOMPARE(body->currentWidget()->thread(), QApplication::instance()->thread());
                QCOMPARE(body->count(), 1);
                QVERIFY(button->isChecked());
            }
            QCOMPARE(control.snapshots, 1);
            QCOMPARE(control.subscriptions, 1);
            QCOMPARE(control.writes, 0);
            QVERIFY(!window->close());
            QTRY_COMPARE(released, 1);
            QCOMPARE(shutdowns, 1);
        }
        QCOMPARE(control.released, 1);
        QCOMPARE(control.writes, 0);
        QVERIFY(!control.publish && !log.take());
    }

    void startupInterrupted_unbindsOnlyAcquiredHandlesBeforeDestroyingTheWindow() {
        for (bool deliverSnapshot : {false, true}) {
            tests::DesktopProtocolDouble control;
            control.useFirstLaunchSnapshot();
            foundation::DiagnosticBuffer log(1);
            QPointer<QWidget> window;
            bool unboundBeforeWindowDestruction = false;
            int shutdowns = 0, released = 0;
            try {
                DesktopBinding binding(
                    {control, control, control}, log, [&](Task) { ++shutdowns; },
                    [&] { ++released; });
                window = binding.window();
                QObject::connect(window.data(), &QObject::destroyed, [&] {
                    unboundBeforeWindowDestruction =
                        deliverSnapshot ? control.released == 1 : control.cancellations == 1;
                });
                if (deliverSnapshot) {
                    control.drain();
                    QTRY_VERIFY(binding.synchronized());
                }
                // 端口不抛错。模拟宿主取得绑定后、事件循环启动前的下一个依赖构造失败。
                throw std::runtime_error("startup interrupted");
            } catch (const std::runtime_error&) {
            }
            QVERIFY(window.isNull() && unboundBeforeWindowDestruction);
            control.drain();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            QCOMPARE(control.subscriptions, deliverSnapshot ? 1 : 0);
            QCOMPARE(control.released, deliverSnapshot ? 1 : 0);
            QCOMPARE(control.cancellations, deliverSnapshot ? 0 : 1);
            QCOMPARE(control.writes, 0);
            QCOMPARE(shutdowns, 0);
            QCOMPARE(released, 0);
        }
    }

    void retryAfterLossOfSubscriptionFirstReadsTheCurrentInstance() {
        tests::DesktopProtocolDouble ports;
        foundation::DiagnosticBuffer log(1);
        Task ready;
        DesktopBinding binding(
            {ports, ports, ports}, log, [&](Task onReady) { ready = std::move(onReady); }, [] {});
        binding.show();
        QTRY_VERIFY(binding.synchronized());
        QVERIFY(!binding.window()->close());
        ports.publish({ports.snapshot.sdkInstanceId, 40, contract::PublicError{}});
        QTRY_VERIFY(!binding.synchronized());
        QVERIFY(!binding.window()->close());
        QCOMPARE(ports.writes, 0);
        QTRY_COMPARE(ports.writes, 1);
        QCOMPARE(ports.snapshots, 2);
        QVERIFY(std::holds_alternative<contract::RetryProxyRelease>(ports.payload));
        QVERIFY(binding.window()->isVisible());
        ready();
        QTRY_VERIFY(!binding.window()->isVisible());
    }

    void closeFailureRetriesOnlyTheLeaseAndNeverApprovesTheWindow() {
        using namespace contract;
        QApplication::setQuitOnLastWindowClosed(false);
        tests::DesktopProtocolDouble server;
        auto& state = server.snapshot;
        state.catalogAvailable = true;
        state.catalogRevision = CatalogRevision{1};
        state.runtimeRevision = RuntimeRevision{1};
        foundation::DiagnosticBuffer log(1);
        int started = 0, released = 0;
        Task ready;
        DesktopBinding binding(
            {server, server, server}, log,
            [&](Task onReady) {
                ++started;
                ready = std::move(onReady);
            },
            [&] { ++released; });
        binding.show();
        auto* window = binding.window();
        QTRY_VERIFY(binding.synchronized() && window->isActiveWindow());
        auto* message = window->findChild<QLabel*>("shutdownMessage");
        auto* retry = window->findChild<QToolButton*>("retryProxyRelease");
        auto* add = window->findChild<QToolButton*>("titleAdd");
        QVERIFY(message && retry && add && add->isEnabled());
        QVERIFY(!message->isVisible() && !retry->isVisible());
        QVERIFY(!window->close());
        QCOMPARE(started, 1);
        QCOMPARE(server.writes, 0);
        QVERIFY(message->isVisible() && !add->isEnabled());
        QCOMPARE(message->text(), "正在安全退出");
        DesktopEvent failure{
            state.sdkInstanceId, ++state.eventSequence,
            RuntimeStateReconciled{OperationId{1}, PublicError{"RUNTIME.UNCONFIRMED", "shutdown",
                                                               true, "retry", OperationId{1}}}};
        failure.connectionState = ConnectionState::fault;
        failure.proxyLeaseState = ProxyLeaseState::unknown;
        server.publish(failure);
        QTRY_VERIFY(retry->isVisible() && retry->isEnabled());
        QCOMPARE(message->text(), "系统代理恢复未确认");
        QTest::keyClick(retry, Qt::Key_Return);
        QVERIFY(std::holds_alternative<RetryProxyRelease>(server.payload));
        QVERIFY(!retry->isVisible() && !retry->isEnabled());
        QCOMPARE(message->text(), "正在安全退出");
        QVERIFY(!window->close());
        QCOMPARE(server.writes, 1);
        const auto first = server.submitted;
        server.receipt(
            {state.sdkInstanceId, first,
             PublicError{"REQUEST.BUSY", "accept", true, "retry", OperationId{2}, first}});
        QTRY_VERIFY(retry->isVisible() && retry->isEnabled());
        QTest::mouseClick(retry, Qt::LeftButton);
        QCOMPARE(server.writes, 2);
        QVERIFY(first != server.submitted &&
                std::holds_alternative<RetryProxyRelease>(server.payload));
        RequestResult stopped{server.submitted, RequestStatus::succeeded,
                              OperationKind::setConnectionEnabled};
        stopped.eventSequence = ++state.eventSequence;
        server.publish({state.sdkInstanceId, state.eventSequence, stopped});
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QVERIFY(window->isVisible() && message->isVisible() && !retry->isVisible());
        QVERIFY(!add->isEnabled());
        QCOMPARE(released, 0);
        QCOMPARE(started, 1);
        QCOMPARE(server.released, 0);
        ready();
        ready();
        QTRY_COMPARE(released, 1);
        QVERIFY(!window->isVisible());
    }

    void invalidStreamWithdrawsPriorActions() {
        tests::DesktopProtocolDouble ports;
        foundation::DiagnosticBuffer log(1);
        DesktopBinding window({ports, ports, ports}, log, [](Task) {}, [] {});
        window.show();
        QTRY_VERIFY(window.synchronized());
        auto buttons = window.window()->findChildren<QToolButton*>();
        auto add = std::find_if(buttons.begin(), buttons.end(), [](const auto* button) {
            return button->accessibleName() == "添加节点";
        });
        QVERIFY(add != buttons.end() && (*add)->isEnabled());
        ports.publish({ports.snapshot.sdkInstanceId, 40, contract::PublicError{}});
        QTRY_VERIFY(!window.synchronized());
        QVERIFY(!(*add)->isEnabled());
        QCOMPARE(ports.writes, 0);
    }

    void waitingKeepsWindowAlive() {
        QApplication::setQuitOnLastWindowClosed(false);
        tests::DesktopProtocolDouble ports;
        foundation::DiagnosticBuffer log(1);
        Task ready;
        int submissions = 0;
        int released = 0;
        DesktopBinding window(
            {ports, ports, ports}, log,
            [&](Task callback) {
                ++submissions;
                ready = std::move(callback);
            },
            [&] { ++released; });
        window.show();
        QTRY_VERIFY(window.synchronized());
        QVERIFY(!window.window()->close());
        QCOMPARE(ports.writes, 0);
        QVERIFY(!window.window()->close());
        QVERIFY(!window.window()->close());
        QVERIFY(window.window()->isVisible());
        QCOMPARE(submissions, 1);
        QCOMPARE(released, 0);
        QCOMPARE(ports.writes, 1);
        QVERIFY(std::holds_alternative<contract::RetryProxyRelease>(ports.payload));
        QVERIFY(ready);
        ready();
        ready();
        QTRY_COMPARE(released, 1);
        QVERIFY(!window.window()->isVisible());
    }
};

QTEST_MAIN(WindowBindingTests)
#include "B10-bootstrap-to-ui-presentation.integration-tests.moc"
