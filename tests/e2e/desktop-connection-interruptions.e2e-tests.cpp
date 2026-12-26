// D06.2 · E2E-04、E2E-05。整窗核对启动时再次按开关及运行中异常退出。
// 仅用受控服务、内存租约和临时 SQLite。订阅真实 SDK 发布，验证撤销出口先于归还结果。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QLabel>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <stop_token>
#include <utility>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
namespace session = nuclearboat::tests::session;

namespace {
// 只读同一实例的可靠事件，避免将最终快照误当成中途从未发布过出口的证据。
class History {
    std::mutex mutex_;
    std::vector<contract::DesktopEvent> events_;

public:
    void append(contract::DesktopEvent event) {
        std::lock_guard lock(mutex_);
        events_.push_back(std::move(event));
    }

    std::vector<contract::DesktopEvent> after(std::uint64_t sequence) {
        std::lock_guard lock(mutex_);
        std::vector<contract::DesktopEvent> result;
        for (const auto& event : events_)
            if (event.eventSequence > sequence)
                result.push_back(event);
        return result;
    }
};

QAbstractButton* control(QWidget* window, const QString& name) {
    for (auto* controls : window->findChildren<QWidget*>("connectionControls"))
        for (auto* button : controls->findChildren<QAbstractButton*>())
            if (button->isVisible() && button->accessibleName() == name)
                return button;
    return nullptr;
}

QString feedback(QWidget* window) {
    for (auto* label : window->findChildren<QLabel*>("catalogFeedback"))
        if (label->isVisible())
            return label->text();
    return {};
}

bool noExit(const contract::DesktopSnapshot& state) {
    return state.selectedNodeId == contract::NodeId{2} && !state.connectionEnabled &&
           !state.activeNodeId && !state.runtimeGeneration && !state.connectedAtUnixMs;
}

bool restored(const contract::DesktopSnapshot& state,
              const tests::ControlledSessionRuntime& runtime, unsigned attempts) {
    return noExit(state) && state.connectionState == contract::ConnectionState::off &&
           state.proxyLeaseState == contract::ProxyLeaseState::none &&
           state.pendingRequestIds.empty() && !runtime.held.load() && !runtime.activeNode.load() &&
           !runtime.generation.load() && runtime.acquisitions.load() == attempts &&
           runtime.writes.load() == attempts * 2 && runtime.restores.load() == attempts &&
           runtime.stops.load() == attempts && runtime.guardChecks.load() == attempts;
}
} // namespace

class DesktopConnectionInterruptionsTests final : public QObject {
    Q_OBJECT

private slots:
    void connectionInterruptions_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void connectionInterruptions() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("interruptions.sqlite").toStdWString());
        const QString target = english ? "Tokyo 02" : "东京 02";
        const LocalCatalog original{{2, 2}, {{2, "127.0.0.1", 18182, target.toStdString()}}, 2};
        sdk::adapters::SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog() == LocalCatalog{});
        QCOMPARE(store.saveCatalog({"seed", {1, 1}, original.versions}, original),
                 CommitState::Committed);

        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
        VerifiedSession verified{runtime};
        QSemaphore resume;
        std::atomic_bool waiting{}, cancelled{}, timedOut{};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(path)),
            [&](const SessionStartRequest& request) {
                const auto receipt = verified.start(request);
                if (receipt && runtime.plans.load() == 1) {
                    // 模拟服务已经核实，成功回执在途。取消不得以提前结束 UI 代替实际归还。
                    std::stop_callback notice(request.stop, [&] { cancelled = true; });
                    waiting = true;
                    timedOut = !resume.tryAcquire(1, 10000);
                }
                return receipt;
            },
            {}, {}, endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
        bool released{};
        DesktopBinding binding(
            {sdk, sdk, sdk}, log,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        const auto unblock = qScopeGuard([&] { resume.release(); });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
        const auto status = [&](const QString& text, bool enabled, bool checked = false) {
            const auto* button = power();
            return button && button->isEnabled() == enabled && button->isChecked() == checked &&
                   control(window, text);
        };
        const auto capture = [&](const QString& phase) {
            QCoreApplication::processEvents();
            const QString folder = QApplication::platformName() == "windows"
                                       ? "native-connection-interruptions/"
                                       : "offscreen-connection-interruptions/";
            return tests::recordScreenshot(
                folder + (english ? "en-" : "zh-") + phase + ".png",
                window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
        };
        QTRY_VERIFY(binding.synchronized() && status(target, true));
        const auto initial = session::snapshot(sdk);
        QVERIFY(restored(initial, runtime, 0));
        const auto events = std::make_shared<History>();
        auto observer = sdk.subscribeToDesktopEvents(
            {initial.sdkInstanceId, initial.eventSequence},
            [events](contract::DesktopEvent event) { events->append(std::move(event)); });

        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(waiting.load() && status(english ? "Connecting" : "正在连接", true));
        QCOMPARE(power()->accessibleDescription(), english ? "Cancel connection" : "取消连接");
        const auto pending = session::snapshot(sdk);
        QVERIFY(noExit(pending) && pending.pendingRequestIds.size() == 1);
        const auto start = pending.pendingRequestIds.front();
        const contract::RuntimeGeneration delayed{runtime.generation.load()};
        QVERIFY(delayed.valid() && runtime.held.load());
        QVERIFY(capture("starting"));
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(cancelled.load() && status(english ? "Cancelling" : "正在取消", false));
        QVERIFY(noExit(session::snapshot(sdk)) && runtime.held.load());
        QVERIFY(capture("cancelling"));
        resume.release();
        QTRY_VERIFY(status(target, true) && feedback(window).isEmpty());
        QVERIFY(power()->accessibleDescription().isEmpty());
        const auto off = session::snapshot(sdk);
        QVERIFY(!timedOut.load() && restored(off, runtime, 1));
        QCOMPARE(runtime.request(), std::uint64_t{0});
        QTRY_VERIFY(events->after(initial.eventSequence).size() >= 2);
        unsigned starts{}, cancels{};
        for (const auto& event : events->after(initial.eventSequence)) {
            QVERIFY(!event.runtimeGeneration &&
                    event.connectionState != contract::ConnectionState::on &&
                    event.proxyLeaseState != contract::ProxyLeaseState::held);
            if (event.catalogSnapshot)
                QVERIFY(noExit(*event.catalogSnapshot));
            const auto* result = std::get_if<contract::RequestResult>(&event.payload);
            if (!result)
                continue;
            if (result->operationKind == contract::OperationKind::setConnectionEnabled) {
                QVERIFY(result->requestId == start &&
                        result->status == contract::RequestStatus::cancelled);
                ++starts;
            } else if (result->operationKind == contract::OperationKind::cancelRequest) {
                QVERIFY(result->requestId != start &&
                        result->status == contract::RequestStatus::succeeded);
                ++cancels;
            }
        }
        QCOMPARE(starts, 1u);
        QCOMPARE(cancels, 1u);
        QVERIFY(capture("cancelled"));

        auto previous = delayed;
        unsigned attempts = 1;
        for (const auto reason : {SessionExit::core, SessionExit::guard}) {
            ++attempts;
            QTest::mouseClick(power(), Qt::LeftButton);
            QTRY_VERIFY(status(target, true, true));
            const auto online = session::snapshot(sdk);
            QVERIFY(online.connectionEnabled && online.activeNodeId == contract::NodeId{2} &&
                    online.runtimeGeneration && *online.runtimeGeneration > previous &&
                    online.runtimeGeneration->value == runtime.generation.load());
            QCOMPARE(runtime.request(), std::uint64_t{2});
            // 上代退出即使晚于新一轮成功到达，也不能撤销当前出口。
            sdk.reportSessionExit(previous, reason);
            const auto unchanged = session::snapshot(sdk);
            QVERIFY(unchanged.eventSequence == online.eventSequence &&
                    unchanged.runtimeGeneration == online.runtimeGeneration && runtime.held.load());
            previous = *online.runtimeGeneration;
            sdk.reportSessionExit(previous, reason);
            const bool core = reason == SessionExit::core;
            const QString message =
                core ? (english ? "Core exited. Reconnect to continue." : "内核已退出，请重新连接")
                     : (english ? "Guard exited. Reconnect to continue."
                                : "守护进程已退出，请重新连接");
            QTRY_VERIFY(status(target, true) && feedback(window) == message);
            QVERIFY(restored(session::snapshot(sdk), runtime, attempts));
            QCOMPARE(runtime.request(), std::uint64_t{0});
            QTRY_VERIFY(events->after(online.eventSequence).size() >= 2);
            const auto pair = events->after(online.eventSequence);
            QCOMPARE(pair.size(), 2u);
            QVERIFY(pair.front().connectionState == contract::ConnectionState::fault &&
                    pair.front().proxyLeaseState == contract::ProxyLeaseState::releasing);
            QVERIFY(pair.back().connectionState == contract::ConnectionState::off &&
                    pair.back().proxyLeaseState == contract::ProxyLeaseState::none);
            contract::OperationId operation;
            for (const auto& event : pair) {
                const auto* fact = std::get_if<contract::RuntimeStateReconciled>(&event.payload);
                QVERIFY(fact && fact->error &&
                        fact->error->stage == (core ? "coreExit" : "guardExit"));
                QVERIFY(fact->operationId.valid() &&
                        (!operation.valid() || fact->operationId == operation));
                operation = fact->operationId;
                QVERIFY(event.catalogSnapshot && noExit(*event.catalogSnapshot));
            }
            QCOMPARE(node(window, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            QVERIFY(capture(core ? "core-exit" : "guard-exit"));
        }
        observer.release();
        QVERIFY(!window->close());
        QTRY_VERIFY(released);
        QVERIFY(store.readCatalog() == original);
    }
};

QTEST_MAIN(DesktopConnectionInterruptionsTests)
#include "desktop-connection-interruptions.e2e-tests.moc"
