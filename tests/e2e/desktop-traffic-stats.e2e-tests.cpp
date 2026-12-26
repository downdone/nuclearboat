// D27.1 · DATA-04、HOME-04。trafficBuckets 验证小时统计不依赖详情，离页和断开各释放自己的需求。
// D27.2 · trafficCharts 通过数据页核对时区、分桶、总数、迟到查询和冷启动。
// 真实 SQLite 仅使用临时文件，累计流量、UTC 小时时钟和会话均受控。
#include "../support/controlled-session-runtime.hpp"
#include "../support/controlled-traffic-source.hpp"
#include "../support/desktop-node-editor.hpp"
#include "../support/session-commands.hpp"
#include "desktop-binding.hpp"
#include "desktop-routing-actions.hpp"
#include "hourly-traffic-history.hpp"
#include "sqlite-catalog-store.hpp"
#include "sqlite-traffic-store.hpp"

#include <QDate>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QTest>

#include <atomic>
#include <filesystem>
#include <memory>
#include <vector>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::sdk::application;
using tests::nodeEditor::action;
using tests::nodeEditor::endpointPreferences;
using tests::nodeEditor::node;
using tests::routingActions::capture;
using tests::routingActions::control;
using tests::routingActions::routing;
namespace session = nuclearboat::tests::session;

namespace {
bool displayed(const QString& text) {
    auto* dialog = QApplication::activeModalWidget();
    if (!dialog || dialog->objectName() != "connectionDetails")
        return false;
    auto* rates = dialog->findChild<QLabel*>("connectionRates");
    return rates && rates->text() == text && rates->isVisible() == !text.isEmpty();
}

// 仅暂停真实读取的返回，保证切换范围和离页都发生在旧查询尚未完成时。
struct ChartStore final : TrafficStore {
    explicit ChartStore(const std::filesystem::path& path) : database(path) {}
    sdk::adapters::SqliteTrafficStore database;
    QSemaphore proceed;
    std::atomic_bool holdNext{}, waiting{}, timedOut{};
    std::atomic_uint reads{};

    std::optional<std::uint64_t> beginStream() override { return database.beginStream(); }
    bool accumulate(const TrafficWrite& write) override { return database.accumulate(write); }
    std::optional<std::vector<TrafficHour>> readHours(std::uint64_t first,
                                                      std::uint64_t end) override {
        auto rows = database.readHours(first, end);
        ++reads;
        if (holdNext.exchange(false)) {
            waiting = true;
            if (!proceed.tryAcquire(1, 10000))
                timedOut = true;
            waiting = false;
        }
        return rows;
    }
};

QWidget* visibleStats(QWidget* window) {
    for (auto* page : window->findChildren<QWidget*>("trafficStats"))
        if (page->isVisible())
            return page;
    return nullptr;
}

bool rangeSelected(QWidget* page, bool week, bool english) {
    if (!page)
        return false;
    auto* today = page->findChild<QToolButton*>("trafficToday");
    auto* seven = page->findChild<QToolButton*>("trafficWeek");
    return today && seven && today->isVisible() && seven->isVisible() &&
           today->text() == (english ? "Today" : "今日") &&
           seven->text() == (english ? "Last 7 days" : "近 7 天") && today->isChecked() == !week &&
           seven->isChecked() == week;
}

bool reading(QWidget* page, bool week, bool english) {
    if (!rangeSelected(page, week, english))
        return false;
    auto* status = page->findChild<QLabel*>("trafficStatus");
    return status && status->isVisible() && status->text() == (english ? "Loading" : "读取中") &&
           !page->findChild<QWidget*>("trafficChart") &&
           !page->findChild<QLabel*>("trafficUpload") &&
           !page->findChild<QLabel*>("trafficDownload");
}

void checkChart(QWidget* page, bool week, bool english) {
    QVERIFY(rangeSelected(page, week, english));
    auto* chart = page->findChild<QWidget*>("trafficChart");
    auto* zone = page->findChild<QLabel*>("trafficZone");
    auto* dates = page->findChild<QLabel*>("trafficDates");
    auto* selection = page->findChild<QLabel*>("trafficSelection");
    auto* status = page->findChild<QLabel*>("trafficStatus");
    auto* upload = page->findChild<QLabel*>("trafficUpload");
    auto* download = page->findChild<QLabel*>("trafficDownload");
    QVERIFY(chart && chart->isVisible() && zone && zone->isVisible() && status &&
            status->isVisible());
    QVERIFY(upload && upload->isVisible() && download && download->isVisible());
    QVERIFY(dates && dates->isVisible() && selection && selection->isVisible());
    QCOMPARE(dates->text(), week ? "2026-12-20 – 2026-12-26" : "2026-12-26");
    QCOMPARE(zone->text(), "UTC+8");
    const QString gap = english ? "Gap" : "缺口";
    QCOMPARE(status->text(), gap);
    const auto up = [english](int bytes) {
        return QString(english ? "Upload %1 B" : "上传 %1 B").arg(bytes);
    };
    const auto down = [english](int bytes) {
        return QString(english ? "Download %1 B" : "下载 %1 B").arg(bytes);
    };
    QCOMPARE(upload->accessibleName(), up(week ? 600 : 300));
    QCOMPARE(download->accessibleName(), down(week ? 900 : 600));
    QCOMPARE(upload->text(), upload->accessibleName());
    QCOMPARE(download->text(), download->accessibleName());

    // 预期按当地日期和小时独立列出，避免用被测聚合器重算。
    const auto measured = [&](int sent, int received) { return up(sent) + " · " + down(received); };
    const QString missing = english ? "No data" : "无数据";
    QStringList points;
    if (week) {
        points = {measured(70, 110),
                  missing,
                  measured(0, 0),
                  gap,
                  measured(40, 120) + " · " + gap,
                  measured(190, 70),
                  measured(300, 600) + " · " + gap};
    } else {
        points = QStringList(24, missing);
        points[0] = measured(12, 45);
        points[3] = measured(0, 0);
        points[4] = gap;
        points[7] = measured(18, 15);
        points[11] = measured(90, 240);
        points[18] = measured(180, 300);
    }
    chart->setFocus();
    for (int i = 0; i < points.size(); ++i) {
        const auto label = week ? QDate(2026, 12, 20).addDays(i).toString(Qt::ISODate)
                                : QString("%1:00").arg(i, 2, 10, QChar('0'));
        auto* point = chart->findChild<QWidget*>(QString("trafficBucket%1").arg(i));
        QVERIFY(point && point->isVisible());
        QCOMPARE(point->accessibleName(), label + " · " + points[i]);
        QTest::keyClick(chart, i ? Qt::Key_Right : Qt::Key_Home);
        QCOMPARE(selection->text(), point->accessibleName());
        QCOMPARE(chart->accessibleDescription(), point->accessibleName());
    }
    if (!week)
        QTest::mouseClick(chart->findChild<QWidget*>("trafficBucket18"), Qt::LeftButton);
    QVERIFY(!chart->findChild<QWidget*>(QString("trafficBucket%1").arg(points.size())));
}
} // namespace

class DesktopTrafficStatsTests final : public QObject {
    Q_OBJECT

private slots:
    void trafficBuckets_data() {
        QTest::addColumn<bool>("english");
        QTest::newRow("en") << true;
        QTest::newRow("zh") << false;
    }

    void trafficBuckets() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto db = std::filesystem::path(directory.filePath("catalog.sqlite").toStdWString());
        const auto path = std::filesystem::path(directory.filePath("hours.sqlite").toStdWString());
        const LocalCatalog original{{2, 2}, {{2, "edge.invalid", 8080, "Edge 01"}}, 2};
        sdk::adapters::SqliteCatalogStore catalog(db);
        QVERIFY(catalog.readCatalog() == LocalCatalog{});
        QCOMPARE(catalog.saveCatalog({"seed", {1, 1}, original.versions}, original),
                 CommitState::Committed);
        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-traffic-stats/"
                                   : "offscreen-traffic-stats/";
        constexpr std::uint64_t hour = 500000;
        constexpr std::uint64_t hourMs = 3600000;
        std::atomic_uint64_t now{hour * hourMs + 1000};
        auto store = std::make_shared<sdk::adapters::SqliteTrafficStore>(path);
        auto history = std::make_shared<HourlyTrafficHistory>(store, [&] { return now.load(); });
        auto source = std::make_shared<tests::ControlledTrafficSource>();
        foundation::DiagnosticBuffer log(8);
        tests::ControlledSessionRuntime runtime;
        VerifiedSession verified{runtime};
        DesktopRequests sdk(
            [&] { return verified.stop(); },
            std::make_unique<OfflineCatalog>(
                std::make_unique<sdk::adapters::SqliteCatalogStore>(db)),
            [&](const SessionStartRequest& request) { return verified.start(request); }, {}, {},
            endpointPreferences(english, ProbeMethod::Tcp), SessionExecution::immediate, source, {},
            {}, {}, {}, history);
        bool released{};
        DesktopBinding binding(
            {sdk, sdk, sdk}, log,
            [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
            [&] { released = true; });
        binding.show();
        auto* window = binding.window();
        window->resize(996, 662);
        window->activateWindow();
        QTRY_VERIFY(binding.synchronized() && node(window, 0).isValid());
        const auto power = [&] { return control(window, english ? "Connect" : "连接"); };
        const auto ready = [&](bool connected) {
            auto* target = control(window, "Edge 01");
            return !QApplication::activeModalWidget() && power() && power()->isEnabled() &&
                   power()->isChecked() == connected && target && target->isEnabled() == connected;
        };
        const auto open = [&] {
            QTest::mouseClick(control(window, "Edge 01"), Qt::LeftButton);
            QTRY_VERIFY(displayed({}) && source->active.load() == 2);
        };
        const auto details = [&](const QString& phase) {
            return capture(QApplication::activeModalWidget(), english, phase, folder);
        };
        std::vector<TrafficHour> expected;
        const auto persisted = [&] { return store->readHours(hour, hour + 5) == expected; };
        QTRY_VERIFY(ready(false));
        QCOMPARE(source->subscriptions.load(), 0u);
        QCOMPARE(source->wakeups.load(), 0u);
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(true) && source->active.load() == 1);
        const auto first = session::snapshot(sdk);
        QVERIFY(first.runtimeGeneration && first.activeNodeId == contract::NodeId{2});
        const auto g = first.runtimeGeneration->value;
        const auto late = source->snapshot();
        QVERIFY(late);
        // 未进详情也要采集。基准不写入，重复序号不能再次计入。
        QCOMPARE(source->push({g, 1, 100, 300, 1000}), 1u);
        QVERIFY(persisted());
        QCOMPARE(source->push({g, 2, 150, 370, 2000}), 1u);
        expected.push_back({hour, 50, 70, false, true});
        QVERIFY(persisted());
        QCOMPARE(source->push({g, 2, 150, 370, 2000}), 1u);
        QVERIFY(persisted() && capture(window, english, "collecting", folder));

        // 首个双投样本只为详情建立基准，统计继续已有差分。同一份流量只累计一次。
        open();
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(source->push({g, 3, 200, 400, 3000}), 2u);
        expected.back() = {hour, 100, 100, false, true};
        QVERIFY(persisted() && displayed({}));
        QCOMPARE(source->push({g, 4, 1200, 2400, 4000}), 2u);
        expected.back() = {hour, 1100, 2100, false, true};
        QTRY_VERIFY(
            displayed(english ? "Download 2 KB/s · Upload 1 KB/s" : "下载 2 KB/s · 上传 1 KB/s"));
        QVERIFY(persisted() && details("rates"));

        // 分开控制入桶时钟与样本单调时钟。先保留缺口小时，再记录有测量的真实零。
        now = (hour + 1) * hourMs;
        QCOMPARE(source->push({g, 5, 0, 0, 5000, true}), 2u);
        expected.push_back({hour + 1, 0, 0, true, false});
        QTRY_VERIFY(displayed({}));
        QVERIFY(persisted() && details("gap"));
        QCOMPARE(source->push({g, 6, 9000, 11000, 6000}), 2u);
        QVERIFY(persisted() && displayed({}));
        now = (hour + 2) * hourMs;
        QCOMPARE(source->push({g, 7, 9000, 11000, 7000}), 2u);
        expected.push_back({hour + 2, 0, 0, false, true});
        QTRY_VERIFY(
            displayed(english ? "Download 0 B/s · Upload 0 B/s" : "下载 0 B/s · 上传 0 B/s"));
        QVERIFY(persisted() && details("zero"));
        QCOMPARE(source->wakeups.load(), 8u);
        QCOMPARE(source->deliveries.load(), 13u);
        QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
        QTRY_VERIFY(ready(true) && source->active.load() == 1);
        QCOMPARE(source->releases.load(), 1u);
        QCOMPARE(source->push({g, 8, 9040, 11080, 8000}), 1u);
        expected.back() = {hour + 2, 40, 80, false, true};
        QVERIFY(persisted() && capture(window, english, "after-details", folder));

        // 只有上传累计值回退时也不能计入另一方向的跨基准差额。
        now = (hour + 3) * hourMs;
        QCOMPARE(source->push({g, 9, 10, 11200, 9000}), 1u);
        expected.push_back({hour + 3, 0, 0, true, false});
        QVERIFY(persisted());
        QCOMPARE(source->push({g, 10, 19, 11214, 10000}), 1u);
        expected.back() = {hour + 3, 9, 14, true, true};
        QVERIFY(persisted());
        QCOMPARE(session::snapshot(sdk).eventSequence, first.eventSequence);
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(false) && runtime.idle() && !source->active.load());
        QCOMPARE(source->releases.load(), 2u);
        QCOMPARE(source->push({g, 11, 90000, 90000, 11000}), 0u);
        late({g, 11, 90000, 90000, 11000});
        QCOMPARE(source->wakeups.load(), 11u);
        QVERIFY(persisted());

        // 新代从序号 1 重新建基准。两项需求同时在场时由 SDK 断开，可靠终态仍须到达窗口。
        now = (hour + 4) * hourMs;
        QTest::mouseClick(power(), Qt::LeftButton);
        QTRY_VERIFY(ready(true) && source->active.load() == 1);
        const auto second = session::snapshot(sdk);
        QVERIFY(second.runtimeGeneration && *second.runtimeGeneration > *first.runtimeGeneration);
        const auto next = second.runtimeGeneration->value;
        QCOMPARE(source->push({next, 1, 100, 300, 1000}), 1u);
        QVERIFY(persisted());
        QCOMPARE(source->push({next, 2, 150, 370, 2000}), 1u);
        expected.push_back({hour + 4, 50, 70, false, true});
        QVERIFY(persisted());
        open();
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(source->push({next, 3, 200, 400, 3000}), 2u);
        QCOMPARE(source->push({next, 4, 300, 620, 4000}), 2u);
        expected.back() = {hour + 4, 200, 320, false, true};
        QTRY_VERIFY(displayed(english ? "Download 220 B/s · Upload 100 B/s"
                                      : "下载 220 B/s · 上传 100 B/s"));
        QVERIFY(persisted() && details("reconnected"));
        QVERIFY(session::submit(sdk, session::stop(second.sdkInstanceId, 91)).accepted());
        QTRY_VERIFY(ready(false) && runtime.idle() && !source->active.load());
        const auto off = session::snapshot(sdk);
        const auto result = session::result(sdk, second.sdkInstanceId, 91);
        QVERIFY(result.validTerminal() && result.status == contract::RequestStatus::succeeded &&
                result.eventSequence == off.eventSequence &&
                off.eventSequence == second.eventSequence + 1 && !off.activeNodeId &&
                !off.runtimeGeneration && !off.connectionEnabled &&
                off.connectionState == contract::ConnectionState::off &&
                off.proxyLeaseState == contract::ProxyLeaseState::none &&
                off.selectedNodeId == first.selectedNodeId);
        QCOMPARE(source->push({next, 5, 400, 720, 5000}), 0u);
        QCOMPARE(source->subscriptions.load(), 4u);
        QCOMPARE(source->releases.load(), 4u);
        QCOMPARE(source->wakeups.load(), 15u);
        QCOMPARE(source->deliveries.load(), 22u);
        QVERIFY(persisted() && capture(window, english, "disconnected", folder));
        QVERIFY(!window->close());
        QTRY_VERIFY(released && runtime.idle() && !source->active.load());
        sdk::adapters::SqliteTrafficStore reopened(path);
        QVERIFY(reopened.readHours(hour, hour + 5) == expected &&
                catalog.readCatalog() == original);
        qInfo() << "D27.1" << "hours" << expected.size() << "wakeups" << source->wakeups.load()
                << "deliveries" << source->deliveries.load() << "subscriptions"
                << source->subscriptions.load() << "releases" << source->releases.load();
    }

    void trafficCharts_data() { trafficBuckets_data(); }

    void trafficCharts() {
        QFETCH(bool, english);
        QApplication::setQuitOnLastWindowClosed(false);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = std::filesystem::path(directory.filePath("hours.sqlite").toStdWString());
        const QString folder = QApplication::platformName() == "windows"
                                   ? "native-traffic-charts/"
                                   : "offscreen-traffic-charts/";
        constexpr std::uint64_t today = 499504; // 2026-12-26 00:00 UTC+8
        static_assert(today % 24 == 16);
        const std::vector<TrafficHour> hours{
            {today - 145, 800, 800, false, true}, // 起点前一小时
            {today - 144, 70, 110, false, true},  {today - 96, 0, 0, false, true},
            {today - 72, 0, 0, true, false},      {today - 48, 40, 120, false, true},
            {today - 47, 0, 0, true, false},      {today - 1, 190, 70, false, true},
            {today, 12, 45, false, true},         {today + 3, 0, 0, false, true},
            {today + 4, 0, 0, true, false},       {today + 7, 18, 15, false, true},
            {today + 11, 90, 240, false, true},   {today + 18, 180, 300, false, true},
            {today + 19, 700, 700, false, true}}; // 当前小时之后
        {
            sdk::adapters::SqliteTrafficStore seed(path);
            const auto stream = seed.beginStream();
            QVERIFY(stream);
            std::uint64_t sample{};
            for (const auto& hour : hours)
                QVERIFY(seed.accumulate({*stream, 1, ++sample, hour}));
        }
        contract::SdkInstanceId first{};
        for (const bool reopened : {false, true}) {
            auto store = std::make_shared<ChartStore>(path);
            auto history = std::make_shared<HourlyTrafficHistory>(
                store, [] { return (today + 18) * 3600000 + 1000; }, 8);
            foundation::DiagnosticBuffer log(8);
            DesktopRequests sdk([] { return true; }, session::catalog(), {}, {}, {},
                                endpointPreferences(english, ProbeMethod::Tcp),
                                SessionExecution::immediate, {}, {}, {}, {}, {}, history);
            bool released{};
            DesktopBinding binding(
                {sdk, sdk, sdk}, log,
                [&](DesktopLifecycle::Task ready) { sdk.beginDesktopShutdown(std::move(ready)); },
                [&] { released = true; });
            const auto unblock = qScopeGuard([&] { store->proceed.release(); });
            binding.show();
            auto* window = binding.window();
            window->resize(996, 662);
            window->activateWindow();
            const auto data = [&] { return routing(window, "dataActions"); };
            const auto page = [&] { return visibleStats(window); };
            const auto photo = [&](const QString& phase) {
                return capture(window, english, phase, folder);
            };
            const auto open = [&](bool keyboard) {
                if (!data())
                    return false;
                const auto index = data()->model()->index(8, 0);
                if (index.data().toString() != (english ? "Statistics" : "统计"))
                    return false;
                data()->scrollTo(index);
                return tests::routingActions::choose(window, 8, keyboard, "dataActions");
            };
            const auto select = [&](bool week, bool keyboard) {
                if (!page())
                    return false;
                auto* button =
                    page()->findChild<QToolButton*>(week ? "trafficWeek" : "trafficToday");
                if (!button || !button->isEnabled() || !button->isVisible())
                    return false;
                if (keyboard) {
                    button->setFocus();
                    QTest::keyClick(button, Qt::Key_Space);
                } else {
                    QTest::mouseClick(button, Qt::LeftButton);
                }
                return true;
            };
            const auto ready = [&](bool week) {
                return rangeSelected(page(), week, english) &&
                       page()->findChild<QWidget*>("trafficChart");
            };
            QTRY_VERIFY(binding.synchronized() && action(window, english ? "Data" : "数据"));
            const auto initial = session::snapshot(sdk);
            QVERIFY(initial.sdkInstanceId.valid() && initial.sdkInstanceId != first);
            first = initial.sdkInstanceId;
            QTest::mouseClick(action(window, english ? "Data" : "数据"), Qt::LeftButton);
            QTRY_VERIFY(data());
            QVERIFY(open(!reopened));
            QTRY_VERIFY(ready(false));
            checkChart(page(), false, english);
            QVERIFY(photo(reopened ? "reopened-today" : "today"));
            QVERIFY(select(true, reopened));
            QTRY_VERIFY(ready(true));
            checkChart(page(), true, english);
            QVERIFY(photo(reopened ? "reopened-week" : "week"));

            if (!reopened) {
                QVERIFY(select(false, true));
                QTRY_VERIFY(ready(false));
                store->holdNext = true;
                QVERIFY(select(true, false));
                QTRY_VERIFY(store->waiting.load() && reading(page(), true, english));
                QVERIFY(photo("switching"));
                QVERIFY(select(false, true));
                QTRY_VERIFY(reading(page(), false, english));
                store->proceed.release();
                QTRY_VERIFY(!store->waiting.load() && ready(false));
                checkChart(page(), false, english);
                QVERIFY(photo("rapid"));

                store->holdNext = true;
                QVERIFY(select(true, true));
                QTRY_VERIFY(store->waiting.load() && reading(page(), true, english));
                window->activateWindow();
                QTRY_VERIFY(window->isActiveWindow() && window->focusWidget());
                QTest::keyClick(window->focusWidget(), Qt::Key_Escape);
                QTRY_VERIFY(!page() && data() && data()->hasFocus() &&
                            data()->currentIndex().row() == 8);
                store->proceed.release();
                QTRY_VERIFY(!store->waiting.load());
                // 用同一 SDK 的后续查询越过旧读取，再检查离页后的焦点与内容。
                QCOMPARE(session::snapshot(sdk).sdkInstanceId, first);
                QCoreApplication::processEvents();
                QVERIFY(!page() && data() && data()->hasFocus() &&
                        data()->currentIndex().row() == 8);
                QVERIFY(photo("left"));
                QVERIFY(open(true));
                QTRY_VERIFY(ready(false));
                checkChart(page(), false, english);
                QVERIFY(photo("returned"));
            }
            const auto after = session::snapshot(sdk);
            QVERIFY(after.sdkInstanceId == initial.sdkInstanceId &&
                    after.eventSequence == initial.eventSequence &&
                    after.catalogRevision == initial.catalogRevision &&
                    after.runtimeRevision == initial.runtimeRevision &&
                    after.pendingRequestIds.empty());
            QVERIFY(!store->timedOut.load());
            QVERIFY(!window->close());
            QTRY_VERIFY(released);
            QVERIFY(store->database.readHours(today - 145, today + 20) == hours);
            qInfo() << "D27.2" << "reopened" << reopened << "queries" << store->reads.load();
        }
    }
};

QTEST_MAIN(DesktopTrafficStatsTests)
#include "desktop-traffic-stats.e2e-tests.moc"
