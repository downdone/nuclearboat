// D07.4 · connectionRates。双语详情使用真实 SDK、临时目录与受控累计计数。
// 高频样本不得推进可靠序号。唤醒只统计测试源实际采样次数，不代表系统线程或网络活动。
#include "../support/controlled-session-runtime.hpp"
#include "../support/controlled-traffic-source.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/desktop-screenshot.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "sqlite-catalog-store.hpp"

#include <QApplication>
#include <QLabel>
#include <QPointer>
#include <QTemporaryDir>
#include <QtTest/QTest>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <memory>
#include <utility>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
namespace session = nuclearboat::tests::session;

namespace {
// 转发同一窗口的订阅。额外订阅会改变采样需求，无法验证离开详情后是否真正停止。
struct ObservedEvents final : contract::DesktopEvents {
    explicit ObservedEvents(contract::DesktopEvents& sink) : delegate(sink) {}
    contract::DesktopEvents& delegate;
    struct Counts {
        std::atomic_uint samples{}, unknown{};
    };
    std::shared_ptr<Counts> counts = std::make_shared<Counts>();

    contract::Subscription
    subscribeToDesktopEvents(contract::SubscribeToDesktopEvents request,
                             std::function<void(contract::DesktopEvent)> receive) override {
        return delegate.subscribeToDesktopEvents(request, std::move(receive));
    }

    contract::Subscription
    subscribeToTelemetry(contract::SubscribeToTelemetry request,
                         std::function<void(contract::ConnectionRateSample)> receive) override {
        return delegate.subscribeToTelemetry(
            request,
            [state = counts, receive = std::move(receive)](contract::ConnectionRateSample sample) {
                if (!sample.rates)
                    ++state->unknown;
                ++state->samples;
                receive(std::move(sample));
            });
    }
};

QAbstractButton* connectionButton(QWidget* window, const QString& name) {
    for (auto* controls : window->findChildren<QWidget*>("connectionControls"))
        for (auto* button : controls->findChildren<QAbstractButton*>())
            if (button->isVisible() && button->accessibleName() == name)
                return button;
    return nullptr;
}

bool displayed(const QString& text) {
    auto* dialog = QApplication::activeModalWidget();
    if (!dialog || dialog->objectName() != "connectionDetails")
        return false;
    auto* rates = dialog->findChild<QLabel*>("connectionRates");
    if (!rates || rates->text() != text)
        return false;
    if (text.isEmpty())
        return !rates->isVisible();
    return rates->isVisible() &&
           rates->fontMetrics().horizontalAdvance(text) <= rates->contentsRect().width();
}

bool capture(QWidget* widget, bool english, const QString& phase) {
    const QPointer<QWidget> target(widget);
    QCoreApplication::processEvents();
    if (!target || !target->isVisible())
        return false;
    const QString folder = QApplication::platformName() == "windows"
                               ? "native-connection-rates/"
                               : "offscreen-connection-rates/";
    return tests::recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                                   target->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}

bool stopped(const contract::DesktopSnapshot& before, const contract::DesktopSnapshot& after) {
    return after.sdkInstanceId == before.sdkInstanceId &&
           after.eventSequence == before.eventSequence + 1 && !after.connectionEnabled &&
           after.connectionState == contract::ConnectionState::off &&
           after.proxyLeaseState == contract::ProxyLeaseState::none && !after.runtimeGeneration &&
           !after.activeNodeId && after.selectedNodeId == before.selectedNodeId &&
           after.pendingRequestIds.empty() &&
           std::ranges::count_if(after.recentRequestResults, [&](const auto& result) {
               return result.eventSequence == after.eventSequence && result.validTerminal() &&
                      result.operationKind == contract::OperationKind::setConnectionEnabled &&
                      result.status == contract::RequestStatus::succeeded && !result.targetNodeId;
           }) == 1;
}
} // namespace

class DesktopConnectionRatesTests final : public QObject {
    Q_OBJECT

private slots:
    void connectionRates_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void connectionRates() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("rates.sqlite").toStdWString());
        const QString name = english ? "Tokyo 02" : "东京 02";
        const LocalCatalog original{{2, 2}, {{2, "127.0.0.1", 18182, name.toStdString()}}, 2};
        sdk::adapters::SqliteCatalogStore reader(path);
        QVERIFY(reader.readCatalog() == LocalCatalog{});
        QCOMPARE(reader.saveCatalog({"seed", {1, 1}, original.versions}, original),
                 CommitState::Committed);

        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
        VerifiedSession verified{runtime};
        auto source = std::make_shared<tests::ControlledTrafficSource>();
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(path)),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
            endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::immediate, source);
        ObservedEvents events(sdk);
        bool released{};
        DesktopBinding binding(
            {sdk, sdk, events}, log,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        QTRY_VERIFY(binding.synchronized() && node(window, 0).isValid());
        const auto power = [&] { return connectionButton(window, english ? "Connect" : "连接"); };
        const auto ready = [&](bool on) {
            return power() && power()->isEnabled() && power()->isChecked() == on &&
                   connectionButton(window, name);
        };
        const auto open = [&] {
            QTRY_VERIFY(ready(true) && connectionButton(window, name)->isEnabled());
            QTest::mouseClick(connectionButton(window, name), Qt::LeftButton);
            QTRY_VERIFY(displayed({}) && source->active.load() == 1);
        };
        const auto advance = [&](TimedTrafficSample sample, const QString& expected) {
            const auto total = events.counts->samples.load();
            const auto unknown = events.counts->unknown.load();
            QCOMPARE(source->push(sample), 1u);
            QTRY_COMPARE(events.counts->samples.load(), total + 1);
            QCOMPARE(events.counts->unknown.load(), unknown + (expected.isEmpty() ? 1u : 0u));
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            QTRY_VERIFY(displayed(expected));
        };

        QTRY_VERIFY(ready(false));
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(true));
        const auto first = session::snapshot(sdk);
        QVERIFY(first.runtimeGeneration && first.activeNodeId == contract::NodeId{2});
        const auto g = first.runtimeGeneration->value;
        QCOMPARE(source->subscriptions.load(), 0u);
        QCOMPARE(source->push({g, 1, 100, 500, 1000}), 0u);
        const auto before = source->wakeups.load();
        QCOMPARE(before, 0u);
        open();
        if (QTest::currentTestFailed())
            return;
        const auto late = source->snapshot();
        QVERIFY(late);
        advance({g, 1, 100, 500, 1000}, {});
        QVERIFY(capture(QApplication::activeModalWidget(), english, "unknown"));
        advance({g, 2, 256100, 4960500, 3000}, english ? "Download 2.48 MB/s · Upload 128 KB/s"
                                                       : "下载 2.48 MB/s · 上传 128 KB/s");
        QVERIFY(capture(QApplication::activeModalWidget(), english, "active"));

        // 仅上传回退也须同时撤销两项。新基准按半秒间隔换算，不能假定每次恰隔一秒。
        advance({g, 3, 10, 4961000, 3500}, {});
        advance({g, 4, 260, 4961750, 4000},
                english ? "Download 1.5 KB/s · Upload 500 B/s" : "下载 1.5 KB/s · 上传 500 B/s");
        QVERIFY(capture(QApplication::activeModalWidget(), english, "rebuilt"));

        // 明确断流不含可信计数。下一份只建基准，再收到相同计数才能显示真零。
        advance({g, 5, 0, 0, 4500, true}, {});
        advance({g, 6, 8000, 10000, 5000}, {});
        advance({g, 7, 8000, 10000, 6000},
                english ? "Download 0 B/s · Upload 0 B/s" : "下载 0 B/s · 上传 0 B/s");
        QVERIFY(capture(QApplication::activeModalWidget(), english, "idle"));
        advance({g, 9, 1000000, 2000000, 8000}, {});
        advance({g, 10, 1002000, 2008000, 9000},
                english ? "Download 8 KB/s · Upload 2 KB/s" : "下载 8 KB/s · 上传 2 KB/s");
        const auto during = source->wakeups.load();
        QCOMPARE(during, 9u);
        QCOMPARE(source->subscriptions.load(), 1u);
        QCOMPARE(session::snapshot(sdk).eventSequence, first.eventSequence);
        QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
        QTRY_VERIFY(!QApplication::activeModalWidget() && ready(true) && !source->active.load());
        QCOMPARE(source->releases.load(), 1u);
        QCOMPARE(source->push({g, 11, 2000000, 4000000, 10000}), 0u);
        const auto after = source->wakeups.load();
        QCOMPARE(after, during);
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(false) && runtime.idle());
        QVERIFY(stopped(first, session::snapshot(sdk)));

        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(true));
        const auto second = session::snapshot(sdk);
        QVERIFY(second.runtimeGeneration && second.runtimeGeneration != first.runtimeGeneration);
        const auto next = second.runtimeGeneration->value;
        open();
        if (QTest::currentTestFailed())
            return;
        const auto current = source->snapshot();
        QVERIFY(current);
        advance({next, 1, 1000, 3000, 1000}, {});
        // 分别模拟旧句柄已排队的回调，以及新句柄收到不属于本代的计数。
        late({g, 11, 2000000, 4000000, 10000});
        current({g, 11, 2000000, 4000000, 10000});
        QCOMPARE(events.counts->samples.load(), 10u);
        advance({next, 2, 49000, 99000, 2000},
                english ? "Download 96 KB/s · Upload 48 KB/s" : "下载 96 KB/s · 上传 48 KB/s");
        QVERIFY(capture(QApplication::activeModalWidget(), english, "restarted"));
        QCOMPARE(session::snapshot(sdk).eventSequence, second.eventSequence);
        QVERIFY(session::submit(sdk, session::stop(second.sdkInstanceId, 91)).accepted());
        QTRY_VERIFY(!QApplication::activeModalWidget() && ready(false) && runtime.idle() &&
                    !source->active.load());
        const auto off = session::snapshot(sdk);
        QVERIFY(stopped(second, off));
        const auto terminal = session::result(sdk, second.sdkInstanceId, 91);
        QVERIFY(terminal.status == contract::RequestStatus::succeeded &&
                terminal.eventSequence == off.eventSequence);
        QCOMPARE(source->push({next, 3, 50000, 100000, 3000}), 0u);
        QCOMPARE(source->subscriptions.load(), 2u);
        QCOMPARE(source->releases.load(), 2u);
        QCOMPARE(source->wakeups.load(), 11u);
        QCOMPARE(source->deliveries.load(), 11u);
        QCOMPARE(events.counts->samples.load(), 11u);
        QCOMPARE(events.counts->unknown.load(), 6u);
        QCOMPARE(runtime.stops.load(), 2u);
        QVERIFY(capture(window, english, "disconnected"));
        qInfo() << "D07.4" << "wakeups_before" << before << "wakeups_open" << during
                << "wakeups_after" << after << "wakeups_total" << source->wakeups.load()
                << "subscriptions" << source->subscriptions.load() << "releases"
                << source->releases.load() << "unknown" << events.counts->unknown.load() << "stops"
                << runtime.stops.load();
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle());
        QVERIFY(reader.readCatalog() == original);
    }
};

QTEST_MAIN(DesktopConnectionRatesTests)
#include "desktop-connection-rates.e2e-tests.moc"
