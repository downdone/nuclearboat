// U02-1、U02-2 · config　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 config.unit-tests.cpp 对应目标。
#include "config.hpp"
#include "desktop-text.hpp"
#include <QApplication>
#include <QDateTime>
#include <QMenu>
#include <QPointer>
#include <QScopeGuard>
#include <QTreeView>
#include <QtTest/QTest>

using namespace nuclearboat::ui::pages;

class ConfigPageTests final : public QObject {
    Q_OBJECT

private slots:
    void ruleTestNeedsOneIdentifiableActiveProfile() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ConfigActions actions{};
            int tests = 0;
            actions.testRules = [&] { ++tests; };
            const auto check = [&](std::vector<ConfigProfile> items, bool enabled) {
                auto page = ConfigPage::build(actions, items);
                auto* tree = qobject_cast<QTreeView*>(page.body.get());
                QVERIFY(tree);
                const auto test = tree->model()->index(2, 0);
                QCOMPARE(test.data(Qt::AccessibleTextRole).toString(),
                         english ? "Test rules" : "测试规则");
                QCOMPARE(test.flags().testFlag(Qt::ItemIsEnabled), enabled);
                if (enabled) {
                    tree->setCurrentIndex(test);
                    QTest::keyClick(tree, Qt::Key_Return);
                }
            };
            const ConfigProfile active{7, "work.conf", 1, 44, false, true};
            check({}, false);
            check({{1, "default.conf", 0, 12, true, false}}, false);
            check({{1, "default.conf", 0, 12, true, true}, active}, false);
            check({{7, "other.conf", 0, 12, true, false}, active}, false);
            check({{1, "default.conf", 0, 12, true, false}, active}, true);
            QCOMPARE(tests, 1);
        }
    }

    void restoreRequiresExactlyOneInactiveDefault() {
        int restored{};
        ConfigActions actions{};
        actions.restoreDefault = [&] { ++restored; };
        actions.activate = [](auto) { QFAIL("Unexpected direct activation"); };
        const auto test = [&](std::vector<ConfigProfile> items, bool enabled) {
            auto page = ConfigPage::build(actions, items);
            auto* list = qobject_cast<QTreeView*>(page.body.get());
            QVERIFY(list);
            const auto restore = list->model()->index(0, 0);
            QCOMPARE(restore.flags().testFlag(Qt::ItemIsEnabled), enabled);
            if (enabled) {
                list->setCurrentIndex(restore);
                QTest::keyClick(list, Qt::Key_Return);
            }
        };
        const ConfigProfile builtin{1, "default.conf", 0, 12, true, true};
        const ConfigProfile other{7, "work.conf", 1700000000, 39, true, false};
        test({}, false);
        test({builtin}, false);
        test({builtin, other}, false);
        auto current = builtin;
        current.isDefault = false;
        test({current, other}, true);
        QCOMPARE(restored, 1);
    }

    void profileNamesAndDetailsUseIndependentActions() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            std::vector<quint64> activated, opened;
            ConfigActions actions{};
            actions.activate = [&](auto id) { activated.push_back(id); };
            actions.showDetails = [&](auto id) { opened.push_back(id); };
            auto page =
                ConfigPage::build(actions, {{1, "default.conf", 0, 11, true, true},
                                            {7, "work.conf", 1735689600, 39, false, false}});
            auto* list = qobject_cast<QTreeView*>(page.body.get());
            QVERIFY(list);
            list->resize(380, 310);
            list->show();
            const auto active = list->model()->index(3, 0);
            const auto other = list->model()->index(4, 0);
            const auto detail = other.siblingAtColumn(1);
            const auto prior = active.data(Qt::AccessibleTextRole);
            list->setCurrentIndex(active);
            QTest::keyClick(list, Qt::Key_Return);
            QVERIFY(activated.empty());
            QCOMPARE(detail.data(Qt::AccessibleTextRole).toString(),
                     english ? "work.conf, profile details" : "work.conf，配置详情");
            list->setCurrentIndex(detail);
            QTest::keyClick(list, Qt::Key_Return);
            QVERIFY(opened == std::vector<quint64>{7} && activated.empty());
            QTest::mouseClick(list->viewport(), Qt::LeftButton, {},
                              list->visualRect(other).center());
            QVERIFY(activated == std::vector<quint64>{7} && opened.size() == 1);
            QCOMPARE(active.data(Qt::AccessibleTextRole), prior);
            list->setCurrentIndex(active.siblingAtColumn(1));
            QTest::keyClick(list, Qt::Key_Space);
            QVERIFY(opened.size() == 2 && opened.back() == 1 && activated.size() == 1);
        }
    }

    void importRowAndUrlMenuShareOnlyTheUrlAction() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            int urls{};
            ConfigActions actions{};
            actions.addProfile = [] { QFAIL("Unexpected editor"); };
            actions.importProfileFile = [] { QFAIL("Unexpected file selection"); };
            actions.importProfileUrl = [&] { ++urls; };
            auto page = ConfigPage::build(actions);
            auto* list = qobject_cast<QTreeView*>(page.body.get());
            QVERIFY(list && page.add);
            list->resize(380, 280);
            list->show();
            const auto row = list->model()->index(1, 0);
            QCOMPARE(row.data().toString(), english ? "Import…" : "导入…");
            QVERIFY(row.flags().testFlag(Qt::ItemIsEnabled));
            list->setCurrentIndex(row);
            QTest::keyClick(list, Qt::Key_Return);
            QCOMPARE(urls, 1);
            page.add();
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            QVERIFY(menu);
            QCOMPARE(menu->actions().size(), 3);
            auto* remote = menu->actions().last();
            QCOMPARE(remote->objectName(), "importProfileUrl");
            QCOMPARE(remote->text(), english ? "Import from URL" : "从网址导入");
            QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(remote).center());
            QTRY_COMPARE(urls, 2);
        }
    }

    void addMenuSeparatesNewAndLocalFileFromTheImportRow() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            int edits{}, files{};
            ConfigActions actions{};
            actions.addProfile = [&] { ++edits; };
            actions.importProfileFile = [&] { ++files; };
            auto page = ConfigPage::build(actions);
            auto* list = qobject_cast<QTreeView*>(page.body.get());
            QVERIFY(list && page.add);
            list->resize(380, 280);
            list->show();
            QVERIFY(!list->model()->index(1, 0).flags().testFlag(Qt::ItemIsEnabled));
            const auto popup = [] { return qobject_cast<QMenu*>(QApplication::activePopupWidget()); };
            page.add();
            QTRY_VERIFY(popup());
            QCOMPARE(popup()->objectName(), "profileAddMenu");
            const auto choices = popup()->actions();
            QCOMPARE(choices.size(), 2);
            QCOMPARE(choices.front()->text(), english ? "New profile" : "新建配置");
            QCOMPARE(choices.back()->text(), english ? "Import from local file" : "从本地文件导入");
            QTest::keyClick(popup(), Qt::Key_Escape);
            QTRY_VERIFY(!popup());
            QCOMPARE(edits + files, 0);
            page.add();
            QTRY_VERIFY(popup());
            popup()->setActiveAction(popup()->actions().front());
            QTest::keyClick(popup(), Qt::Key_Return);
            QTRY_COMPARE(edits, 1);
            QCOMPARE(files, 0);
            page.add();
            QTRY_VERIFY(popup());
            auto* menu = popup();
            const auto center = menu->actionGeometry(menu->actions().back()).center();
            QTest::mouseClick(menu, Qt::LeftButton, {}, center);
            QTRY_COMPARE(files, 1);
            QCOMPARE(edits, 1);
            page.add();
            QTRY_VERIFY(popup());
            auto* stale = popup()->actions().back();
            list->setEnabled(false);
            stale->trigger();
            QCOMPARE(files, 1);
        }
    }

    void localProfilesKeepNameSizeAndIndependentMarks() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            auto page = ConfigPage::build({}, {{1, "default.conf", 0, 11, true, false},
                                               {7, "work.conf", 1735689600, 39, false, true}});
            auto* list = qobject_cast<QTreeView*>(page.body.get());
            QVERIFY(list && !page.add);
            QCOMPARE(list->objectName(), "profileList");
            QCOMPARE(list->model()->rowCount(), 5);
            for (int row = 0; row < 3; ++row)
                QVERIFY(!list->model()->index(row, 0).flags().testFlag(Qt::ItemIsEnabled));
            const auto first = list->model()->index(3, 0);
            const auto second = list->model()->index(4, 0);
            QCOMPARE(first.data().toString(), "default.conf");
            QCOMPARE(second.data().toString(), "work.conf");
            QCOMPARE(first.data(Qt::AccessibleTextRole).toString(),
                     english ? "default.conf 11 bytes · Default" : "default.conf 11 字节 · 默认");
            const auto time = QDateTime::fromSecsSinceEpoch(1735689600).toString("yyyy-MM-dd HH:mm");
            QCOMPARE(second.data(Qt::AccessibleTextRole).toString(),
                     QString(english ? "work.conf 39 bytes · Updated %1 · Active"
                                     : "work.conf 39 字节 · 更新于 %1 · 已启用").arg(time));
        }
    }

    void activate_onlyForRequestedEntry() {
        int calls = 0;
        int additions = 0;
        ConfigActions actions{};
        actions.import = [&] { ++calls; };
        actions.addProfile = [&] { ++additions; };
        auto page = ConfigPage::build(actions);
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list);
        QVERIFY(page.add);
        page.add();
        QCOMPARE(additions, 1);
        QCOMPARE(calls, 0);
        const auto matches = list->model()->match(list->model()->index(0, 0), Qt::DisplayRole,
                                                  QString("导入…"), 1, Qt::MatchExactly);
        QCOMPARE(matches.size(), 1);
        list->setCurrentIndex(matches.front());
        QCOMPARE(calls, 0);
        QTest::keyClick(list, Qt::Key_Space);
        QCOMPARE(calls, 1);
        QCOMPARE(additions, 1);
    }
};

QTEST_MAIN(ConfigPageTests)
#include "config.unit-tests.moc"
