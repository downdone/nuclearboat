// D06.3 · E2E-08、E2E-09、E2E-23 的整窗受控分支。只访问临时 SQLite，不操作实际代理。
// 验证 releaseRetry。分别延迟目录写入回执、引用复核、守护退出以及本轮关窗许可投递。
#include "../support/controlled-session-runtime.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QPointer>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <utility>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using namespace std::chrono_literals;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
namespace session = nuclearboat::tests::session;

namespace {
struct WriteGate {
    QSemaphore resume;
    std::atomic_bool waiting{}, timedOut{}, published{};
    std::atomic_uint writes{};
};

// 提交后仅在目录线程暂缓回执。决策队列、可靠发布和窗口投递均保持正常工作。
class WaitingStore final : public LocalCatalogStore {
    sdk::adapters::SqliteCatalogStore store_;
    WriteGate& gate_;

public:
    WaitingStore(const std::filesystem::path& path, WriteGate& gate) : store_(path), gate_(gate) {}
    std::optional<LocalCatalog> readCatalog() override { return store_.readCatalog(); }
    std::optional<CommitReceipt> inspectCommit(std::string_view id) const override {
        return store_.inspectCommit(id);
    }
    CommitState saveCatalog(const CatalogWrite& write, const LocalCatalog& candidate) override {
        const auto result = store_.saveCatalog(write, candidate);
        ++gate_.writes;
        gate_.waiting = true;
        gate_.timedOut = !gate_.resume.tryAcquire(1, 10000);
        gate_.waiting = false;
        return result;
    }
};

struct ObservedCommands final : contract::DesktopCommands {
    explicit ObservedCommands(contract::DesktopCommands& sink) : sink_(sink) {}
    contract::DesktopCommands& sink_;
    std::vector<contract::RequestId> retries;
    unsigned ordinaryStops{};

    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::RetryProxyRelease>(command.payload))
            retries.push_back(command.requestId);
        else if (command.isStop())
            ++ordinaryStops;
        sink_.submitCommand(std::move(command), std::move(receive));
    }
};

QAbstractButton* powerButton(QWidget* window, bool english) {
    for (auto* controls : window->findChildren<QWidget*>("connectionControls"))
        for (auto* button : controls->findChildren<QAbstractButton*>())
            if (button->isVisible() && button->accessibleName() == (english ? "Connect" : "连接"))
                return button;
    return nullptr;
}
} // namespace

class DesktopReleaseRetryTests final : public QObject {
    Q_OBJECT

    static void exercise(bool english, bool connected) {
        using Phase = DesktopLifecycle::Phase;
        using Task = DesktopLifecycle::Task;
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path =
            std::filesystem::path(directory.filePath("release.sqlite").toStdWString());
        sdk::adapters::SqliteCatalogStore store(path);
        QVERIFY(store.readCatalog() == LocalCatalog{});
        LocalCatalog expected{
            {2, 2}, {{2, "127.0.0.1", 18182, english ? "Tokyo 02" : "东京 02"}}, 2};
        QCOMPARE(store.saveCatalog({"initial", {1, 1}, expected.versions}, expected),
                 CommitState::Committed);

        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
        VerifiedSession verified(runtime);
        WriteGate gate;
        std::promise<Task> permission;
        auto approval = permission.get_future();
        std::atomic_uint notified{};
        std::atomic_bool premature{};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(std::make_unique<WaitingStore>(path, gate)),
            [&](const SessionStartRequest& request) { return verified.start(request); },
            [&](CatalogPublicationStage stage) {
                if (stage == CatalogPublicationStage::afterPublish)
                    gate.published = true;
            },
            {}, endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::worker);
        ObservedCommands commands(sdk);
        unsigned intents{}, released{};
        DesktopBinding binding(
            {commands, sdk, sdk}, log,
            [&](Task ready) {
                ++intents;
                // 收到实际 SDK 许可后再由测试线程放行宿主队列，不能仅凭服务已停自行关窗。
                sdk.beginDesktopShutdown([&, ready = std::move(ready)]() mutable {
                    if (!runtime.idle() || gate.waiting.load() ||
                        (!connected && !gate.published.load()))
                        premature = true;
                    if (++notified == 1)
                        permission.set_value(std::move(ready));
                });
            },
            [&] { ++released; });
        const auto unblock = qScopeGuard([&] { gate.resume.release(); });
        binding.show();
        QPointer<QWidget> window = binding.window();
        window->resize(996, 662);
        QTRY_VERIFY(binding.synchronized() && node(window, 0).isValid());
        const auto initial = session::snapshot(sdk);
        const auto retry = [&] { return window->findChild<QToolButton*>("retryProxyRelease"); };
        const auto waiting = [&](bool failure) {
            if (!window || !window->isVisible() || binding.phase() != Phase::Waiting || released)
                return false;
            auto* status = window->findChild<QWidget*>("shutdownStatus");
            auto* message = window->findChild<QLabel*>("shutdownMessage");
            if (!status || !status->isVisible() || !message || !message->isVisible())
                return false;
            if (!failure)
                return message->text() == (english ? "Closing safely" : "正在安全退出") &&
                       (!retry() || !retry()->isVisible());
            return message->text() ==
                       (english ? "System proxy restoration unconfirmed." : "系统代理恢复未确认") &&
                   retry() && retry()->isVisible() && retry()->isEnabled() &&
                   retry()->accessibleName() == (english ? "Retry" : "重试");
        };
        const auto capture = [&](const QString& phase) {
            QCoreApplication::processEvents();
            const QString folder = QApplication::platformName() == "windows"
                                       ? "native-release-retry/"
                                       : "offscreen-release-retry/";
            return tests::recordScreenshot(
                folder + (english ? "en-" : "zh-") + phase + ".png",
                window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
        };
        QElapsedTimer clock;
        qint64 connectMs = -1;
        if (connected) {
            QTRY_VERIFY(powerButton(window, english) && powerButton(window, english)->isEnabled());
            clock.start();
            QTest::mouseClick(powerButton(window, english), Qt::LeftButton);
            QTRY_VERIFY(powerButton(window, english) && powerButton(window, english)->isChecked());
            connectMs = clock.elapsed();
            QCOMPARE(runtime.request(), std::uint64_t{2});
            runtime.reappearAtInspection = true;
            runtime.guardAlive = true;
        } else {
            const contract::SetNodeFavorite favorite{
                contract::NodeId{2}, true, initial.catalogRevision, initial.runtimeRevision};
            QVERIFY(session::submit(sdk, {initial.sdkInstanceId, contract::RequestId{90}, favorite})
                        .accepted());
            QTRY_VERIFY(gate.waiting.load());
            expected.nodes.front().favorite = true;
            ++expected.versions.catalogRevision;
        }
        clock.start();
        QVERIFY(!window->close());
        QCOMPARE(intents, 1u);
        if (!connected) {
            QTRY_VERIFY(waiting(false));
            QVERIFY(!notified.load() && !gate.published.load() && runtime.idle());
            QVERIFY(capture("write-pending"));
            gate.resume.release();
        } else {
            QTRY_VERIFY(waiting(true));
            QVERIFY(!notified.load() && runtime.endpointReferenced.load() && !runtime.held.load());
            QCOMPARE(runtime.writes.load(), 2u);
            QCOMPARE(runtime.returnChecks.load(), 1u);
            QCOMPARE(runtime.permitDeliveries.load(), 0u);
            QCOMPARE(runtime.stops.load(), 0u);
            QCOMPARE(runtime.liveServices.load(), 1u);
            QCOMPARE(runtime.liveGuards.load(), 1u);
            const auto fault = session::snapshot(sdk);
            QVERIFY(fault.connectionState == contract::ConnectionState::fault &&
                    fault.proxyLeaseState == contract::ProxyLeaseState::unknown);
            QVERIFY(capture("reference-returned"));

            runtime.endpointReferenced = false;
            QTest::mouseClick(retry(), Qt::LeftButton);
            QTRY_VERIFY(runtime.guardChecks.load() == 1 && waiting(true));
            QCOMPARE(commands.retries.size(), 1u);
            const auto first =
                session::result(sdk, initial.sdkInstanceId, commands.retries.front().value);
            QVERIFY(first.status == contract::RequestStatus::failed && !first.targetNodeId);
            QVERIFY(!notified.load() && !runtime.endpointReferenced.load());
            QCOMPARE(runtime.returnChecks.load(), 2u);
            QCOMPARE(runtime.permitDeliveries.load(), 1u);
            QCOMPARE(runtime.stops.load(), 1u);
            QCOMPARE(runtime.liveServices.load(), 0u);
            QCOMPARE(runtime.liveGuards.load(), 1u);
            QCOMPARE(runtime.writes.load(), 2u);
            QVERIFY(capture("guard-wait"));

            runtime.guardAlive = false;
            retry()->setFocus();
            QTRY_COMPARE(window->focusWidget(), retry());
            QTest::keyClick(retry(), Qt::Key_Space);
        }
        QTRY_VERIFY(approval.wait_for(0ms) == std::future_status::ready);
        const auto releaseMs = clock.elapsed();
        QVERIFY(!premature.load() && !gate.timedOut.load() && runtime.idle());
        QTRY_VERIFY(waiting(false));
        QCOMPARE(intents, 1u);
        QCOMPARE(commands.ordinaryStops, 0u);
        QCOMPARE(commands.retries.size(), connected ? 2u : 0u);
        QCOMPARE(gate.writes.load(), connected ? 0u : 1u);
        QCOMPARE(runtime.restores.load(), connected ? 2u : 0u);
        QCOMPARE(runtime.returnChecks.load(), connected ? 2u : 0u);
        QCOMPARE(runtime.permitDeliveries.load(), connected ? 1u : 0u);
        QCOMPARE(runtime.stops.load(), connected ? 1u : 0u);
        QCOMPARE(runtime.guardChecks.load(), connected ? 2u : 0u);
        QCOMPARE(runtime.writes.load(), connected ? 2u : 0u);
        if (connected) {
            QVERIFY(commands.retries.front() != commands.retries.back());
            const auto final =
                session::result(sdk, initial.sdkInstanceId, commands.retries.back().value);
            QVERIFY(final.status == contract::RequestStatus::succeeded && !final.targetNodeId);
            QVERIFY(capture("release-ready"));
        }
        auto ready = approval.get();
        QVERIFY(ready);
        ready();
        ready();
        QTRY_VERIFY(released == 1 && binding.phase() == Phase::Released);
        QTRY_VERIFY(!window || !window->isVisible());
        QCOMPARE(notified.load(), 1u);
        QCOMPARE(released, 1u);
        QVERIFY(store.readCatalog() == expected);
        qInfo() << "D06.3" << (connected ? "retry" : "no-process") << "connect_ms" << connectMs
                << "close_to_ready_ms" << releaseMs << "close_to_hidden_ms" << clock.elapsed()
                << "services" << runtime.liveServices.load() << "guards"
                << runtime.liveGuards.load() << "lease" << runtime.held.load() << "references"
                << runtime.endpointReferenced.load() << "pending_write" << gate.waiting.load()
                << "permits" << runtime.permitDeliveries.load();
    }

private slots:
    void releaseRetry_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void releaseRetry() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        exercise(english, false);
        if (!QTest::currentTestFailed())
            exercise(english, true);
    }
};

QTEST_MAIN(DesktopReleaseRetryTests)
#include "desktop-release-retry.e2e-tests.moc"
