// I2-1、I2-2 · pages　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 pages.integration-tests.cpp 对应目标。
#include "config.hpp"
#include "data.hpp"
#include "home.hpp"
#include "settings.hpp"

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QEvent>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QPointer>
#include <QStackedWidget>
#include <QStringList>
#include <QToolButton>
#include <QTreeView>
#include <QtTest/QTest>

#include <utility>

using namespace nuclearboat::ui::pages;

class PagesIntegrationTests final : public QObject {
    Q_OBJECT

private slots:
    void trafficSubpageReplacesTheOldRangeAndReturnsToTheStatisticsRow() {
        DesktopPages pages({}, [] {});
        auto* window = pages.window();
        window->resize(660, 360);
        window->show();
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(stack);
        QTRY_VERIFY(window->isActiveWindow());
        int reads{};
        DataActions data{};
        data.statistics = [&] { ++reads; };
        StatisticsActions actions{
            [&] { pages.present(DataPage::build(data, DataEntry::Statistics)); },
            [&](TrafficPeriod period) {
                QCOMPARE(period, TrafficPeriod::Week);
                ++reads;
            }};
        TrafficSeries day{"2026-12-26", 8, 50, 100, {}};
        day.points.resize(24);
        day.points[10] = {50, 100, true, true};
        pages.present(
            DataPage::statistics(TrafficPeriod::Today, StatisticsState::Available, day, actions));
        auto* prior = stack->currentWidget();
        QVERIFY(prior && prior->findChild<QWidget*>("trafficBucket23"));
        auto* week = prior->findChild<QToolButton*>("trafficWeek");
        auto* selection = prior->findChild<QLabel*>("trafficSelection");
        QVERIFY(week && selection);
        QTRY_COMPARE(selection->visibleRegion(), QRegion(selection->rect()));
        QTest::keyClick(week, Qt::Key_Space);
        QCOMPARE(reads, 1);
        pages.present(
            DataPage::statistics(TrafficPeriod::Week, StatisticsState::Loading, {}, actions));
        auto* waiting = stack->currentWidget();
        QVERIFY(stack->count() == 1 && waiting != prior && !prior->isEnabled() &&
                !prior->isVisible());
        QVERIFY(!waiting->findChild<QWidget*>("trafficChart") &&
                !waiting->findChild<QLabel*>("trafficUpload"));
        QCOMPARE(window->focusWidget(), waiting->findChild<QToolButton*>("trafficWeek"));
        week->click();
        QCOMPARE(reads, 1);
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(stack->currentWidget()->objectName() == "dataActions");
        auto* list = qobject_cast<QTreeView*>(stack->currentWidget());
        QVERIFY(list && list->hasFocus() && list->currentIndex().row() == 8);
        QVERIFY(!QApplication::activeModalWidget());
    }

    void switchIntentKeepsOnePageAndReflectsOnlyConfirmedValues() {
        DesktopPages pages({}, [] {});
        auto* window = pages.window();
        window->show();
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(stack);
        SettingsActions actions{};
        actions.values.vpnReminder = false;
        int calls = 0;
        actions.vpnReminder = [&](bool proposed) {
            QVERIFY(proposed);
            ++calls;
        };
        auto mount = [&] {
            pages.present(SettingsPage::build(actions, SettingsEntry::VpnReminder));
            return qobject_cast<QTreeView*>(stack->currentWidget());
        };
        auto* first = mount();
        QVERIFY(first);
        QCOMPARE(first->currentIndex().row(), 5);
        QTest::keyClick(first, Qt::Key_Space);
        QCOMPARE(calls, 1);
        QCOMPARE(first->currentIndex().data(Qt::AccessibleDescriptionRole).toString(), "关闭");
        actions.values.vpnReminder = true;
        auto* second = mount();
        QVERIFY(second);
        QCOMPARE(second->currentIndex().data(Qt::AccessibleDescriptionRole).toString(), "开启");
        QCOMPARE(stack->count(), 1);
        QCOMPARE(calls, 1);
        QVERIFY(!QApplication::activeModalWidget());
    }

    void children_shareBodyAndOnlyEditorShowsSave() {
        DesktopPages pages({}, [] {});
        auto* window = pages.window();
        window->show();
        auto* stack = window->findChild<QStackedWidget*>();
        auto* title = window->findChild<QLabel*>("pageTitle");
        auto* bar = window->findChild<QWidget*>("titleBar");
        QVERIFY(stack && title && bar);
        QToolButton* back = nullptr;
        QToolButton* save = nullptr;
        for (auto* button : bar->findChildren<QToolButton*>()) {
            if (button->accessibleName() == "返回") {
                back = button;
            } else if (button->accessibleName() == "保存") {
                save = button;
            }
        }
        QVERIFY(back && save);
        int backs = 0;
        int modals = 0;
        auto preview = [](auto) { QFAIL("unexpected preview"); };
        pages.editNode(NodeEditorStart::Manual, [&] { ++backs; }, preview);
        auto* previous = stack->currentWidget()->findChild<QComboBox*>("nodeType");
        QVERIFY(previous && save->isVisible() && save->isEnabled());
        QCOMPARE(title->text(), "添加节点");
        pages.editNode(NodeEditorStart::Subscription, [&] { ++backs; }, preview);
        previous->setCurrentText("Subscribe");
        previous->setCurrentText("HTTP");
        QVERIFY(!save->isEnabled());
        back->click();
        QCOMPARE(backs, 1);
        auto checkChild = [&](PageContent page) {
            const auto expected = page.title;
            auto* body = page.body.get();
            pages.present(std::move(page));
            QCOMPARE(title->text(), expected);
            QCOMPARE(stack->currentWidget(), body);
            QCOMPARE(stack->count(), 1);
            QVERIFY(back->isVisible() && !save->isVisible());
            QVERIFY(!QApplication::activeModalWidget());
            back->click();
        };
        checkChild(HomePage::routing([&] { ++backs; }, [] {}));
        QCOMPARE(backs, 2);
        checkChild(HomePage::groups([&] { ++backs; }));
        QCOMPARE(backs, 3);
        int aboutBack = 0;
        checkChild(SettingsPage::about([&] { ++aboutBack; }, [](ReferenceTopic) {}));
        checkChild(SettingsPage::reference(ReferenceTopic::Features, [&] { ++aboutBack; }));
        QCOMPARE(aboutBack, 2);
        pages.present(HomePage::emptyCatalog({}));
        auto* home = stack->currentWidget();
        pages.openSubscription([&](bool accepted) {
            QVERIFY(!accepted);
            ++modals;
        });
        auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(modal && modal->findChildren<QLineEdit*>().size() == 2);
        QCOMPARE(stack->currentWidget(), home);
        modal->reject();
        QCOMPARE(modals, 1);
        checkChild(DataPage::statistics([&] { ++backs; }));
        QCOMPARE(backs, 4);
        QCOMPARE(modals, 1);
    }

    void demoImport_sharesPreviewAcrossHomeAndDataButCannotConfirmConfig() {
        DesktopPages pages({}, [] {});
        pages.window()->show();
        auto* stack = pages.window()->findChild<QStackedWidget*>();
        QVERIFY(stack);
        int demos = 0;
        int configs = 0;
        auto importDemoList = [&] {
            pages.previewDemoList(3, [&](bool accepted) {
                QVERIFY(accepted);
                ++demos;
            });
        };
        HomeActions home{};
        home.importDemoList = importDemoList;
        DataActions data{};
        data.importDemoList = importDemoList;
        ConfigActions config{};
        config.import = [&] {
            pages.previewConfig("work.conf", [&](bool accepted) {
                QVERIFY(accepted);
                ++configs;
            });
        };
        auto activate = [&](PageContent page, const QString& item, const QString& purpose) {
            pages.present(std::move(page));
            auto* list = qobject_cast<QTreeView*>(stack->currentWidget());
            QVERIFY(list);
            auto* model = list->model();
            const auto matches =
                model->match(model->index(0, 0), Qt::DisplayRole, item, 1, Qt::MatchExactly);
            QCOMPARE(matches.size(), 1);
            list->setCurrentIndex(matches.first());
            QTest::keyClick(list, Qt::Key_Return);
            auto* preview = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(preview);
            QCOMPARE(preview->objectName(), purpose);
            QVERIFY(!preview->findChild<QLineEdit*>());
            QCOMPARE(stack->currentWidget(), list);
        };
        activate(HomePage::emptyCatalog(home), "从文件导入", "demoListPreview");
        auto* first = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(first);
        first->accept();
        QCOMPARE(demos, 1);
        activate(DataPage::build(data), "导入节点…", "demoListPreview");
        auto* second = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(second);
        second->accept();
        QCOMPARE(demos, 2);
        activate(DataPage::build(data), "导入节点…", "demoListPreview");
        QPointer<QDialog> stale = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(stale);
        activate(ConfigPage::build(config), "导入…", "configPreview");
        if (stale) {
            stale->accept();
        }
        QCOMPARE(demos, 2);
        QCOMPARE(configs, 0);
        auto* active = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(active);
        QCOMPARE(active->windowTitle(), "导入配置");
        active->accept();
        QCOMPARE(configs, 1);
        QCOMPARE(demos, 2);
    }

    void fourRoots_shareOneBodySlot() {
        QList<RootPage> requested;
        DesktopPages pages([&](RootPage root) { requested.append(root); }, [] {});
        auto* window = pages.window();
        window->show();
        auto* stack = window->findChild<QStackedWidget*>();
        auto* sidebar = window->findChild<QWidget*>("sidebar");
        auto* bar = window->findChild<QWidget*>("titleBar");
        auto* title = window->findChild<QLabel*>("pageTitle");
        auto* add = window->findChild<QToolButton*>("titleAdd");
        QVERIFY(stack && sidebar && bar && title && add);
        const auto navigation = sidebar->findChildren<QToolButton*>();
        QCOMPARE(navigation.size(), 4);
        auto verifyPage = [&](PageContent page, RootPage root, int index, const QString& text,
                              const QString& bodyName, const QString& addName) {
            QTest::mouseClick(navigation.at(index), Qt::LeftButton);
            QCOMPARE(requested.size(), 1);
            QCOMPARE(requested.takeFirst(), root);
            QCOMPARE(page.root, root);
            QCOMPARE(page.title, text);
            QVERIFY(page.body && !page.back && !page.save);
            auto* body = page.body.get();
            QCOMPARE(body->accessibleName(), bodyName);
            QPointer<QWidget> previous = stack->currentWidget();
            pages.present(std::move(page));

            QCOMPARE(pages.window(), window);
            QCOMPARE(window->windowTitle(), "nuclearboat");
            QCOMPARE(window->findChild<QWidget*>("sidebar"), sidebar);
            QCOMPARE(window->findChild<QWidget*>("titleBar"), bar);
            QCOMPARE(window->findChild<QStackedWidget*>(), stack);
            QCOMPARE(stack->count(), 1);
            QCOMPARE(stack->currentWidget(), body);
            QCOMPARE(stack->contentsMargins(), QMargins(14, 14, 14, 0));
            QVERIFY(body->isVisible());
            if (previous) {
                QVERIFY(!previous->isEnabled() && !previous->isVisible());
                QCoreApplication::sendPostedEvents(previous.data(), QEvent::DeferredDelete);
                QVERIFY(!previous);
            }
            for (int i = 0; i < navigation.size(); ++i) {
                QCOMPARE(navigation.at(i)->isChecked(), i == index);
            }
            QCOMPARE(title->accessibleName(), text);
            QStringList visible;
            for (auto* button : bar->findChildren<QToolButton*>()) {
                if (button->isVisible()) {
                    visible.append(button->accessibleName());
                }
            }
            if (addName.isEmpty()) {
                QVERIFY(visible.isEmpty());
                QVERIFY(!add->isEnabled());
            } else {
                QCOMPARE(visible, QStringList{addName});
                QCOMPARE(add->text(), addName);
                QVERIFY(add->isEnabled());
                QTest::mouseClick(add, Qt::LeftButton);
            }
        };
        int nodes = 0;
        int profiles = 0;
        ConfigActions config{};
        config.addProfile = [&] { ++profiles; };
        for (int cycle = 1; cycle <= 3; ++cycle) {
            verifyPage(HomePage::emptyCatalog({[&] { ++nodes; }, {}}), RootPage::Home, 0,
                       "nuclearboat", "节点导入", "添加节点");
            QCOMPARE(nodes, cycle);
            QCOMPARE(profiles, cycle - 1);
            verifyPage(ConfigPage::build(config), RootPage::Config, 1, "配置", "配置", "添加配置");
            verifyPage(DataPage::build(), RootPage::Data, 2, "数据", "数据", {});
            verifyPage(SettingsPage::build(), RootPage::Settings, 3, "设置", "设置", {});
            QCOMPARE(nodes, cycle);
            QCOMPARE(profiles, cycle);
        }
        pages.present(ConfigPage::build());
        QVERIFY(navigation.at(1)->isChecked());
        QVERIFY(add->isVisible() && !add->isEnabled());
        add->click();
        QCOMPARE(profiles, 3);
    }
};

QTEST_MAIN(PagesIntegrationTests)
#include "pages.integration-tests.moc"
