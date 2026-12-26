// U03-2、U03-3 · data　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 data.unit-tests.cpp 对应目标。
#include "data.hpp"
#include "desktop-text.hpp"
#include <QLabel>
#include <QScopeGuard>
#include <QToolButton>
#include <QTreeView>
#include <QtTest/QTest>

using namespace nuclearboat::ui::pages;

class DataPageTests final : public QObject {
    Q_OBJECT

private slots:
    void trafficChartShowsMeasuredZeroGapsAndEmptyPeriodsSeparately() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            TrafficSeries week{"2026-12-20", 8, 1200, 400, {}};
            week.points.resize(7);
            week.points[0] = {0, 0, true};
            week.points[2] = {0, 0, false, true};
            week.points[4] = {1200, 400, true, true};
            int reads{};
            StatisticsActions actions{[] {},
                                      [&](TrafficPeriod target) {
                                          QCOMPARE(target, TrafficPeriod::Today);
                                          ++reads;
                                      }};
            auto page = DataPage::statistics(TrafficPeriod::Week, StatisticsState::Available, week,
                                             actions);
            auto* body = page.body.get();
            body->resize(440, 284);
            body->show();
            auto* chart = body->findChild<QWidget*>("trafficChart");
            auto* selected = body->findChild<QToolButton*>("trafficWeek");
            auto* upload = body->findChild<QLabel*>("trafficUpload");
            auto* status = body->findChild<QLabel*>("trafficStatus");
            QVERIFY(chart && selected && selected->isChecked() && upload && status);
            QCOMPARE(body->focusProxy(), selected);
            QCOMPARE(status->text(), english ? "Gap" : "缺口");
            QCOMPARE(upload->text(), english ? "Upload 1.2 KB" : "上传 1.2 KB");
            QCOMPARE(upload->accessibleName(), english ? "Upload 1200 B" : "上传 1200 B");
            QCOMPARE(body->findChild<QLabel*>("trafficZone")->text(), "UTC+8");
            QVERIFY(chart->height() >= 105 && chart->width() <= 440);
            QTest::keyClick(chart, Qt::Key_Home);
            QCOMPARE(chart->accessibleDescription(), english
                                                         ? "2026-12-20 · Upload 0 B · Download 0 B"
                                                         : "2026-12-20 · 上传 0 B · 下载 0 B");
            QTest::keyClick(chart, Qt::Key_Right);
            QCOMPARE(chart->accessibleDescription(),
                     english ? "2026-12-21 · No data" : "2026-12-21 · 无数据");
            QTest::keyClick(chart, Qt::Key_Right);
            QCOMPARE(chart->accessibleDescription(),
                     english ? "2026-12-22 · Gap" : "2026-12-22 · 缺口");
            QTest::keyClick(chart, Qt::Key_End);
            QVERIFY(chart->accessibleDescription().startsWith("2026-12-26"));
            selected->click();
            QCOMPARE(reads, 0);
            QTest::keyClick(body->findChild<QToolButton*>("trafficToday"), Qt::Key_Space);
            QCOMPARE(reads, 1);
            TrafficSeries day{"2026-12-26", -5, 0, 0, {}};
            day.points.resize(24);
            auto missing = DataPage::statistics(TrafficPeriod::Today, StatisticsState::Available,
                                                day, actions);
            QCOMPARE(missing.body->findChild<QLabel*>("trafficStatus")->text(),
                     english ? "No data" : "暂无数据");
            QCOMPARE(missing.body->findChild<QLabel*>("trafficUpload")->text(),
                     english ? "Upload —" : "上传 —");
            QCOMPARE(missing.body->findChild<QLabel*>("trafficZone")->text(), "UTC-5");
            QCOMPARE(missing.body->findChild<QWidget*>("trafficChart")->accessibleDescription(),
                     english ? "00:00 · No data" : "00:00 · 无数据");
            day.points[23].measured = true;
            auto zero = DataPage::statistics(TrafficPeriod::Today, StatisticsState::Available, day,
                                             actions);
            QCOMPARE(zero.body->findChild<QLabel*>("trafficDownload")->text(),
                     english ? "Download 0 B" : "下载 0 B");
            QVERIFY(zero.body->findChild<QLabel*>("trafficStatus")->isHidden());
            for (auto state : {StatisticsState::Available, StatisticsState::NotCollected,
                               StatisticsState::Loading, StatisticsState::Failed}) {
                auto invalid = DataPage::statistics(TrafficPeriod::Today, state, week, actions);
                QVERIFY(!invalid.body->findChild<QWidget*>("trafficChart") &&
                        !invalid.body->findChild<QLabel*>("trafficUpload"));
            }
        }
    }

    void logPagesDistinguishUncollectedEmptyAndReadOnlyRows() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            for (auto entry : {DataEntry::ProxyLogs, DataEntry::DnsLogs}) {
                const bool dns = entry == DataEntry::DnsLogs;
                int next = 0, back = 0;
                LogPageActions actions{[&] { ++back; }, [&] { ++next; }};
                const QString result =
                    dns ? (english ? "Resolved" : "解析成功") : (english ? "Proxied" : "代理");
                auto page = DataPage::logs(entry, LogPageState::Available,
                                           {{"2026-12-26 19:05:44", result, 42}}, actions);
                auto* list = qobject_cast<QTreeView*>(page.body.get());
                QVERIFY(list && page.focusBody && page.back && !page.add && !page.save);
                QCOMPARE(list->objectName(), dns ? "dnsLogs" : "proxyLogs");
                QCOMPARE(list->accessibleName(), dns ? (english ? "DNS logs" : "DNS 日志")
                                                     : (english ? "Proxy logs" : "代理日志"));
                QCOMPARE(list->model()->rowCount(), 2);
                QCOMPARE(list->currentIndex(), list->model()->index(0, 0));
                QCOMPARE(list->currentIndex().data().toString(), result);
                QCOMPARE(list->currentIndex().data(Qt::AccessibleDescriptionRole).toString(),
                         "2026-12-26 19:05:44 · 42 ms");
                QTest::keyClick(list, Qt::Key_Return);
                QCOMPARE(next, 0);
                list->setCurrentIndex(list->model()->index(1, 0));
                QCOMPARE(list->currentIndex().data().toString(), english ? "Next page" : "下一页");
                QTest::keyClick(list, Qt::Key_Space);
                QCOMPARE(next, 1);
                page.back();
                QCOMPARE(back, 1);
                int cleared = 0;
                actions.clear = [&] { ++cleared; };
                auto granted = DataPage::logs(entry, LogPageState::Available,
                                              {{"2026-12-26 19:05:44", result, 42}}, actions);
                auto* tree = qobject_cast<QTreeView*>(granted.body.get());
                QVERIFY(tree && tree->model()->rowCount() == 3);
                const auto last = tree->model()->index(2, 0);
                QCOMPARE(last.data(Qt::AccessibleTextRole).toString(),
                         english ? "Clear logs" : "清空日志");
                tree->setCurrentIndex(last);
                QTest::keyClick(tree, Qt::Key_Return);
                QCOMPARE(cleared, 1);
                QCOMPARE(next, 1);
                for (auto state : {LogPageState::NotCollected, LogPageState::Available}) {
                    auto blank = DataPage::logs(entry, state, {}, actions);
                    auto* empty = qobject_cast<QTreeView*>(blank.body.get());
                    QVERIFY(empty && !blank.focusBody && blank.back);
                    QCOMPARE(empty->model()->rowCount(), 1);
                    const auto item = empty->model()->index(0, 0);
                    QCOMPARE(item.data().toString(), state == LogPageState::Available
                                                         ? (english ? "No logs" : "暂无日志")
                                                         : (english ? "Not collected" : "未采集"));
                    QVERIFY(!item.flags().testFlag(Qt::ItemIsEnabled));
                }
            }
        }
    }

    void clearHasItsOwnPermissionAndLosesFocusAfterCompletion() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            int opened = 0;
            for (bool enabled : {false, true, false}) {
                DataActions actions;
                actions.importDemoList = [] { QFAIL("Unexpected import"); };
                if (enabled)
                    actions.clearNodes = [&] { ++opened; };
                auto page = DataPage::build(actions, DataEntry::ClearNodes);
                auto* tree = qobject_cast<QTreeView*>(page.body.get());
                QVERIFY(tree && tree->objectName() == "dataActions");
                const auto item = tree->model()->index(7, 0);
                QCOMPARE(item.data(Qt::AccessibleTextRole).toString(),
                         english ? "Delete all nodes" : "删除所有节点");
                QCOMPARE(page.focusBody, enabled);
                QCOMPARE(item.flags().testFlag(Qt::ItemIsEnabled), enabled);
                QVERIFY(!tree->model()->index(6, 0).flags().testFlag(Qt::ItemIsEnabled));
                if (enabled)
                    QCOMPARE(tree->currentIndex(), item);
                tree->setCurrentIndex(item);
                QTest::keyClick(tree, Qt::Key_Return);
            }
            QCOMPARE(opened, 1);
        }
    }

    void exportRequiresItsOwnActionAndRestoresTheOriginalRow() {
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            int exports = 0;
            DataActions actions;
            actions.clearNodes = [] { QFAIL("Export activated deletion"); };
            actions.importDemoList = [] { QFAIL("Export activated import"); };
            for (bool enabled : {false, true}) {
                if (enabled)
                    actions.exportNodeList = [&] { ++exports; };
                auto page = DataPage::build(actions, DataEntry::ExportNodes);
                auto* list = qobject_cast<QTreeView*>(page.body.get());
                QVERIFY(list);
                const auto item = list->model()->index(6, 0);
                QCOMPARE(item.data(Qt::AccessibleTextRole).toString(),
                         english ? "Export nodes" : "导出节点");
                QCOMPARE(page.focusBody, enabled);
                QCOMPARE(item.flags().testFlag(Qt::ItemIsEnabled), enabled);
                if (enabled) {
                    QCOMPARE(list->currentIndex(), item);
                    QTest::keyClick(list, Qt::Key_Return);
                }
                QCOMPARE(exports, enabled ? 1 : 0);
            }
        }
    }

    void sampleReceiverDoesNotGrantFileImportOrDeviceAccess() {
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            int received = 0;
            for (int phase = 0; phase < 3; ++phase) {
                DataActions actions;
                actions.hasSampleReceiver = phase != 0;
                if (phase == 2)
                    actions.receiveDemoList = [&] { ++received; };
                auto page = DataPage::build(actions);
                auto* list = qobject_cast<QTreeView*>(page.body.get());
                QVERIFY(list);
                const auto sample = list->model()->index(9, 0);
                const QString expected = phase ? (english ? "Receive sample list" : "模拟接收清单")
                                               : (english ? "Device transfer" : "设备传输");
                QCOMPARE(sample.data(Qt::AccessibleTextRole).toString(), expected);
                QCOMPARE(sample.flags().testFlag(Qt::ItemIsEnabled), phase == 2);
                QVERIFY(!list->model()->index(5, 0).flags().testFlag(Qt::ItemIsEnabled));
                list->setCurrentIndex(sample);
                QTest::keyClick(list, Qt::Key_Space);
                QCOMPARE(received, phase == 2 ? 1 : 0);
            }
        }
    }

    void demoConflictSwitchesShowOnlyTheSuppliedPolicy() {
        using Choice = DemoConflictChoice;
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            for (auto choice : {Choice::Skip, Choice::Overwrite, Choice::Rename}) {
                DataActions actions;
                actions.demoConflict = choice;
                std::optional<Choice> toggled;
                actions.toggleDemoConflict = [&](Choice next) { toggled = next; };
                const auto restore = choice == Choice::Rename ? DataEntry::RenameAutomatically
                                                              : DataEntry::OverwriteProtocol;
                auto page = DataPage::build(actions, restore);
                auto* list = qobject_cast<QTreeView*>(page.body.get());
                QVERIFY(list && page.focusBody);
                QCOMPARE(list->currentIndex().row(), choice == Choice::Rename ? 4 : 3);
                for (auto target : {Choice::Overwrite, Choice::Rename}) {
                    const auto item = list->model()->index(target == Choice::Overwrite ? 3 : 4, 0);
                    const QString status = choice == target ? (english ? "On" : "开启")
                                                            : (english ? "Off" : "关闭");
                    QCOMPARE(item.data(Qt::AccessibleDescriptionRole).toString(), status);
                    list->setCurrentIndex(item);
                    QTest::keyClick(list, Qt::Key_Space);
                    QVERIFY(toggled == target);
                    QCOMPARE(item.data(Qt::AccessibleDescriptionRole).toString(), status);
                }
            }
        }
    }

    void importUsesOnlyItsOwnActionAndLeavesConflictPoliciesDisabled() {
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            int picks = 0;
            DataActions actions{};
            actions.clearNodes = [] { QFAIL("Import cannot clear the catalog"); };
            for (bool enabled : {false, true}) {
                if (enabled)
                    actions.importDemoList = [&] { ++picks; };
                auto page = DataPage::build(actions);
                auto* list = qobject_cast<QTreeView*>(page.body.get());
                QVERIFY(list);
                const auto item = list->model()->index(5, 0);
                QCOMPARE(item.data(Qt::AccessibleTextRole).toString(),
                         english ? "Import nodes…" : "导入节点…");
                QCOMPARE(item.flags().testFlag(Qt::ItemIsEnabled), enabled);
                for (int row : {3, 4, 6})
                    QVERIFY(!list->model()->index(row, 0).flags().testFlag(Qt::ItemIsEnabled));
                if (enabled) {
                    list->setCurrentIndex(item);
                    QTest::keyClick(list, Qt::Key_Return);
                }
            }
            QCOMPARE(picks, 1);
        }
    }

    void retentionRequiresAConfirmedChoiceAndNeverStartsCleanup() {
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            const QStringList labels = english ? QStringList{"Off", "24 hours", "7 days", "30 days"}
                                               : QStringList{"关闭", "24 小时", "7 天", "30 天"};
            int opened = 0;
            DataActions actions{};
            actions.openLogRetention = [&] { ++opened; };
            actions.clearNodes = [] { QFAIL("Changing retention cannot clear nodes"); };
            auto unknown = DataPage::build(actions);
            auto* initial = qobject_cast<QTreeView*>(unknown.body.get());
            QVERIFY(initial);
            const auto first = initial->model()->index(0, 0);
            QVERIFY(!first.flags().testFlag(Qt::ItemIsEnabled));
            QVERIFY(first.data(Qt::AccessibleDescriptionRole).toString().isEmpty());
            int selected = 0;
            for (const auto current : {LogRetention::Off, LogRetention::Hours24,
                                       LogRetention::Days7, LogRetention::Days30}) {
                actions.logRetention = current;
                auto root = DataPage::build(actions, DataEntry::LogRetention);
                auto* main = qobject_cast<QTreeView*>(root.body.get());
                QVERIFY(main && root.focusBody);
                QCOMPARE(main->currentIndex().row(), 0);
                QCOMPARE(main->currentIndex().data(Qt::AccessibleDescriptionRole).toString(),
                         labels[selected]);
                QTest::keyClick(main, Qt::Key_Space);
                QCOMPARE(opened, selected + 1);
                int changes = 0;
                auto page = DataPage::logRetention(
                    current, [] {},
                    [&](LogRetention choice) {
                        QCOMPARE(choice, current == LogRetention::Off ? LogRetention::Hours24
                                                                      : LogRetention::Off);
                        ++changes;
                    });
                auto* list = qobject_cast<QTreeView*>(page.body.get());
                QVERIFY(list && page.back && page.focusBody && !page.showSave);
                QCOMPARE(page.root, RootPage::Data);
                QCOMPARE(page.title, english ? "Auto-delete" : "自动删除");
                QCOMPARE(list->model()->rowCount(), 4);
                QCOMPARE(list->currentIndex().row(), selected);
                QTest::keyClick(list, Qt::Key_Return);
                QCOMPARE(changes, 0);
                list->setCurrentIndex(list->model()->index(selected ? 0 : 1, 0));
                QTest::keyClick(list, Qt::Key_Return);
                QCOMPARE(changes, 1);
                for (int row = 0; row < 4; ++row) {
                    const auto item = list->model()->index(row, 0);
                    QCOMPARE(item.data().toString(), labels[row]);
                    const auto status = item.data(Qt::AccessibleDescriptionRole).toString();
                    QCOMPARE(status, row == selected ? (english ? "Selected" : "已选中") : "");
                }
                ++selected;
            }
        }
    }

    void statistics_isReadOnlyContentWithBack() {
        int backs = 0;
        auto page = DataPage::statistics([&] { ++backs; });
        QCOMPARE(page.root, RootPage::Data);
        QCOMPARE(page.title, "统计");
        QVERIFY(page.body && page.back && !page.add && !page.save && !page.showSave);
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list);
        QCOMPARE(list->model()->rowCount(), 2);
        for (int row = 0; row < 2; ++row) {
            QVERIFY(!list->model()->index(row, 0).flags().testFlag(Qt::ItemIsEnabled));
        }
        page.back();
        QCOMPARE(backs, 1);
    }

    void deleteAll_usesSeparateAction() {
        int calls = 0;
        DataActions actions{};
        actions.clearNodes = [&] { ++calls; };
        auto page = DataPage::build(actions, DataEntry::ClearNodes);
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list);
        const auto matches = list->model()->match(list->model()->index(0, 0), Qt::DisplayRole,
                                                  QString("删除所有节点"), 1, Qt::MatchExactly);
        QCOMPARE(matches.size(), 1);
        QVERIFY(page.focusBody);
        QCOMPARE(list->currentIndex(), matches.front());
        QCOMPARE(matches.front().row(), 7);
        QCOMPARE(calls, 0);
        QTest::keyClick(list, Qt::Key_Return);
        QCOMPARE(calls, 1);
        auto locked = DataPage::build({}, DataEntry::ClearNodes);
        auto* lockedList = qobject_cast<QTreeView*>(locked.body.get());
        QVERIFY(lockedList && !locked.focusBody);
        QVERIFY(!lockedList->model()->index(7, 0).flags().testFlag(Qt::ItemIsEnabled));
    }

    void activate_onlyForRequestedEntry() {
        int calls = 0;
        DataActions actions{};
        actions.dnsLogs = [&] { ++calls; };
        auto page = DataPage::build(actions);
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list);
        QCOMPARE(calls, 0);
        const auto matches = list->model()->match(list->model()->index(0, 0), Qt::DisplayRole,
                                                  QString("DNS"), 1, Qt::MatchExactly);
        QCOMPARE(matches.size(), 1);
        list->setCurrentIndex(matches.front());
        QCOMPARE(calls, 0);
        QTest::keyClick(list, Qt::Key_Space);
        QCOMPARE(calls, 1);
    }
};

QTEST_MAIN(DataPageTests)
#include "data.unit-tests.moc"
