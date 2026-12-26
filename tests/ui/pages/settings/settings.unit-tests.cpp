// U04-2 · settings　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 settings.unit-tests.cpp 对应目标。
#include "settings.hpp"
#include "desktop-text.hpp"
#include <QScopeGuard>
#include <QTextEdit>
#include <QTreeView>
#include <QtTest/QTest>

using namespace nuclearboat::ui::pages;

class SettingsPageTests final : public QObject {
    Q_OBJECT

private slots:
    void probeMethodPickerKeepsItsRootAndOnlyShowsTheConfirmedCheck() {
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            for (auto root : {RootPage::Home, RootPage::Settings}) {
                int changes = 0;
                auto page = SettingsPage::probeMethods(
                    root, LatencyMethod::Http, [] {},
                    [&](LatencyMethod value) {
                        QCOMPARE(value, LatencyMethod::Icmp);
                        ++changes;
                    });
                auto* list = qobject_cast<QTreeView*>(page.body.get());
                QVERIFY(list && page.back && page.focusBody && !page.showSave);
                QCOMPARE(page.root, root);
                QCOMPARE(page.title, english ? "Latency test method" : "延迟测试方法");
                QCOMPARE(list->objectName(), "probeMethodActions");
                QCOMPARE(list->model()->rowCount(), 3);
                QCOMPARE(list->currentIndex().row(), 1);
                QTest::keyClick(list, Qt::Key_Space);
                QCOMPARE(changes, 0);
                list->setCurrentIndex(list->model()->index(2, 0));
                QTest::keyClick(list, Qt::Key_Return);
                QCOMPARE(changes, 1);
                const QStringList names{"TCP", "HTTP", "ICMP"};
                for (int row = 0; row < 3; ++row) {
                    const auto cell = list->model()->index(row, 0);
                    QCOMPARE(cell.data().toString(), names[row]);
                    QCOMPARE(cell.data(Qt::AccessibleDescriptionRole).toString(),
                             row == 1 ? (english ? "Selected" : "已选中") : "");
                }
            }
        }
    }

    void switchesRequireConfirmedValuesAndSubmitOnlyTheirOwnOpposite() {
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            SettingsActions actions{};
            QStringList changes;
            actions.vpnReminder = [&](bool next) {
                QVERIFY(next);
                changes << "vpn";
            };
            actions.gentlePolicy = [&](bool next) {
                QVERIFY(!next);
                changes << "gentle";
            };
            actions.excludeRoute = [&](bool next) {
                QVERIFY(next);
                changes << "exclude";
            };
            auto unconfirmed = SettingsPage::build(actions);
            auto* initial = qobject_cast<QTreeView*>(unconfirmed.body.get());
            QVERIFY(initial);
            for (int row = 5; row < 8; ++row) {
                const auto item = initial->model()->index(row, 0);
                QVERIFY(!item.flags().testFlag(Qt::ItemIsEnabled));
                QVERIFY(item.data(Qt::AccessibleDescriptionRole).toString().isEmpty());
            }
            actions.values.vpnReminder = false;
            actions.values.gentlePolicy = true;
            actions.values.excludeRoute = false;
            auto page = SettingsPage::build(actions, SettingsEntry::ExcludeRoute);
            auto* list = qobject_cast<QTreeView*>(page.body.get());
            QVERIFY(list && page.focusBody);
            QCOMPARE(list->currentIndex().row(), 7);
            for (int row = 5; row < 8; ++row) {
                const auto item = list->model()->index(row, 0);
                list->setCurrentIndex(item);
                QTest::keyClick(list, Qt::Key_Return);
                const QString status =
                    row == 6 ? (english ? "On" : "开启") : (english ? "Off" : "关闭");
                QCOMPARE(item.data(Qt::AccessibleDescriptionRole).toString(), status);
            }
            QCOMPARE(changes, (QStringList{"vpn", "gentle", "exclude"}));
        }
    }

    void languagePickerReportsIntentWithoutMovingTheCheckmark() {
        int requests = 0;
        auto page = SettingsPage::languages(
            DisplayLanguage::System, [] {},
            [&](DisplayLanguage chosen) {
                QCOMPARE(chosen, DisplayLanguage::English);
                ++requests;
            });
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list && page.back && page.focusBody);
        QCOMPARE(list->model()->rowCount(), 3);
        QCOMPARE(list->currentIndex().data().toString(), "跟随系统");
        QTest::keyClick(list, Qt::Key_Return);
        QCOMPARE(requests, 0);
        list->setCurrentIndex(list->model()->index(2, 0));
        QTest::keyClick(list, Qt::Key_Return);
        QCOMPARE(requests, 1);
        QCOMPARE(list->model()->index(0, 0).data(Qt::AccessibleDescriptionRole).toString(),
                 "已选中");
        QVERIFY(list->currentIndex().data(Qt::AccessibleDescriptionRole).toString().isEmpty());
    }

    void updateFrequenciesOnlySubmitAnExplicitChange() {
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            const QStringList labels =
                english ? QStringList{"Manual", "Every 6 hours", "Daily", "Weekly"}
                        : QStringList{"手动", "每 6 小时", "每天", "每周"};
            for (auto entry : {SettingsEntry::ProfileUpdate, SettingsEntry::SubscriptionUpdate,
                               SettingsEntry::RegionDatabaseUpdate}) {
                int requests = 0;
                auto page = SettingsPage::frequencies(
                    entry, UpdateInterval::Daily, [] {},
                    [&](UpdateInterval next) {
                        QCOMPARE(next, UpdateInterval::Hours6);
                        ++requests;
                    });
                auto* list = qobject_cast<QTreeView*>(page.body.get());
                QVERIFY(list && page.focusBody && page.back && !page.showSave);
                QCOMPARE(list->model()->rowCount(), 4);
                QCOMPARE(list->currentIndex().row(), 2);
                for (int i = 0; i < 4; ++i) {
                    auto row = list->model()->index(i, 0);
                    QCOMPARE(row.data().toString(), labels[i]);
                    QCOMPARE(row.data(Qt::AccessibleDescriptionRole).toString().isEmpty(), i != 2);
                }
                QTest::keyClick(list, Qt::Key_Space);
                QCOMPARE(requests, 0);
                list->setCurrentIndex(list->model()->index(1, 0));
                QTest::keyClick(list, Qt::Key_Return);
                QCOMPARE(requests, 1);
                QCOMPARE(list->model()->index(2, 0).data(Qt::AccessibleDescriptionRole).toString(),
                         english ? "Selected" : "已选中");
            }
        }
    }

    void sectionsAlignValuesWithoutInferringPermissions() {
        SettingsActions actions{};
        actions.values.language = "默认";
        actions.values.latencyMethod = "TCP";
        actions.values.vpnReminder = false;
        actions.values.gentlePolicy = true;
        actions.about = [] {};
        auto page = SettingsPage::build(actions);
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list);
        list->resize(458, 395);
        list->show();
        auto item = [list](int row) { return list->model()->index(row, 0); };
        QCOMPARE(list->model()->rowCount(), 10);
        const QStringList headings{"通用", "", "更新", "", "", "其他", "", "", "", ""};
        const QStringList values{"默认", "TCP", "", "", "", "关闭", "开启", "", "", ""};
        for (int row = 0; row < 10; ++row) {
            QCOMPARE(item(row).data(Qt::UserRole + 1).toString(), headings[row]);
            QCOMPARE(item(row).data(Qt::AccessibleDescriptionRole).toString(), values[row]);
            QCOMPARE(item(row).flags().testFlag(Qt::ItemIsEnabled), row == 9);
            QCOMPARE(list->visualRect(item(row)).height(), headings[row].isEmpty() ? 38
                                                           : row                   ? 75
                                                                                   : 62);
        }
        QCOMPARE(item(2).data().toString(), "配置");
        QCOMPARE(item(3).data().toString(), "订阅");
        QCOMPARE(item(4).data().toString(), "GeoLite2 数据库");
    }

    void aboutOpensThreeIndependentBuiltInArticles() {
        std::optional<ReferenceTopic> chosen;
        auto about = SettingsPage::about([] {}, [&](ReferenceTopic topic) { chosen = topic; });
        auto* list = qobject_cast<QTreeView*>(about.body.get());
        QVERIFY(list && !about.showSave && about.back);
        QCOMPARE(list->model()->rowCount(), 3);
        const QStringList names{"功能定义", "视觉规范", "原型分析"};
        const QStringList contents{"桌面功能基线", "桌面视觉规范", "桌面端设计依据"};
        for (int i = 0; i < 3; ++i) {
            chosen.reset();
            list->setCurrentIndex(list->model()->index(i, 0));
            QTest::keyClick(list, Qt::Key_Return);
            QVERIFY(chosen);
            const auto page = SettingsPage::reference(*chosen, [] {});
            auto* text = qobject_cast<QTextEdit*>(page.body.get());
            QVERIFY(page.back && !page.save && !page.showSave && !page.add && text &&
                    text->isReadOnly());
            QCOMPARE(page.title, names[i]);
            QVERIFY(text->toPlainText().contains(contents[i]));
        }
    }

    void englishArticlesAreEmbeddedAndSwitchBack() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        nuclearboat::ui::setEnglish(true);
        const QStringList labels{"Features", "Visual guide", "Design notes"};
        const QStringList content{"desktop feature baseline", "desktop visual guide",
                                  "desktop design notes"};
        int index = 0;
        for (auto topic :
             {ReferenceTopic::Features, ReferenceTopic::VisualGuide, ReferenceTopic::Analysis}) {
            auto article = SettingsPage::reference(topic, [] {});
            auto* reader = qobject_cast<QTextEdit*>(article.body.get());
            QVERIFY(reader && reader->isReadOnly());
            QCOMPARE(article.title, labels[index]);
            QCOMPARE(reader->accessibleName(), labels[index]);
            const auto body = reader->toPlainText();
            QVERIFY(body.contains(content[index]));
            QVERIFY(!body.contains("桌面"));
            ++index;
        }
        nuclearboat::ui::setEnglish(false);
        auto original = SettingsPage::reference(ReferenceTopic::Features, [] {});
        QCOMPARE(original.title, "功能定义");
    }

    void activate_onlyForRequestedEntry() {
        int calls = 0;
        SettingsActions actions{};
        actions.latencyMethod = [&] { ++calls; };
        auto page = SettingsPage::build(actions);
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list);
        QCOMPARE(calls, 0);
        const auto matches = list->model()->match(list->model()->index(0, 0), Qt::DisplayRole,
                                                  QString("延迟测试方法"), 1, Qt::MatchExactly);
        QCOMPARE(matches.size(), 1);
        list->setCurrentIndex(matches.front());
        QCOMPARE(calls, 0);
        QTest::keyClick(list, Qt::Key_Space);
        QCOMPARE(calls, 1);
    }
};

QTEST_MAIN(SettingsPageTests)
#include "settings.unit-tests.moc"
