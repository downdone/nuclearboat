// U01-1、U01-3 · home　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 home.unit-tests.cpp 对应目标。
#include "home.hpp"
#include "../../../support/desktop-screenshot.hpp"
#include "desktop-text.hpp"
#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStringList>
#include <QToolButton>
#include <QTreeView>
#include <QtTest/QTest>

using namespace nuclearboat::ui::pages;
Q_DECLARE_METATYPE(PasswordPageProtocol)

class HomePageTests final : public QObject {
    Q_OBJECT

private slots:
    void logConfirmationFreezesItsCategoryAndScopeUntilDismissed() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.window()->show();
            int writes = 0;
            const auto commit = [&](LogCategory category, std::uint64_t scope) {
                QCOMPARE(category, LogCategory::Dns);
                QCOMPARE(scope, 19u);
                ++writes;
            };
            pages.confirmClearLogs(LogCategory::Proxy, 0, commit);
            QVERIFY(!pages.window()->findChild<QDialog*>("clearLogs"));
            pages.confirmClearLogs(LogCategory::Proxy, 11, commit);
            auto* first = pages.window()->findChild<QDialog*>("clearLogs");
            QVERIFY(first && first->isVisible());
            pages.dismissConfirmation();
            pages.confirmClearLogs(LogCategory::Dns, 19, commit);
            pages.confirmClearLogs(LogCategory::Proxy, 21, commit);
            first->accept();
            QCOMPARE(writes, 0);
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog && dialog->objectName() == "clearLogs" && dialog != first);
            auto* text = dialog->findChild<QLabel*>();
            QVERIFY(text);
            QCOMPARE(text->text(), english ? "Clear all DNS logs?" : "清空 DNS 日志？");
            QCOMPARE(dialog->focusWidget(), dialog->findChild<QToolButton*>("cancelAction"));
            dialog->accept();
            QCOMPARE(writes, 1);
        }
    }

    void networkWaitIsCheckedWithoutGrantingActiveNodePrivileges() {
        DesktopPages pages({}, [] {});
        HomeCatalog catalog{};
        catalog.target = "等待联网 · A";
        catalog.waitingNetwork = true;
        catalog.total = 2;
        catalog.nodes = {{7, "A", "HTTP", false, true}, {9, "B", "HTTP", false, false}};
        catalog.canSelectOnline = true;
        int cancelled = 0;
        CatalogPageActions actions{};
        actions.select = [](auto) { QFAIL("No active connection"); };
        actions.toggleConnection = [&] { ++cancelled; };
        pages.presentNodes(catalog, actions);
        pages.window()->show();
        auto* header = pages.window()->findChild<QToolButton*>("connectionTarget");
        auto* power = pages.window()->findChild<QAbstractButton*>("connectionSwitch");
        auto* tree = pages.window()->findChild<QTreeView*>("nodeList");
        QVERIFY(header && power && tree && !header->isEnabled() && power->isChecked());
        auto row = tree->model()->index(1, 0, tree->model()->index(0, 0));
        QVERIFY(row.isValid() && !row.flags().testFlag(Qt::ItemIsEnabled));
        power->click();
        pages.presentNodes(catalog, {});
        QVERIFY(!power->isEnabled() && power->isChecked());
        power->click();
        QCOMPARE(cancelled, 1);
    }

    void offlineEmptyCatalogKeepsOnlyLocalImportActions() {
        int local = 0;
        const auto run = [&] { ++local; };
        auto page = HomePage::emptyCatalog({run, {}, run, run, run});
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list && page.add);
        QCOMPARE(list->model()->rowCount(), 4);
        for (int row = 0; row < 4; ++row)
            QCOMPARE(list->model()->index(row, 0).flags().testFlag(Qt::ItemIsEnabled), row != 0);
        QCOMPARE(local, 0);
    }

    void pausedHomeActionsKeepTheSwitchCheckedWithoutGrantingOnlineSelection() {
        DesktopPages pages({}, [] {});
        HomeCatalog catalog{};
        catalog.target = "暂停至 09:05";
        catalog.paused = true;
        catalog.total = 2;
        catalog.nodes = {{7, "Alpha", "HTTP", false, true}, {9, "Beta", "HTTP", false, false}};
        catalog.canSelectOnline = true;
        int resumes = 0, cancellations = 0;
        CatalogPageActions actions{};
        actions.select = [](auto) { QFAIL("Paused rows cannot switch nodes"); };
        actions.showConnection = [&] { ++resumes; };
        actions.toggleConnection = [&] { ++cancellations; };
        pages.presentNodes(catalog, actions);
        pages.window()->show();
        auto* target = pages.window()->findChild<QToolButton*>("connectionTarget");
        auto* power = pages.window()->findChild<QAbstractButton*>("connectionSwitch");
        auto* tree = pages.window()->findChild<QTreeView*>("nodeList");
        QVERIFY(target && power && tree && power->isChecked());
        const auto row = tree->model()->index(1, 0, tree->model()->index(0, 0));
        QVERIFY(row.isValid() && !row.flags().testFlag(Qt::ItemIsEnabled));
        target->click();
        power->click();
        QCOMPARE(resumes, 1);
        QCOMPARE(cancellations, 1);
        pages.presentNodes(catalog, {});
        QVERIFY(!target->isEnabled() && !power->isEnabled() && power->isChecked());
    }

    void pauseIsIndependentOfReturningToTheSelectedNodeAndClosing() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.window()->resize(660, 360);
            pages.window()->show();
            int pauses = 0, switches = 0, closed = 0;
            for (int choice = 0; choice < 3; ++choice) {
                QVERIFY(pages.showConnectionDetails(
                    {"Alpha", "Beta", english ? "Profile" : "配置", "00:00:30", 7, true},
                    [&](auto id) {
                        QCOMPARE(id, 7u);
                        ++switches;
                    },
                    [&] { ++closed; }, [&] { ++pauses; }));
                auto* sheet = QApplication::activeModalWidget();
                QVERIFY(sheet && sheet->objectName() == "connectionDetails");
                auto* pause = sheet->findChild<QToolButton*>("pauseConnection");
                auto* cancel = sheet->findChild<QToolButton*>("cancelAction");
                auto* confirm = sheet->findChild<QToolButton*>("confirmAction");
                QVERIFY(pause && cancel && confirm && sheet->focusWidget() == cancel);
                QTRY_VERIFY(pause->isVisible() && confirm->isVisible());
                QCOMPARE(pause->accessibleName(), english ? "Pause for 5 minutes" : "暂停 5 分钟");
                QCOMPARE(confirm->text(), english ? "Use selected node" : "切回所选节点");
                for (auto* button : {pause, cancel, confirm}) {
                    QVERIFY(sheet->rect().contains(button->geometry()));
                    QVERIFY(button->width() >=
                            button->fontMetrics().horizontalAdvance(button->text()));
                }
                QVERIFY(!pause->geometry().intersects(cancel->geometry()));
                QVERIFY(!confirm->geometry().intersects(cancel->geometry()));
                if (choice == 0)
                    QTest::keyClick(cancel, Qt::Key_Return);
                else if (choice == 1)
                    confirm->click();
                else
                    QTest::keyClick(pause, Qt::Key_Space);
                QCOMPARE(closed, choice + 1);
                QCOMPARE(switches, choice >= 1 ? 1 : 0);
                QCOMPARE(pauses, choice == 2 ? 1 : 0);
                QVERIFY(!QApplication::activeModalWidget());
            }
        }
    }

    void fallbackDetailsReturnToTheSelectedNodeAndAllowRevocation() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.window()->resize(660, 360);
            pages.window()->show();
            int requests = 0;
            for (bool revoke : {true, false}) {
                QVERIFY(pages.showConnectionDetails(
                    {"Alpha", "Beta", english ? "Profile" : "配置", "00:01:15", 7, true},
                    [&](auto id) {
                        QCOMPARE(id, 7u);
                        ++requests;
                    },
                    [] {}));
                auto* dialog = QApplication::activeModalWidget();
                QVERIFY(dialog);
                auto* confirm = dialog->findChild<QToolButton*>("confirmAction");
                auto* scroll = dialog->findChild<QScrollArea*>();
                QVERIFY(confirm && scroll && confirm->isVisible() && confirm->isEnabled());
                QCOMPARE(confirm->text(), english ? "Use selected node" : "切回所选节点");
                QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
                QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
                if (revoke) {
                    pages.revokeConnectionSwitch();
                    QVERIFY(!confirm->isEnabled());
                    QTest::keyClick(dialog, Qt::Key_Escape);
                } else {
                    confirm->click();
                }
                QCOMPARE(requests, revoke ? 0 : 1);
            }
        }
    }

    void fallbackSettingsHaveTheirOwnRowsAndRestoreTheIntendedTable() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            for (bool enabled : {false, true}) {
                auto routing = HomePage::routing([] {}, {},
                                                 {{"Profile", true},
                                                  {"Proxy", false, false, [] {}},
                                                  {"Direct", false, false, [] {}},
                                                  {"Scene", false, false, [] {}}},
                                                 {}, false, true);
                int toggles = 0, opens = 0;
                auto page = HomePage::withFallback(
                    std::move(routing),
                    {enabled, [&] { ++toggles; }, "Pacific", [&] { ++opens; }, enabled ? 1 : -1});
                auto* modes = page.body->findChild<QTreeView*>("routingActions");
                auto* settings = page.body->findChild<QTreeView*>("fallbackActions");
                QVERIFY(page.focusBody && modes && settings);
                page.body->resize(320, 283);
                page.body->show();
                QCOMPARE(modes->model()->rowCount(), 4);
                QCOMPARE(modes->currentIndex().row(), 3);
                QVERIFY(page.body->focusPolicy() & Qt::TabFocus);
                QVERIFY(page.body->focusProxy() == (enabled ? settings : modes));
                QCOMPARE(settings->model()->rowCount(), enabled ? 2 : 1);
                QCOMPARE(settings->verticalScrollBar()->maximum(), 0);
                const auto toggle = settings->model()->index(0, 0);
                QCOMPARE(toggle.data(Qt::AccessibleTextRole).toString(),
                         english ? "Enable fallback" : "启用回退");
                if (enabled) {
                    QCOMPARE(settings->currentIndex().row(), 1);
                    QTest::keyClick(settings, Qt::Key_Return);
                    QCOMPARE(opens, 1);
                }
                settings->setCurrentIndex(toggle);
                QTest::keyClick(settings, Qt::Key_Space);
                QCOMPARE(toggles, 1);
                QCOMPARE(toggle.data(Qt::AccessibleDescriptionRole).toString(),
                         english ? (enabled ? "On" : "Off") : (enabled ? "开启" : "关闭"));
            }
        }
    }

    void interruptionOffersOneRetryAndOnlyOtherNodesAsAlternatives() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.window()->resize(660, 360);
            pages.window()->show();
            int retries = 0, selections = 0;
            const std::vector<HomeNode> nodes{{7, "Alpha", "HTTP", false, true},
                                              {9, "Alpha", "HTTP", false, false, {}, "Pacific"},
                                              {11, "Beta", "SOCKS5", false, false}};
            const auto show = [&] {
                pages.showInterruptedConnection(
                    "Alpha", nodes, [&] { ++retries; },
                    [&](auto id) {
                        QCOMPARE(id, 9u);
                        ++selections;
                    });
            };
            show();
            auto* dialog = QApplication::activeModalWidget();
            QVERIFY(dialog && dialog->objectName() == "interruptedConnection");
            auto* label = dialog->findChild<QLabel*>("interruptedNode");
            auto* choices = dialog->findChild<QTreeView*>("interruptionChoices");
            auto* retry = dialog->findChild<QToolButton*>("confirmAction");
            auto* cancel = dialog->findChild<QToolButton*>("cancelAction");
            QVERIFY(label && choices && retry && cancel && dialog->focusWidget() == cancel);
            QCOMPARE(label->text(),
                     english ? "Connection interrupted · Alpha" : "连接已中断 · Alpha");
            QCOMPARE(retry->accessibleName(), english ? "Retry original node" : "重试原节点");
            QCOMPARE(choices->model()->rowCount(), 2);
            const auto first = choices->model()->index(0, 0);
            QCOMPARE(first.data().toString(), "Alpha");
            QCOMPARE(first.data(Qt::AccessibleDescriptionRole).toString(), "Pacific · HTTP");
            QTRY_COMPARE(retry->visibleRegion(), QRegion(retry->rect()));
            QTRY_COMPARE(label->visibleRegion(), QRegion(label->rect()));
            QTRY_COMPARE(choices->viewport()->visibleRegion(),
                         QRegion(choices->viewport()->rect()));
            QTest::keyClick(choices, Qt::Key_Return);
            QCOMPARE(selections, 1);
            QVERIFY(!retries && !QApplication::activeModalWidget());
            show();
            QPointer<QDialog> old = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(old);
            pages.dismissInterruption();
            if (old)
                old->accept();
            QCOMPARE(retries, 0);
            pages.showInterruptedConnection("Alpha", {}, [&] { ++retries; }, {});
            dialog = QApplication::activeModalWidget();
            QVERIFY(dialog && !dialog->findChild<QTreeView*>("interruptionChoices"));
            dialog->findChild<QToolButton*>("confirmAction")->click();
            QCOMPARE(retries, 1);
            QCOMPARE(selections, 1);
        }
    }

    void selectedSceneOpensItsEditorWithoutSubmittingTheSceneAgain() {
        int edited = 0, chosen = 0;
        RoutingChoice home{"家庭 Wi-Fi", true, true, [&] { ++chosen; }, "代理"};
        home.edit = [&] { ++edited; };
        auto page = HomePage::sceneRouting(
            [] {}, {home, {"办公网络", false, false, [&] { ++chosen; }, "直连"}}, {}, 0);
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list && page.back && page.focusBody && list->objectName() == "sceneActions");
        list->resize(416, 210);
        list->show();
        const auto selected = list->model()->index(0, 0);
        const auto edit = selected.siblingAtColumn(1);
        QCOMPARE(list->currentIndex(), edit);
        QCOMPARE(selected.data(Qt::AccessibleDescriptionRole).toString(), "代理 · 已选择 · 生效中");
        QCOMPARE(edit.data(Qt::AccessibleTextRole).toString(), "家庭 Wi-Fi，编辑策略");
        QVERIFY(!selected.flags().testFlag(Qt::ItemIsEnabled) &&
                edit.flags().testFlag(Qt::ItemIsEnabled));
        QTest::keyClick(list, Qt::Key_Return);
        QCOMPARE(edited, 1);
        QCOMPARE(chosen, 0);
        const auto other = list->model()->index(1, 0);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualRect(other).center());
        QCOMPARE(edited, 1);
        QCOMPARE(chosen, 1);
        auto mapping =
            HomePage::sceneRouting([] {}, {{"配置"}, {"代理", true}, {"直连"}}, "家庭 Wi-Fi");
        auto* modes = qobject_cast<QTreeView*>(mapping.body.get());
        QVERIFY(modes && modes->objectName() == "sceneModeActions");
        QCOMPARE(modes->model()->index(1, 0).data(Qt::AccessibleDescriptionRole).toString(),
                 "已选择");
    }

    void removingOneSubscriptionNeverUsesAnUnsavedRename() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.window()->resize(660, 360);
            pages.window()->show();
            int submissions = 0;
            for (bool online : {false, true}) {
                std::function<void(QString)> save;
                if (!online)
                    save = [](QString) { QFAIL("Unsaved name must not be applied"); };
                pages.renameSubscription("Pacific %2", {}, std::move(save), {}, [&] {
                    pages.confirmDeleteSubscription("Pacific %2", 1, online,
                                                    [&] { ++submissions; });
                });
                auto* dialog = QApplication::activeModalWidget();
                QVERIFY(dialog);
                QCOMPARE(dialog->objectName(),
                         online ? "subscriptionDetails" : "renameSubscription");
                auto* edit = dialog->findChild<QLineEdit*>("subscriptionName");
                auto* remove = dialog->findChild<QToolButton*>("deleteSubscription");
                QVERIFY(edit && remove && edit->isReadOnly() == online);
                QCOMPARE(remove->accessibleName(), english ? "Delete subscription" : "删除订阅");
                if (!online)
                    edit->setText("Unsaved");
                QTRY_COMPARE(remove->visibleRegion(), QRegion(remove->rect()));
                QTest::keyClick(remove, Qt::Key_Space);
                dialog = QApplication::activeModalWidget();
                QVERIFY(dialog && dialog->objectName() == "deleteSubscriptionConfirmation");
                auto* question = dialog->findChild<QLabel*>();
                auto* confirm = dialog->findChild<QToolButton*>("confirmAction");
                auto* cancel = dialog->findChild<QToolButton*>("cancelAction");
                QVERIFY(question && confirm && cancel && dialog->focusWidget() == cancel);
                QVERIFY(question->text().contains("Pacific %2") &&
                        !question->text().contains("Unsaved"));
                QVERIFY(question->text().contains(english ? "1 node?" : "1 个节点"));
                QCOMPARE(question->text().contains(english ? "Disconnect first" : "先断开连接"),
                         online);
                QTRY_COMPARE(question->visibleRegion(), QRegion(question->rect()));
                QTRY_COMPARE(confirm->visibleRegion(), QRegion(confirm->rect()));
                if (online)
                    confirm->click();
                else
                    cancel->click();
                QCOMPARE(submissions, online ? 1 : 0);
            }
        }
    }

    void clearConfirmationStatesItsScopeAndRequiresExplicitDeletion() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.window()->resize(660, 360);
            pages.window()->show();
            int submissions = 0;
            pages.confirmClear(0, true, [&] { ++submissions; });
            QVERIFY(!QApplication::activeModalWidget());
            for (bool online : {false, true}) {
                pages.confirmClear(2, online, [&] { ++submissions; });
                auto* dialog = QApplication::activeModalWidget();
                QVERIFY(dialog && dialog->objectName() == "clearNodes");
                auto* cancel = dialog->findChild<QToolButton*>("cancelAction");
                auto* confirm = dialog->findChild<QToolButton*>("confirmAction");
                auto* question = dialog->findChild<QLabel*>();
                QVERIFY(cancel && confirm && question);
                QCOMPARE(dialog->focusWidget(), cancel);
                QVERIFY(question->text().contains(english ? "2 nodes and all groups"
                                                          : "2 个节点和所有分组"));
                QCOMPARE(question->text().contains(english ? "Disconnect first" : "先断开连接"),
                         online);
                QCOMPARE(confirm->accessibleName(),
                         online ? (english ? "Disconnect and delete" : "断开并删除")
                                : (english ? "Delete" : "删除"));
                QTRY_COMPARE(question->visibleRegion(), QRegion(question->rect()));
                QTRY_COMPARE(confirm->visibleRegion(), QRegion(confirm->rect()));
                QTest::keyClick(dialog, Qt::Key_Escape);
                QVERIFY(!QApplication::activeModalWidget() && !submissions);
            }
            pages.confirmClear(1, true, [&] { ++submissions; });
            QPointer<QDialog> stale = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(stale);
            pages.dismissNodeClear();
            if (stale)
                stale->accept();
            QCOMPARE(submissions, 0);
            pages.confirmClear(1, false, [&] { ++submissions; });
            auto* dialog = QApplication::activeModalWidget();
            QVERIFY(dialog);
            auto* confirm = dialog->findChild<QToolButton*>("confirmAction");
            QVERIFY(confirm);
            confirm->click();
            QCOMPARE(submissions, 1);
        }
    }

    void predictionRetriesInPlaceAndOnlyConfirmsTheOfferedSwitch() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.window()->resize(660, 360);
            pages.window()->show();
            int queries = 0, accepted = 0;
            QVERIFY(pages.testRules(
                [&](const QString& input) {
                    QCOMPARE(input, "https://host.local/path?private");
                    ++queries;
                },
                [&](bool yes) { accepted += yes; }));
            auto* dialog = QApplication::activeModalWidget();
            QVERIFY(dialog && dialog->objectName() == "ruleTest");
            auto* confirm = dialog->findChild<QToolButton*>("confirmAction");
            auto* field = dialog->findChild<QLineEdit*>("routeDestination");
            auto* error = dialog->findChild<QLabel*>("fieldError");
            QVERIFY(confirm && field && error);
            QCOMPARE(confirm->text(), english ? "Test" : "测试");
            field->setText("https://host.local/path?private");
            confirm->click();
            QCOMPARE(queries, 1);
            QVERIFY(!confirm->isEnabled() && field->text().isEmpty());
            pages.showPredictionError();
            QCOMPARE(error->text(), english ? "Prediction failed. Try again." : "预测失败，请重试");
            QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
            field->setText("https://host.local/path?private");
            confirm->click();
            QCOMPARE(queries, 2);
            pages.showPrediction("work.conf\nhost.local\nRule 1 · Direct\nOverride · Proxy\n"
                                 "Result · Proxy\nCatalog 6 · Runtime 3",
                                 true);
            auto* result = dialog->findChild<QLabel*>("predictionResult");
            QVERIFY(result && dialog->objectName() == "rulePrediction" && confirm->isEnabled());
            QVERIFY(!dialog->findChild<QLineEdit*>("routeDestination"));
            QCOMPARE(result->textFormat(), Qt::PlainText);
            QCOMPARE(result->text(), result->accessibleName());
            QVERIFY(!result->text().contains("private"));
            QCOMPARE(confirm->text(), english ? "Use profile and retest" : "改用配置并复测");
            QTRY_COMPARE(result->visibleRegion(), QRegion(result->rect()));
            QTRY_COMPARE(confirm->visibleRegion(), QRegion(confirm->rect()));
            QCOMPARE(accepted, 0);
            confirm->click();
            QCOMPARE(accepted, 1);
        }
    }

    void defaultActionAndRestoreConfirmationHaveSeparateResults() {
        const auto restoreLanguage = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->resize(660, 360);
            pages.window()->show();
            const auto modal = [] {
                return qobject_cast<QDialog*>(QApplication::activeModalWidget());
            };
            int changes = 0, restores = 0;
            pages.showProfileDetails(
                "work.conf", "MATCH,PROXY", [] { QFAIL("Setting default must not activate"); },
                [&] { ++changes; });
            QVERIFY(modal());
            auto* choice = modal()->findChild<QToolButton*>("setDefaultProfile");
            auto* activate = modal()->findChild<QToolButton*>("confirmAction");
            QVERIFY(choice && activate);
            QCOMPARE(choice->text(), english ? "Set as default" : "设为默认");
            QTRY_VERIFY(choice->isVisible() && choice->visibleRegion() == QRegion(choice->rect()));
            QVERIFY(activate->isEnabled() && !choice->geometry().intersects(activate->geometry()));
            QTest::keyClick(choice, Qt::Key_Return);
            QVERIFY(!modal() && changes == 1);
            for (bool confirm : {false, true}) {
                pages.confirmRestoreProfile("work.conf", [&] { ++restores; });
                QVERIFY(modal() && modal()->objectName() == "restoreDefaultProfile");
                auto* name = modal()->findChild<QLabel*>("detailName");
                auto* submit = modal()->findChild<QToolButton*>("confirmAction");
                QVERIFY(name && submit && name->text() == "work.conf");
                QCOMPARE(submit->text(), english ? "Restore" : "恢复");
                if (confirm)
                    submit->click();
                else
                    QTest::keyClick(modal(), Qt::Key_Escape);
                QVERIFY(!modal());
                QCOMPARE(restores, confirm ? 1 : 0);
            }
        }
    }

    void orderedProfileRulesAreReadOnlyAndActivationIsOptional() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->resize(660, 360);
            pages.window()->show();
            const auto modal = [] {
                return qobject_cast<QDialog*>(QApplication::activeModalWidget());
            };
            const QString ordered = "DOMAIN,example.invalid,DIRECT\nMATCH,PROXY";
            int activations = 0;
            pages.showProfileDetails("work.conf", ordered, [&] { ++activations; });
            QVERIFY(modal() && modal()->objectName() == "profileDetails");
            auto* rules = modal()->findChild<QPlainTextEdit*>("profileRules");
            auto* confirm = modal()->findChild<QAbstractButton*>("confirmAction");
            QVERIFY(rules && rules->isReadOnly() && rules->toPlainText() == ordered);
            QCOMPARE(modal()->findChild<QLabel*>("detailName")->text(), "work.conf");
            QTRY_VERIFY(rules->visibleRegion() == QRegion(rules->rect()));
            QVERIFY(confirm && confirm->isEnabled());
            QCOMPARE(confirm->text(), english ? "Activate" : "启用");
            confirm->click();
            QCOMPARE(activations, 1);
            pages.showProfileDetails("work.conf", ordered, {});
            QVERIFY(modal() && !modal()->findChild<QAbstractButton*>("confirmAction")->isVisible());
            auto* close = modal()->findChild<QAbstractButton*>("cancelAction");
            QVERIFY(close);
            QCOMPARE(close->text(), english ? "Close" : "关闭");
            close->click();
            QVERIFY(!modal() && activations == 1);
        }
    }

    void subscriptionRecoveryReusesAMaskedAddressAndSanitizedSummary() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->resize(660, 360);
            pages.window()->show();
            int requests = 0, cancelled = 0;
            const auto modal = [] {
                return qobject_cast<QDialog*>(QApplication::activeModalWidget());
            };
            pages.renameSubscription("Pacific", {}, {}, [&] {
                QVERIFY(pages.editSubscription(
                    [&](SubscriptionSubmission input) {
                        QCOMPARE(input.url, "https://source.invalid/new");
                        ++requests;
                    },
                    [&] { ++cancelled; }, {}, true));
            });
            QVERIFY(modal() && modal()->objectName() == "subscriptionDetails");
            auto* name = modal()->findChild<QLineEdit*>("subscriptionName");
            auto* replace = modal()->findChild<QToolButton*>("replaceSubscriptionSource");
            QVERIFY(name && name->isReadOnly() && replace);
            QTRY_VERIFY(replace->visibleRegion() == QRegion(replace->rect()));
            replace->click();
            QVERIFY(modal() && modal()->objectName() == "subscriptionReplacement");
            auto* address = modal()->findChild<QLineEdit*>("subscriptionAddress");
            auto* error = modal()->findChild<QLabel*>("fieldError");
            QVERIFY(address && error && address->text().isEmpty());
            address->setText("https://source.invalid/new");
            modal()->accept();
            QVERIFY(requests == 1 && address->text().isEmpty());
            pages.showSubscriptionError();
            QTRY_VERIFY(error->isVisible() && error->visibleRegion() == QRegion(error->rect()));
            QCOMPARE(error->text(), english ? "Unable to preview subscription." : "无法预览订阅");
            address->setText("https://source.invalid/new");
            modal()->accept();
            QCOMPARE(requests, 2);
            pages.showSubscriptionPreview("Pacific", 3, [] { QFAIL("Unexpected save"); });
            QVERIFY(modal() && modal()->objectName() == "subscriptionPreview");
            QVERIFY(!modal()->findChild<QLineEdit*>("subscriptionAddress"));
            modal()->reject();
            QCOMPARE(cancelled, 1);
        }
    }

    void batchActionChangesInPlaceAndDoesNotTriggerIndividualRefreshes() {
        DesktopPages pages({}, [] {});
        HomeCatalog state{};
        state.total = 2;
        state.groups = {{8, "A", {{11, "A", "HTTP", true, true}}, 1, true, true, "12:30"},
                        {9, "B", {{12, "B", "HTTP", false, false}}, 1, true, true, "13:20"}};
        CatalogPageActions actions{};
        int calls = 0;
        actions.refreshGroup = [](auto) { QFAIL("Unexpected single refresh"); };
        actions.refreshAll = [&] { ++calls; };
        pages.presentNodes(state, actions);
        auto* window = pages.window();
        window->show();
        auto* batch = window->findChild<QToolButton*>("refreshAll");
        QVERIFY(batch && batch->isVisible() && batch->isEnabled());
        batch->click();
        QCOMPARE(calls, 1);
        state.batchAction = "取消更新";
        state.canRefreshGroup = false;
        pages.presentNodes(state, actions);
        QCOMPARE(batch->accessibleName(), "取消更新");
        QTest::keyClick(batch, Qt::Key_Space);
        QCOMPARE(calls, 2);
        state.canRefreshAll = false;
        state.batchAction = "正在取消";
        pages.presentNodes(state, actions);
        QVERIFY(!batch->isEnabled());
        batch->click();
        QCOMPARE(calls, 2);
    }

    void refreshStatusOnlyChangesTheTargetSubscriptionHeader() {
        DesktopPages pages({}, [] {});
        HomeCatalog state{};
        state.total = 2;
        state.groups = {
            {8, "Pacific", {{11, "A", "HTTP", true, true}}, 1, true, true, "12:30", "更新中", true},
            {9, "East", {{12, "B", "HTTP", false, false}}, 1, true, true, "13:20"}};
        CatalogPageActions actions{};
        int calls = 0;
        actions.refreshGroup = [&](auto id) {
            QCOMPARE(id, 8u);
            ++calls;
        };
        pages.presentNodes(state, actions);
        auto* window = pages.window();
        window->show();
        auto* tree = window->findChild<QTreeView*>("nodeList");
        auto* batch = window->findChild<QToolButton*>("refreshAll");
        QVERIFY(tree && batch && batch->isHidden());
        const auto group = tree->model()->index(0, 0);
        const auto refresh = group.siblingAtColumn(1);
        QCOMPARE(group.data(Qt::UserRole + 1).toString(), "12:30 · 更新中");
        QVERIFY(!refresh.flags().testFlag(Qt::ItemIsEnabled));
        state.groups[0].refreshPending = false;
        state.groups[0].retryRefresh = true;
        state.groups[0].refreshStatus = "更新失败";
        pages.presentNodes(state, actions);
        QCOMPARE(group.data(Qt::UserRole + 1).toString(), "12:30 · 更新失败");
        QCOMPARE(tree->model()->index(1, 0).data(Qt::UserRole + 1).toString(), "13:20");
        QCOMPARE(refresh.data(Qt::AccessibleTextRole).toString(), "Pacific，重试更新");
        tree->setCurrentIndex(refresh);
        QTest::keyClick(tree, Qt::Key_Space);
        QCOMPARE(calls, 1);
    }

    void onlineHttpPermissionEnablesOnlyTheConnectedAddAction() {
        DesktopPages pages({}, [] {});
        HomeCatalog state{};
        state.total = 2;
        state.nodes = {{7, "A", "HTTP", false, true}, {9, "B", "HTTP", false, false}};
        state.target = "A";
        state.canAppendHttpOnline = true;
        state.canMeasure = false;
        int opens = 0;
        CatalogPageActions actions{};
        actions.addNode = [&] { ++opens; };
        actions.select = [](auto) { QFAIL("Adding cannot authorize a selection"); };
        pages.presentNodes(state, actions);
        auto* window = pages.window();
        window->show();
        auto* add = window->findChild<QToolButton*>("titleAdd");
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(add && tree && !add->isEnabled());
        state.connected = true;
        pages.presentNodes(state, actions);
        QVERIFY(add->isEnabled());
        const auto row = tree->model()->index(1, 0, tree->model()->index(0, 0));
        QVERIFY(row.isValid() && !row.flags().testFlag(Qt::ItemIsEnabled));
        QTest::mouseClick(add, Qt::LeftButton);
        QCOMPARE(opens, 1);
        state.canAppendHttpOnline = false;
        pages.presentNodes(state, actions);
        QVERIFY(!add->isEnabled());
        add->click();
        QCOMPARE(opens, 1);
        state.canAppendSubscriptionOnline = true;
        pages.presentNodes(state, actions);
        QVERIFY(add->isEnabled());
        add->click();
        QCOMPARE(opens, 2);
        state.connected = false;
        pages.presentNodes(state, actions);
        QVERIFY(!add->isEnabled());
    }

    void onlinePermissionOnlyEnablesTheNameColumnWhileConnected() {
        DesktopPages pages({}, [] {});
        HomeCatalog state{};
        state.total = 2;
        state.nodes = {{7, "A", "HTTP", false, true}, {9, "B", "HTTP", false, false}};
        state.target = "A";
        state.canSelectOnline = true;
        // M11 在线只授予选线。测速权限独立，保留回调用以检验模型确实按权限禁用。
        state.canMeasure = false;
        CatalogPageActions actions{};
        int selections = 0;
        actions.select = [&](std::uint64_t id) {
            ++selections;
            QCOMPARE(id, 9u);
        };
        actions.testLatency = [](auto) { QFAIL("Selection cannot authorize a test"); };
        pages.presentNodes(state, actions);
        auto* window = pages.window();
        window->show();
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto item = [&] { return tree->model()->index(1, 0, tree->model()->index(0, 0)); };
        QVERIFY(item().isValid() && !item().flags().testFlag(Qt::ItemIsEnabled));
        QVERIFY(!item().siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled));
        state.connected = true;
        pages.presentNodes(state, actions);
        QVERIFY(item().flags().testFlag(Qt::ItemIsEnabled));
        QVERIFY(!item().siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled));
        QVERIFY(!window->findChild<QToolButton*>("titleAdd")->isEnabled());
        tree->setCurrentIndex(item());
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(selections, 1);
        QCOMPARE(item().data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        state.canSelectOnline = false;
        pages.presentNodes(state, actions);
        QVERIFY(!item().flags().testFlag(Qt::ItemIsEnabled));
        QVERIFY(!item().siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled));
        state.connected = false;
        state.canMeasure = true;
        pages.presentNodes(state, actions);
        QVERIFY(!item().flags().testFlag(Qt::ItemIsEnabled));
        QVERIFY(item().siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled));
    }

    void closeRetryBelongsToTheCurrentWindow() {
        int requested = 0, retried = 0;
        DesktopPages pages({}, [&] { ++requested; });
        pages.setCloseRetry([&] { ++retried; });
        pages.present(HomePage::emptyCatalog({}));
        auto* window = pages.window();
        window->show();
        QVERIFY(!window->close());
        pages.setCloseFailure(true);
        auto* retry = window->findChild<QToolButton*>("retryProxyRelease");
        QVERIFY(retry && retry->isVisible() && retry->isEnabled());
        retry->click();
        QCOMPARE(requested, 1);
        QCOMPARE(retried, 1);
        QVERIFY(!retry->isVisible() && window->isVisible());
        pages.allowClose();
        QVERIFY(!window->isVisible());
    }

    void directDetailsKeepTheSelectedNameAndHaveNoProxyExit() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.window()->resize(660, 360);
            pages.window()->show();
            QVERIFY(pages.showConnectionDetails(
                {"Second", std::nullopt, english ? "Direct" : "直连", "00:01:15", 7},
                [](auto) { QFAIL("No previous proxy is available in direct mode"); }, [] {}));
            auto* dialog = QApplication::activeModalWidget();
            QVERIFY(dialog && dialog->objectName() == "connectionDetails");
            auto* confirm = dialog->findChild<QToolButton*>("confirmAction");
            QVERIFY(confirm && !confirm->isVisible() && !confirm->isEnabled());
            QStringList lines;
            for (auto* label : dialog->findChildren<QLabel*>())
                if (label->isVisible() && label->text().contains('\n'))
                    lines = label->text().split('\n');
            QCOMPARE(lines.size(), 4);
            QCOMPARE(lines[0].simplified(), english ? "Selected node Second" : "所选节点 Second");
            QCOMPARE(lines[1].simplified(), english ? "Active node None" : "实际出口 无");
            QCOMPARE(lines[2].simplified(), english ? "Routing Direct" : "路由 直连");
            auto* scroll = dialog->findChild<QScrollArea*>();
            QVERIFY(scroll);
            QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
            QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
            QTest::keyClick(dialog, Qt::Key_Escape);
            QVERIFY(!QApplication::activeModalWidget());
        }
    }

    void readOnlyConnectionDetailsHaveOneCloseButton() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            int closed = 0;
            DesktopPages pages({}, [] {});
            pages.window()->resize(660, 360);
            pages.window()->show();
            QVERIFY(pages.showConnectionDetails({"A", "B", "Profile", "00:01:15"}, {},
                                                [&] { ++closed; }));
            auto* dialog = QApplication::activeModalWidget();
            QVERIFY(dialog && dialog->objectName() == "connectionDetails");
            auto* close = dialog->findChild<QToolButton*>("cancelAction");
            auto* confirm = dialog->findChild<QToolButton*>("confirmAction");
            QVERIFY(close && close->isVisible() && close->isEnabled());
            QVERIFY(confirm && !confirm->isVisible() && !confirm->isEnabled());
            QCOMPARE(close->text(), english ? "Close" : "关闭");
            QCOMPARE(close->accessibleName(), close->text());
            auto* rates = dialog->findChild<QLabel*>("connectionRates");
            auto* scroll = dialog->findChild<QScrollArea*>();
            QVERIFY(rates && scroll && rates->isHidden() && rates->text().isEmpty());
            pages.setConnectionRates(ConnectionRates{128000, 2480000});
            QCOMPARE(rates->text(), english ? "Download 2.48 MB/s · Upload 128 KB/s"
                                            : "下载 2.48 MB/s · 上传 128 KB/s");
            QCOMPARE(rates->accessibleName(), rates->text());
            QTRY_VERIFY(rates->isVisible() && !rates->rect().isEmpty());
            QTRY_COMPARE(rates->visibleRegion(), QRegion(rates->rect()));
            QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
            QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
            pages.setConnectionRates(ConnectionRates{});
            QCOMPARE(rates->text(),
                     english ? "Download 0 B/s · Upload 0 B/s" : "下载 0 B/s · 上传 0 B/s");
            pages.setConnectionRates({});
            QVERIFY(rates->isHidden() && rates->text().isEmpty() &&
                    rates->accessibleName().isEmpty());
            QTest::mouseClick(close, Qt::LeftButton);
            QCOMPARE(closed, 1);
            QVERIFY(!QApplication::activeModalWidget());
        }
    }

    void certificateNameErrorsAndSubmissionUseTheVisibleFieldInBothLanguages() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            for (bool vless : {false, true}) {
                DesktopPages pages({}, [] {});
                auto* window = pages.window();
                window->resize(660, 360);
                window->show();
                std::optional<NodeSubmission> submitted;
                pages.editNode(NodeEditorStart::Manual, [] {},
                               [&](NodeSubmission value) { submitted = std::move(value); });
                window->findChild<QComboBox*>("nodeType")->setCurrentText(vless ? "VLESS" : "Trojan");
                auto* name = window->findChild<QLineEdit*>(
                    vless ? "vlessCertificateName" : "trojanCertificateName");
                auto* error = window->findChild<QLabel*>(vless ? "vlessCertificateError" : "fieldError");
                auto* secret = window->findChild<QLineEdit*>(vless ? "vlessUuid" : "httpPassword");
                QVERIFY(name && error && secret && name->isVisible());
                QCOMPARE(name->accessibleName(), english ? "Certificate name" : "证书域名");
                QCOMPARE(name->placeholderText(), english ? "Default" : "默认");
                window->findChild<QLineEdit*>(vless ? "vlessHost" : "httpServer")->setText("192.0.2.8");
                window->findChild<QLineEdit*>(vless ? "vlessPort" : "httpPort")->setText("443");
                secret->setText(vless ? "e3ad4f94-d093-4f09-a89f-4a6ac2526ede" : "fixture");
                QToolButton* save{};
                for (auto* button : window->findChildren<QToolButton*>())
                    if (button->accessibleName() == (english ? "Save" : "保存") &&
                        button->isVisible())
                        save = button;
                QVERIFY(save && save->isEnabled());
                QCoreApplication::processEvents();
                name->setText("192.0.2.9");
                save->click();
                QVERIFY(!submitted && error->isVisible());
                QCOMPARE(error->text(), english ? "Enter a valid certificate name."
                                                : "请输入有效的证书域名");
                QCOMPARE(name->accessibleDescription(), error->text());
                QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
                QTRY_COMPARE(name->visibleRegion(), QRegion(name->rect()));
                name->setText("service.invalid");
                QTest::keyClick(save, Qt::Key_Space);
                QVERIFY(submitted && submitted->certificateName == "service.invalid" &&
                        submitted->server == "192.0.2.8" && !submitted->password.isEmpty() &&
                        secret->text().isEmpty() && !error->isVisible());
                if (vless)
                    QVERIFY(submitted->vless && submitted->vless->tls);
                else
                    QVERIFY(submitted->passwordProtocol == PasswordPageProtocol::TrojanTls);
                pages.setCanEdit(false);
                pages.previewNode("Office", [](bool) {});
                auto* dialog = QApplication::activeModalWidget();
                QVERIFY(dialog);
                for (auto* label : dialog->findChildren<QLabel*>())
                    QVERIFY(!label->text().contains("service.invalid"));
                pages.dismissConfirmation();
            }
        }
    }

    void renameDialogChecksTheCurrentNameAndReturnsOnlyOneResult() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->resize(660, 360);
            pages.window()->show();
            QStringList submitted;
            for (bool accept : {false, true}) {
                pages.renameSubscription("Pacific", {"Atlantic"},
                                         [&](QString name) { submitted << name; });
                QPointer<QDialog> dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog && dialog->objectName() == "renameSubscription");
                auto* field = dialog->findChild<QLineEdit*>("subscriptionName");
                auto* save = dialog->findChild<QToolButton*>("confirmAction");
                auto* error = dialog->findChild<QLabel*>("fieldError");
                auto* scroll = dialog->findChild<QScrollArea*>();
                QVERIFY(field && save && error && scroll && !save->isEnabled());
                auto visible = [scroll](const QWidget* item) {
                    const auto* viewport = scroll->viewport();
                    return viewport->isAncestorOf(item) && item->isVisible() &&
                           item->visibleRegion() == QRegion(item->rect()) &&
                           viewport->rect().contains(
                               QRect(item->mapTo(viewport, QPoint{}), item->size()));
                };
                auto fits = [&] {
                    return visible(field) && (!error->isVisible() || visible(error)) &&
                           !scroll->horizontalScrollBar()->isVisible() &&
                           !scroll->verticalScrollBar()->isVisible() &&
                           !scroll->horizontalScrollBar()->maximum() &&
                           !scroll->verticalScrollBar()->maximum();
                };
                QCOMPARE(dialog->windowTitle(), english ? "Rename subscription" : "重命名订阅");
                QTRY_VERIFY(fits());
                QCOMPARE(field->text(), "Pacific");
                field->setText("本地节点");
                dialog->accept();
                QVERIFY(dialog->isVisible() && !save->isEnabled());
                QTRY_VERIFY(error->isVisible() && fits());
                QCOMPARE(error->text(), english ? "Enter a valid subscription name."
                                                 : "请输入有效的订阅名称");
                field->setText(" atlantic ");
                QVERIFY(!save->isEnabled());
                QTRY_VERIFY(error->isVisible() && fits());
                QCOMPARE(error->text(), english ? "Subscription name already exists."
                                                 : "订阅名称已存在");
                QVERIFY(error->fontMetrics().horizontalAdvance(error->text()) <= error->width());
                field->setText(" Studio ");
                QVERIFY(save->isEnabled() && !error->isVisible());
                QTRY_VERIFY(fits());
                if (accept)
                    QTest::keyClick(save, Qt::Key_Return);
                else
                    QTest::keyClick(dialog.data(), Qt::Key_Escape);
                if (dialog)
                    dialog->accept();
                QCOMPARE(submitted.size(), accept ? 1 : 0);
            }
            QCOMPARE(submitted.front(), "Studio");
        }
    }

    void bothSubscriptionFormsFitAndReturnToTheCurrentDraft() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->resize(660, 360);
            pages.window()->show();
            int requests{}, cancelled{}, saves{};
            auto preview = [&](SubscriptionSubmission fields) {
                QCOMPARE(fields.name, "Pacific");
                QVERIFY(fields.url == "https://example.invalid/nodes");
                QCOMPARE(fields.limit, 500u);
                ++requests;
            };
            auto cancel = [&] { ++cancelled; };
            for (bool quick : {true, false}) {
                if (quick)
                    QVERIFY(pages.editSubscription(preview, cancel));
                else {
                    pages.editNode(NodeEditorStart::Subscription, [] {}, {});
                    pages.setCanEdit(false, [] {}, {}, preview);
                }
                auto* body = quick ? QApplication::activeModalWidget()
                                   : pages.window()->findChild<QStackedWidget*>()->currentWidget();
                QVERIFY(body);
                auto* address = body->findChild<QLineEdit*>("subscriptionAddress");
                auto* name = body->findChild<QLineEdit*>("subscriptionRemark");
                auto* error = body->findChild<QLabel*>("fieldError");
                auto* submit = body->findChild<QToolButton*>(quick ? "confirmAction"
                                                                  : "previewSubscription");
                QVERIFY(address && name && error && submit && !submit->isEnabled());
                QTRY_COMPARE(address->visibleRegion(), QRegion(address->rect()));
                QTRY_COMPARE(name->visibleRegion(), QRegion(name->rect()));
                QTRY_COMPARE(submit->visibleRegion(), QRegion(submit->rect()));
                if (!quick) {
                    for (auto* id : {"subscriptionFilter", "subscriptionUserAgent", "subscriptionLimit",
                                     "scanSampleAction", "importDemoListAction"}) {
                        auto* item = body->findChild<QWidget*>(id);
                        QVERIFY(item);
                        QTRY_COMPARE(item->visibleRegion(), QRegion(item->rect()));
                    }
                }
                name->setText("Pacific");
                auto request = [&] {
                    address->setText("https://example.invalid/nodes");
                    QVERIFY(submit->isEnabled());
                    QTest::keyClick(submit, Qt::Key_Space);
                    if (!quick)
                        QVERIFY(pages.readSubscription(cancel));
                    QVERIFY(address->text().isEmpty() && !address->isUndoAvailable());
                };
                request();
                pages.showSubscriptionError();
                QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
                QCOMPARE(error->text(), english ? "Unable to preview subscription." : "无法预览订阅");
                QCOMPARE(name->text(), "Pacific");
                request();
                pages.showSubscriptionPreview("Pacific", 3, [&] { ++saves; });
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog && dialog->objectName() == "subscriptionPreview");
                auto* scroll = dialog->findChild<QScrollArea*>();
                QVERIFY(scroll);
                QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
                QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
                auto values = dialog->findChildren<QLabel*>("detailValue");
                QCOMPARE(values.size(), 2);
                QCOMPARE(values.first()->text(), "Pacific");
                QCOMPARE(values.last()->text(), "3");
                for (auto* item : values)
                    QTRY_COMPARE(item->visibleRegion(), QRegion(item->rect()));
                QVERIFY(!dialog->findChild<QLineEdit*>());
                auto* save = dialog->findChild<QToolButton*>("confirmAction");
                auto* dismiss = dialog->findChild<QToolButton*>("cancelAction");
                QVERIFY(save && dismiss && save->isEnabled() && dismiss->isEnabled());
                QCOMPARE(save->text(), english ? "Save" : "保存");
                QCOMPARE(dismiss->text(), english ? "Cancel" : "取消");
                if (quick) {
                    QTest::keyClick(dialog, Qt::Key_Escape);
                    QCOMPARE(saves, 0);
                } else {
                    save->click();
                    dialog->accept();
                    QTest::keyClick(dialog, Qt::Key_Escape);
                    QVERIFY(dialog->isVisible() && !save->isEnabled() && !dismiss->isEnabled());
                    QCOMPARE(save->text(), english ? "Saving…" : "保存中…");
                    QCOMPARE(saves, 1);
                    pages.dismissConfirmation();
                }
            }
            QCOMPARE(requests, 4);
            QCOMPARE(cancelled, 1);
        }
    }

    void profileUrlFailureKeepsOnlyTheNameAndAllowsRetry() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->show();
            int reads{}, saves{};
            const QString address = "https://example.invalid/test.conf";
            QVERIFY(pages.editProfile([&](QString name, QString input) {
                QCOMPARE(name, "work");
                QVERIFY(input == address);
                ++reads;
            }, [&](bool accepted) { saves += accepted; }, true));
            auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(modal && modal->objectName() == "profileUrlEditor");
            auto* name = modal->findChild<QLineEdit*>("profileName");
            auto* url = modal->findChild<QLineEdit*>("profileUrl");
            auto* error = modal->findChild<QLabel*>("fieldError");
            auto* submit = modal->findChild<QToolButton*>("confirmAction");
            QVERIFY(name && url && error && submit);
            QTRY_COMPARE(url->visibleRegion(), QRegion(url->rect()));
            name->setText("work");
            url->setText("http://example.invalid/test.conf");
            modal->accept();
            QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
            QCOMPARE(error->text(), english ? "Enter a valid HTTPS URL." : "请输入有效的 HTTPS 网址");
            QCOMPARE(reads, 0);
            QVERIFY(submit->isEnabled());
            url->setText(address);
            modal->accept();
            QCOMPARE(reads, 1);
            QVERIFY(!submit->isEnabled() && url->text().isEmpty() && !url->isUndoAvailable());
            QCOMPARE(submit->text(), english ? "Reading…" : "读取中…");
            pages.showProfileError();
            QCOMPARE(error->text(), english ? "Check the profile name and URL."
                                            : "无法导入配置，请检查名称和网址");
            QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
            QVERIFY(submit->isEnabled() && url->text().isEmpty());
            QCOMPARE(name->text(), "work");
            url->setText(address);
            modal->accept();
            QCOMPARE(reads, 2);
            pages.showProfilePreview("work.conf", 2, 42);
            QCOMPARE(modal->objectName(), "profilePreview");
            QVERIFY(!modal->findChild<QLineEdit*>());
            QCOMPARE(saves, 0);
            modal->accept();
            QCOMPARE(saves, 1);
        }
    }

    void httpsSubscriptionFields_data() {
        QTest::addColumn<bool>("english");
        QTest::addColumn<bool>("quick");
        QTest::newRow("zh-quick") << false << true;
        QTest::newRow("zh-add") << false << false;
        QTest::newRow("en-quick") << true << true;
        QTest::newRow("en-add") << true << false;
    }

    void httpsSubscriptionFields() {
        QFETCH(bool, english);
        QFETCH(bool, quick);
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        nuclearboat::ui::setEnglish(english);
        DesktopPages pages({}, [] {});
        pages.present(HomePage::emptyCatalog({}));
        auto* window = pages.window();
        window->resize(996, 662);
        window->show();
        QWidget* target = window;
        QToolButton* commit = nullptr;
        if (quick) {
            pages.openSubscription();
            target = QApplication::activeModalWidget();
            QVERIFY(target && target->objectName() == "quickSubscription");
            commit = target->findChild<QToolButton*>("confirmAction");
        } else {
            pages.editNode(NodeEditorStart::Subscription, [] {}, [](NodeSubmission) {
                QFAIL("Unexpected subscription submission");
            });
            pages.setCanEdit(true, [] {});
            for (auto* button : window->findChildren<QToolButton*>())
                if (button->accessibleName() == (english ? "Save" : "保存") && button->isVisible())
                    commit = button;
        }
        QPointer<QLineEdit> source = target->findChild<QLineEdit*>("subscriptionAddress");
        auto* error = target->findChild<QLabel*>("fieldError");
        QVERIFY(commit && !commit->isEnabled() && source && error && source->isEnabled());
        QCOMPARE(source->placeholderText(), "https://");
        QCOMPARE(source->accessibleName(), english ? "Subscription URL" : "订阅地址");
        QCOMPARE(source->echoMode(), QLineEdit::Password);
        source->setFocus(Qt::OtherFocusReason);
        QTRY_VERIFY(source->isVisible() && !error->isVisible());
        const auto directory = QApplication::platformName() == "windows"
                                   ? QStringLiteral("native-https-fields/")
                                   : QStringLiteral("offscreen-https-fields/");
        const auto* scroll = quick ? target->findChild<QScrollArea*>() : nullptr;
        const auto* remark = quick ? target->findChild<QLineEdit*>("subscriptionRemark") : nullptr;
        QVERIFY(!quick || (scroll && remark));
        auto fullyVisible = [&](const QWidget* field) {
            if (!field->isVisible() || field->rect().isEmpty() ||
                field->visibleRegion() != QRegion(field->rect()))
                return false;
            if (!scroll)
                return true;
            const auto* viewport = scroll->viewport();
            return viewport->isAncestorOf(field) &&
                   viewport->rect().contains(QRect(field->mapTo(viewport, QPoint{}), field->size()));
        };
        auto ready = [&] {
            return fullyVisible(source) && (!error->isVisible() || fullyVisible(error)) &&
                   (!quick || (fullyVisible(remark) && !scroll->horizontalScrollBar()->isVisible() &&
                               !scroll->verticalScrollBar()->isVisible() &&
                               !scroll->horizontalScrollBar()->maximum() &&
                               !scroll->verticalScrollBar()->maximum()));
        };
        auto capture = [&](const QString& phase) {
            // open() 返回时字段已可见，滚动区仍可能沿用初始视口。每次都等真实布局完成。
            QTRY_VERIFY_WITH_TIMEOUT(ready(), 1500);
            const auto image = target->grab().toImage().convertToFormat(QImage::Format_ARGB32);
            QVERIFY(ready());
            QVERIFY(nuclearboat::tests::recordScreenshot(
                directory + QString::fromLatin1(QTest::currentDataTag()) + "-" + phase + ".png",
                image));
        };
        QVERIFY(source->text().isEmpty());
        capture("empty");
        source->setText("http://feed.example.invalid/list");
        QTest::keyClick(source, Qt::Key_Return);
        QTRY_VERIFY(error->isVisible());
        QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
        QCOMPARE(error->text(), english ? "Enter a valid HTTPS subscription URL."
                                       : "请输入有效的 HTTPS 订阅地址");
        QCOMPARE(source->accessibleDescription(), error->text());
        QVERIFY(!commit->isEnabled());
        capture("error");
        source->setText("https://feed.example.invalid/list");
        QTest::keyClick(source, Qt::Key_Return);
        QVERIFY(!error->isVisible() && source->accessibleDescription().isEmpty());
        QVERIFY(!source->displayText().isEmpty() && !source->displayText().contains("feed"));
        QVERIFY(!commit->isEnabled());
        capture("masked");
        if (quick)
            QTest::keyClick(target, Qt::Key_Escape);
        else
            pages.present(HomePage::emptyCatalog({}));
        QVERIFY(!source || (source->text().isEmpty() && !source->isUndoAvailable()));
    }

    void profileFileErrorAndPreviewNeverShowAnEditor() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->show();
            pages.showProfileFileError();
            auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(modal && modal->objectName() == "profileFileError");
            auto* error = modal->findChild<QLabel*>("profileFileErrorMessage");
            QVERIFY(error && error->textFormat() == Qt::PlainText);
            QCOMPARE(error->text(), english ? "Cannot import the profile file." : "无法导入配置文件");
            QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
            auto* close = modal->findChild<QToolButton*>("cancelAction");
            QVERIFY(close && close->isVisible());
            QCOMPARE(close->accessibleName(), english ? "Close" : "关闭");
            int saves{};
            auto finish = [&](bool accepted) { saves += accepted; };
            QVERIFY(!pages.previewProfileFile("work.conf", 2, 32, finish));
            modal->accept();
            QVERIFY(modal->isVisible());
            QTest::keyClick(close, Qt::Key_Return);
            QVERIFY(pages.previewProfileFile("work.conf", 2, 32, finish));
            modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(modal && modal->objectName() == "profilePreview");
            QVERIFY(!modal->findChild<QPlainTextEdit*>() && !modal->findChild<QLineEdit*>());
            QCOMPARE(modal->findChild<QLabel*>("detailName")->text(), "work.conf");
            auto values = modal->findChildren<QLabel*>("detailValue");
            QCOMPARE(values.size(), 2);
            QCOMPARE(values[0]->text(), "2");
            QCOMPARE(values[1]->text(), "32");
            modal->accept();
            QCOMPARE(saves, 1);
        }
    }

    void profilePreviewReplacesTheEditorOnlyAfterValidation() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->show();
            int previews{}, saves{};
            QVERIFY(pages.editProfile([&](QString name, QString rules) {
                ++previews;
                QCOMPARE(name, "work");
                QCOMPARE(rules, "MATCH,PROXY");
            }, [&](bool accepted) { saves += accepted; }));
            auto* modal = QApplication::activeModalWidget();
            QVERIFY(modal && modal->objectName() == "profileEditor");
            auto* name = modal->findChild<QLineEdit*>("profileName");
            auto* confirm = modal->findChild<QToolButton*>("confirmAction");
            QVERIFY(name && confirm);
            name->setText("work");
            QCOMPARE(confirm->accessibleName(), english ? "Preview" : "预览");
            QTest::mouseClick(confirm, Qt::LeftButton);
            QCOMPARE(previews, 1);
            QVERIFY(!confirm->isEnabled());
            pages.showProfileError();
            auto* error = modal->findChild<QLabel*>("profileError");
            QVERIFY(error && error->isVisible() && confirm->isEnabled());
            auto* scroll = modal->findChild<QScrollArea*>();
            QVERIFY(scroll);
            const auto* viewport = scroll->viewport();
            QVERIFY(viewport->isAncestorOf(error));
            QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
            QCOMPARE(scroll->verticalScrollBar()->maximum(), 0);
            const QRect message(error->mapTo(viewport, QPoint{}), error->size());
            QVERIFY(!message.isEmpty() && viewport->rect().contains(message));
            QVERIFY(error->width() >= error->fontMetrics().horizontalAdvance(error->text()));
            QVERIFY(error->height() >= error->fontMetrics().height());
            QCOMPARE(error->text(), english ? "Check the profile name and rules." : "请检查配置名称和规则");
            QTest::keyClick(confirm, Qt::Key_Return);
            QCOMPARE(previews, 2);
            pages.showProfilePreview("work.conf", 1, 11);
            QCOMPARE(saves, 0);
            QCOMPARE(modal->objectName(), "profilePreview");
            QVERIFY(!modal->findChild<QPlainTextEdit*>());
            QCOMPARE(confirm->accessibleName(), english ? "Save" : "保存");
            QCOMPARE(modal->findChild<QLabel*>("detailName")->text(), "work.conf");
            const auto values = modal->findChildren<QLabel*>("detailValue");
            QCOMPARE(values.size(), 2);
            QCOMPARE(values[0]->text(), "1");
            QCOMPARE(values[1]->text(), "11");
            QTest::keyClick(confirm, Qt::Key_Space);
            QCOMPARE(saves, 1);
        }
    }

    void exportConfirmsFieldsAndShowsOnlyTheFinalCountAndBytes() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->show();
            int picks = 0;
            auto pick = [&] { ++picks; };
            pages.confirmExportNodeList(0, pick);
            pages.confirmExportNodeList(501, pick);
            pages.confirmExportNodeList(1, {});
            pages.showExportedNodeList(1, 0);
            pages.showExportedNodeList(500, 1048577);
            QVERIFY(!QApplication::activeModalWidget());
            pages.confirmExportNodeList(500, pick);
            auto* dialog = QApplication::activeModalWidget();
            QVERIFY(dialog && dialog->objectName() == "exportNodeList");
            auto values = dialog->findChildren<QLabel*>("detailValue");
            QVERIFY(values.size() == 2 && values[0]->text() == "500");
            QCOMPARE(values[1]->text(), english ? "Name, protocol and group" : "名称、协议和分组");
            auto* confirm = dialog->findChild<QToolButton*>("confirmAction");
            QVERIFY(confirm && confirm->isEnabled());
            QCOMPARE(confirm->accessibleName(), english ? "Export" : "导出");
            QTest::mouseClick(confirm, Qt::LeftButton);
            QVERIFY(picks == 1 && !QApplication::activeModalWidget());
            pages.showExportedNodeList(500, 1048576);
            auto* result = QApplication::activeModalWidget();
            QVERIFY(result && result->objectName() == "exportNodeListResult");
            QCOMPARE(result->windowTitle(), english ? "Nodes exported" : "节点已导出");
            values = result->findChildren<QLabel*>("detailValue");
            QVERIFY(values.size() == 2 && values[0]->text() == "500" &&
                    values[1]->text() == "1048576");
            QCOMPARE(values[1]->accessibleName(), english ? "Bytes 1048576" : "字节数 1048576");
            auto* close = result->findChild<QToolButton*>("cancelAction");
            QVERIFY(close && close->isEnabled());
            QCOMPARE(close->accessibleName(), english ? "Close" : "关闭");
            QTest::keyClick(close, Qt::Key_Space);
            QVERIFY(picks == 1 && !QApplication::activeModalWidget());
        }
    }

    void demoImportPreviewAndReceiptKeepTheSameFourCounts() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->resize(660, 360);
            pages.window()->show();
            int accepted = 0;
            const DemoListSummary counts{4, 2, 1, 3};
            for (bool preview : {true, false}) {
                std::function<void(bool)> finish;
                if (preview)
                    finish = [&](bool yes) { accepted += yes; };
                QVERIFY(pages.showDemoListSummary(counts, std::move(finish)));
                QVERIFY(!pages.showDemoListSummary(counts));
                auto* dialog = QApplication::activeModalWidget();
                QVERIFY(dialog);
                QCOMPARE(dialog->objectName(), preview ? "demoListPreview" : "demoListResult");
                auto* title = dialog->findChild<QLabel*>("detailName");
                const auto values = dialog->findChildren<QLabel*>("detailValue");
                const auto labels = dialog->findChildren<QLabel*>("detailLabel");
                QVERIFY(title && values.size() == 4 && labels.size() == 4);
                if (preview)
                    QCOMPARE(title->text(), english ? "Demo list preview" : "演示清单预览");
                else
                    QCOMPARE(title->text(), english ? "Demo list imported" : "演示清单已导入");
                const QStringList expected{"4", "2", "1", "3"};
                for (int i = 0; i < 4; ++i) {
                    QCOMPARE(values[i]->text(), expected[i]);
                    QCOMPARE(values[i]->accessibleName(), labels[i]->text() + " " + expected[i]);
                }
                QCOMPARE(labels.last()->text(), english ? "Renamed (included in added)"
                                                        : "改名（计入新增）");
                auto* action = dialog->findChild<QToolButton*>("confirmAction");
                auto* cancel = dialog->findChild<QToolButton*>("cancelAction");
                QVERIFY(action && cancel);
                QCOMPARE(action->isEnabled(), preview);
                if (preview) {
                    QCOMPARE(action->accessibleName(), english ? "Import" : "导入");
                    action->click();
                } else {
                    QCOMPARE(cancel->accessibleName(), english ? "Close" : "关闭");
                    cancel->click();
                }
                QCOMPARE(accepted, 1);
                QVERIFY(!QApplication::activeModalWidget());
            }
        }
    }

    void demoListWithoutCommitShowsOnlyTheCountOrAnError() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            pages.present(HomePage::emptyCatalog({}));
            pages.window()->show();
            pages.previewDemoList(0);
            QVERIFY(!QApplication::activeModalWidget());
            for (int count : {1, 500, -1}) {
                pages.previewDemoList(count);
                auto* dialog = QApplication::activeModalWidget();
                QVERIFY(dialog);
                QCOMPARE(dialog->objectName(), count < 0 ? "demoListError" : "demoListPreview");
                auto* message = dialog->findChild<QLabel*>();
                auto* confirm = dialog->findChild<QToolButton*>("confirmAction");
                auto* close = dialog->findChild<QToolButton*>("cancelAction");
                QVERIFY(message && confirm && close && close->isVisible() && close->isEnabled());
                QVERIFY(!confirm->isVisible() && !confirm->isEnabled());
                if (count < 0)
                    QCOMPARE(message->text(), english ? "Cannot read the file or the list is invalid."
                                                       : "无法读取文件或清单格式无效");
                else if (english)
                    QCOMPARE(message->text(), count == 1 ? "Demo list · 1 node"
                                                          : "Demo list · 500 nodes");
                else
                    QCOMPARE(message->text(), QString("演示清单 · %1 个节点").arg(count));
                QTest::keyClick(dialog, Qt::Key_Escape);
                QVERIFY(!QApplication::activeModalWidget());
            }
        }
    }

    void compactPasswordEditorsKeepTheUdpFactAndFavoriteReachable_data() {
        passwordOnlyFactsErrorAndPreviewFitBothLanguages_data();
        QTest::newRow("SOCKS5") << PasswordPageProtocol::Socks5;
    }

    void compactPasswordEditorsKeepTheUdpFactAndFavoriteReachable() {
        QFETCH(PasswordPageProtocol, protocol);
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            auto* window = pages.window();
            window->resize(660, 360);
            window->show();
            LocalNodeEditor model{{7, "A", QTest::currentDataTag(), false, true},
                                  "a.invalid", 1080, protocol != PasswordPageProtocol::Socks5};
            model.passwordProtocol = protocol;
            model.passwordTcpFastOpen = true;
            pages.editNode(NodeEditorStart::Manual, [] {}, [](NodeSubmission) {}, model);
            auto* scroll = window->findChild<QScrollArea*>("passwordFields");
            auto* udp = window->findChild<QLabel*>("passwordUdp");
            auto* favorite = window->findChild<QAbstractButton*>("nodeFavorite");
            auto* request = window->findChild<QAbstractButton*>("passwordFastOpen");
            QVERIFY(scroll && udp && favorite && request && request->isVisible() && request->isChecked());
            QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
            scroll->ensureWidgetVisible(favorite, 0, 0);
            const auto visible = [scroll](QWidget* field) {
                return scroll->viewport()->rect().contains(
                    QRect(field->mapTo(scroll->viewport(), QPoint{}), field->size()));
            };
            QTRY_VERIFY(visible(favorite) && visible(udp) && visible(request));
            QCOMPARE(favorite->geometry().center().y() - udp->geometry().center().y(), 38);
            window->resize(996, 662);
            QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
            QVERIFY(visible(favorite) && visible(udp) && visible(request));
            if (model.authenticated) {
                auto* method = window->findChild<QLabel*>(
                    protocol == PasswordPageProtocol::TrojanTls ? "trojanTls" : "shadowsocksMethod");
                auto* password = window->findChild<QLineEdit*>("httpPassword");
                QVERIFY(method && method->isVisible() && password && visible(method) && visible(password));
                QCOMPARE(udp->text(), english ? "Unavailable" : "不可用");
                QVERIFY(password->text().isEmpty());
                QCOMPARE(password->placeholderText(), english ? "Saved" : "已保存");
            }
        }
    }

    void passwordOnlyFactsErrorAndPreviewFitBothLanguages_data() {
        QTest::addColumn<PasswordPageProtocol>("protocol");
        QTest::newRow("Shadowsocks") << PasswordPageProtocol::ShadowsocksAes128Gcm;
        QTest::newRow("Trojan") << PasswordPageProtocol::TrojanTls;
    }

    void passwordOnlyFactsErrorAndPreviewFitBothLanguages() {
        QFETCH(PasswordPageProtocol, protocol);
        const bool trojan = protocol == PasswordPageProtocol::TrojanTls;
        const QString typeName = QTest::currentDataTag();
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            DesktopPages pages({}, [] {});
            auto* window = pages.window();
            window->resize(660, 360);
            window->show();
            std::optional<NodeSubmission> submitted;
            pages.editNode(
                NodeEditorStart::Subscription, [] {},
                [&](NodeSubmission value) { submitted = std::move(value); });
            auto* type = window->findChild<QComboBox*>("nodeType");
            auto* method = window->findChild<QLabel*>(trojan ? "trojanTls" : "shadowsocksMethod");
            auto* user = window->findChild<QLineEdit*>("httpUsername");
            auto* password = window->findChild<QLineEdit*>("httpPassword");
            auto* error = window->findChild<QLabel*>("fieldError");
            auto* request = window->findChild<QAbstractButton*>("passwordFastOpen");
            QVERIFY(type && method && user && password && error && request && !request->isVisible());
            type->setCurrentText(typeName);
            QVERIFY(request->isVisible() && !request->isChecked());
            QCOMPARE(request->accessibleName(), english ? "TCP Fast Open" : "TCP 快速打开");
            QTest::keyClick(request, Qt::Key_Space);
            QVERIFY(request->isChecked());
            QVERIFY(!user->isVisible() && !user->isEnabled());
            QCOMPARE(method->text(), trojan ? (english ? "Certificate verification required"
                                                        : "强制校验证书")
                                            : "aes-128-gcm");
            window->findChild<QLineEdit*>("httpServer")->setText("node.invalid");
            window->findChild<QLineEdit*>("httpPort")->setText("8388");
            QToolButton* save{};
            for (auto* button : window->findChildren<QToolButton*>())
                if (button->accessibleName() == (english ? "Save" : "保存") && button->isVisible())
                    save = button;
            QVERIFY(save && save->isEnabled());
            save->click();
            QVERIFY(!submitted && error->isVisible());
            QCOMPARE(error->text(), english ? "Enter a password." : "请输入密码");
            QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
            QTRY_COMPARE(method->visibleRegion(), QRegion(method->rect()));
            QVERIFY(method->fontMetrics().horizontalAdvance(method->text()) <=
                    method->contentsRect().width());
            QTRY_COMPARE(password->visibleRegion(), QRegion(password->rect()));
            QTRY_COMPARE(request->visibleRegion(), QRegion(request->rect()));
            window->resize(996, 662);
            QTRY_COMPARE(password->y() - method->y(), trojan ? 76 : 38);
            window->resize(660, 360);
            QTRY_COMPARE(error->visibleRegion(), QRegion(error->rect()));
            QTRY_COMPARE(request->visibleRegion(), QRegion(request->rect()));
            QCOMPARE(window->size(), QSize(660, 360));
            password->setText("test-secret");
            QTest::keyClick(save, Qt::Key_Space);
            QVERIFY(submitted && !submitted->vless && submitted->username.isEmpty() &&
                    submitted->passwordProtocol == protocol && submitted->passwordTcpFastOpen &&
                    !submitted->password.isEmpty() && password->text().isEmpty());
            pages.setCanEdit(false);
            pages.previewNode("Office", [](bool) {});
            auto* dialog = QApplication::activeModalWidget();
            QVERIFY(dialog && dialog->objectName() == "httpPreview");
            auto* label = dialog->findChild<QLabel*>();
            QVERIFY(label);
            QCOMPARE(label->text(), "Office\n" + typeName +
                                        (english ? " · Local nodes" : " · 本地节点"));
            pages.dismissConfirmation();
        }
    }

    void socks5SubmissionAndPreviewUseTheChosenTypeWithoutTheAddressOrCredentials() {
        DesktopPages pages({}, [] {});
        auto* window = pages.window();
        window->show();
        std::optional<NodeSubmission> submitted;
        pages.editNode(
            NodeEditorStart::Subscription, [] {},
            [&](NodeSubmission value) { submitted = std::move(value); });
        auto* type = window->findChild<QComboBox*>("nodeType");
        QVERIFY(type);
        type->setCurrentText("SOCKS5");
        window->findChild<QLineEdit*>("httpServer")->setText("node.invalid");
        window->findChild<QLineEdit*>("httpPort")->setText("1080");
        window->findChild<QLineEdit*>("httpUsername")->setText("demo");
        window->findChild<QLineEdit*>("httpPassword")->setText("test-secret");
        for (auto* button : window->findChildren<QToolButton*>())
            if (button->accessibleName() == "保存" && button->isVisible())
                button->click();
        QVERIFY(submitted && submitted->passwordProtocol == PasswordPageProtocol::Socks5 &&
                !submitted->vless && !submitted->username.isEmpty() &&
                !submitted->password.isEmpty());
        pages.setCanEdit(false);
        pages.previewNode("Office", [](bool) {});
        auto* dialog = QApplication::activeModalWidget();
        QVERIFY(dialog);
        auto* label = dialog->findChild<QLabel*>();
        QVERIFY(label);
        QCOMPARE(label->text(), "Office\nSOCKS5 · 本地节点");
        pages.dismissConfirmation();
    }

    void languageChangeRebuildsCachedCatalogWithoutTranslatingUserNames() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        DesktopPages pages({}, [] {});
        HomeCatalog state{};
        state.target = "工作节点 A";
        state.nodes = {{7, state.target, "HTTP", false, true}};
        state.total = 1;
        pages.presentNodes(state, {});
        auto* stack = pages.window()->findChild<QStackedWidget*>();
        QVERIFY(stack);
        for (bool english : {true, false}) {
            auto* previous = stack->currentWidget();
            nuclearboat::ui::setEnglish(english);
            pages.retranslate();
            pages.presentNodes(state, {});
            auto* body = stack->currentWidget();
            QVERIFY(body && body != previous);
            auto* list = body->findChild<QTreeView*>();
            auto* search = body->findChild<QLineEdit*>("nodeSearch");
            QVERIFY(list && search);
            QCOMPARE(list->accessibleName(), english ? "Node list" : "节点列表");
            QCOMPARE(search->placeholderText(), english ? "Search nodes" : "搜索节点");
            const auto group = list->model()->index(0, 0);
            const auto node = list->model()->index(0, 0, group);
            QCOMPARE(group.data().toString(), english ? "Local nodes" : "本地节点");
            QCOMPARE(node.data().toString(), state.target);
            QCOMPARE(node.data(Qt::AccessibleTextRole).toString(),
                     state.target + (english ? ", selected" : "，已选中"));
        }
    }

    void routingOffersOnlyTheOtherModeAndKeepsTheConfirmedMark() {
        int calls = 0;
        auto page = HomePage::routing(
            {}, {},
            {{"配置", true, true, [] { QFAIL("Selected mode cannot be resubmitted"); }},
             {"代理", false, false, [&] { ++calls; }}});
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list && page.focusBody);
        list->resize(320, 180);
        list->show();
        QCOMPARE(list->model()->rowCount(), 2);
        const auto current = list->model()->index(0, 0);
        const auto other = list->model()->index(1, 0);
        QVERIFY(!current.flags().testFlag(Qt::ItemIsEnabled) &&
                other.flags().testFlag(Qt::ItemIsEnabled));
        QCOMPARE(list->currentIndex(), other);
        QTest::keyClick(list, Qt::Key_Return);
        QCOMPARE(calls, 1);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualRect(current).center());
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualRect(other).center());
        QCOMPARE(calls, 2);
        QCOMPARE(current.data(Qt::AccessibleDescriptionRole).toString(), "已选择 · 生效中");
        QVERIFY(other.data(Qt::AccessibleDescriptionRole).toString().isEmpty());
    }

    void readOnlyRouteDoesNotClaimAnyUnknownPolicy() {
        auto page = HomePage::routing([] {}, {}, {}, {}, true);
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list && page.back && !page.showSave);
        const QStringList labels{"启用回退", "配置", "代理", "直连", "场景", "分组", "场景"};
        QCOMPARE(list->model()->rowCount(), labels.size());
        for (int row = 0; row < labels.size(); ++row) {
            auto cell = list->model()->index(row, 0);
            QCOMPARE(cell.data().toString(), labels[row]);
            QVERIFY(!cell.flags().testFlag(Qt::ItemIsEnabled));
            QCOMPARE(cell.data(Qt::AccessibleDescriptionRole).toString(),
                     row ? QString{} : QStringLiteral("未确认"));
        }
    }

    void routingOnlyOffersConfirmedModesAndKeepsSelectionSeparate() {
        auto page = HomePage::routing(
            {}, {}, {{"配置", true, false}, {"代理", false, true}, {"直连", false, false}});
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list);
        auto* model = list->model();
        QCOMPARE(model->rowCount(), 3);
        QCOMPARE(model->index(0, 0).data(Qt::AccessibleDescriptionRole).toString(), "已选择");
        QCOMPARE(model->index(1, 0).data(Qt::AccessibleDescriptionRole).toString(), "生效中");
        QVERIFY(model->index(2, 0).data(Qt::AccessibleDescriptionRole).toString().isEmpty());
        for (int i = 0; i < 3; ++i)
            QVERIFY(!model->index(i, 0).flags().testFlag(Qt::ItemIsEnabled));
    }

    void U01_1_homeShortcutsAndButtonsUseOnlyCurrentActions() {
        DesktopPages pages({}, [] {});
        HomeCatalog view;
        view.total = 1;
        view.target = "Office";
        view.nodes = {{7, view.target, "HTTP", false, true}};
        CatalogPageActions actions{};
        QStringList calls;
        actions.toggleConnection = [&] { calls << "toggle"; };
        actions.testAll = [&] { calls << "test"; };
        actions.chooseMethod = [&] { calls << "method"; };
        view.probeMethod = "ICMP";
        pages.presentNodes(view, actions);
        auto* window = pages.window();
        window->show();
        QTRY_VERIFY(window->isActiveWindow());
        QAbstractButton* power = nullptr;
        QAbstractButton* measure = nullptr;
        QAbstractButton* method = nullptr;
        for (auto* button : window->findChildren<QAbstractButton*>()) {
            if (button->accessibleName() == "连接") {
                power = button;
            } else if (button->accessibleName() == "连通性测试") {
                measure = button;
            } else if (button->accessibleName() == "测试方法") {
                method = button;
            }
        }
        QVERIFY(power && measure && method);
        QCOMPARE(method->accessibleDescription(), "ICMP");
        pages.focusProbeMethod();
        QCOMPARE(window->focusWidget(), method);
        QTest::keyClick(method, Qt::Key_Space);
        QCOMPARE(calls, QStringList{"method"});
        calls.clear();
        QTest::mouseClick(power, Qt::LeftButton);
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(calls, (QStringList{"toggle", "toggle"}));
        QVERIFY(!power->isChecked());
        QTest::mouseClick(measure, Qt::LeftButton);
        QTest::keyClick(window, Qt::Key_T, Qt::AltModifier);
        QCOMPARE(calls, (QStringList{"toggle", "toggle", "test", "test"}));
        calls.clear();

        actions.toggleConnection = [&] { calls << "cancel start"; };
        view.canCancelConnection = true;
        view.target = "正在连接";
        pages.presentNodes(view, actions);
        QCOMPARE(power->accessibleDescription(), "取消连接");
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(calls, QStringList{"cancel start"});
        calls.clear();
        pages.previewNode("Office", {});
        auto* dialog = QApplication::activeModalWidget();
        QVERIFY(dialog);
        power->click();
        measure->click();
        method->click();
        QTest::keyClick(dialog, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyClick(dialog, Qt::Key_T, Qt::AltModifier);
        QVERIFY(calls.isEmpty());
        pages.dismissConfirmation();
        QTRY_VERIFY(window->isActiveWindow());

        actions.toggleConnection = {};
        view.canCancelConnection = false;
        view.target = "正在取消";
        actions.chooseMethod = {};
        actions.testAll = [&] { calls << "current"; };
        pages.presentNodes(view, actions);
        QVERIFY(power->accessibleDescription().isEmpty() && !power->isChecked());
        QVERIFY(!power->isEnabled() && measure->isEnabled() && !method->isEnabled());
        QTest::keyClick(window, Qt::Key_Enter, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_T, Qt::AltModifier);
        measure->click();
        QCOMPARE(calls, (QStringList{"current", "current"}));
        pages.present(HomePage::routing({}, {}));
        QTest::keyClick(window, Qt::Key_T, Qt::AltModifier);
        QCOMPARE(calls.size(), 2);
    }

    void U01_1_replacingDetailsWithToggleKeepsFocusOnConnectionRow() {
        DesktopPages pages({}, [] {});
        HomeCatalog view;
        view.total = 1;
        view.target = "Office";
        view.nodes = {{7, view.target, "HTTP", false, true}};
        view.connected = true;
        CatalogPageActions actions{};
        actions.showConnection = [] { QFAIL("unexpected details"); };
        actions.testAll = [] { QFAIL("unexpected test"); };
        pages.presentNodes(view, actions);
        auto* window = pages.window();
        window->show();
        QTRY_VERIFY(window->isActiveWindow());
        for (auto* button : window->findChildren<QAbstractButton*>()) {
            if (button->accessibleName() == view.target) {
                button->setFocus();
            }
        }
        QVERIFY(window->focusWidget());
        QCOMPARE(window->focusWidget()->accessibleName(), view.target);
        actions.showConnection = {};
        actions.toggleConnection = [] { QFAIL("unexpected toggle"); };
        view.connected = false;
        pages.presentNodes(view, actions);
        QVERIFY(window->focusWidget());
        QCOMPARE(window->focusWidget()->accessibleName(), "连接");
        actions.toggleConnection = {};
        actions.showConnection = [] { QFAIL("unexpected details"); };
        view.connected = true;
        pages.presentNodes(view, actions);
        QVERIFY(window->focusWidget());
        QCOMPARE(window->focusWidget()->accessibleName(), view.target);
    }

    void routing_opensGroupsOnlyAndReturnsOneLevel() {
        int groups = 0;
        int backs = 0;
        auto page = HomePage::routing([&] { ++backs; }, [&] { ++groups; });
        QCOMPARE(page.root, RootPage::Home);
        QCOMPARE(page.title, "全局路由");
        QVERIFY(page.back && !page.add && !page.showSave);
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list);
        for (int row = 0; row < list->model()->rowCount(); ++row) {
            const auto index = list->model()->index(row, 0);
            const bool available = index.data().toString() == "分组";
            QCOMPARE(index.flags().testFlag(Qt::ItemIsEnabled), available);
            if (available) {
                list->setCurrentIndex(index);
                QTest::keyClick(list, Qt::Key_Return);
            }
        }
        QCOMPARE(groups, 1);
        QCOMPARE(backs, 0);
        auto child = HomePage::groups([&] { ++backs; });
        QCOMPARE(child.root, RootPage::Home);
        QCOMPARE(child.title, "分组");
        QVERIFY(child.back && !child.add && !child.showSave);
        child.back();
        QCOMPARE(backs, 1);
        page.back();
        QCOMPARE(backs, 2);
    }

    void delayedTypeChange_cannotEnableNextEditor() {
        DesktopPages pages({}, [] {});
        pages.window()->show();
        auto preview = [](auto) { QFAIL("unexpected preview"); };
        pages.editNode(NodeEditorStart::Subscription, [] {}, preview);
        auto* oldType = pages.window()->findChild<QComboBox*>("nodeType");
        QVERIFY(oldType);
        pages.editNode(NodeEditorStart::Subscription, [] {}, preview);
        oldType->setCurrentText("HTTP");
        for (auto* button : pages.window()->findChildren<QToolButton*>()) {
            if (button->accessibleName() == "保存") {
                QVERIFY(!button->isEnabled());
                return;
            }
        }
        QFAIL("missing save action");
    }

    void previewEndingOnNewEditor_doesNotFocusReusedSaveButton() {
        DesktopPages pages({}, [] {});
        auto* window = pages.window();
        auto preview = [](auto) { QFAIL("unexpected preview"); };
        pages.editNode(NodeEditorStart::Manual, [] {}, preview);
        window->show();
        QTRY_VERIFY(window->isActiveWindow());
        pages.setCanEdit(false);
        pages.previewNode("Office",
                          [&](bool) { pages.editNode(NodeEditorStart::Manual, [] {}, preview); });
        auto* dialog = QApplication::activeModalWidget();
        QVERIFY(dialog);
        QTest::keyClick(dialog, Qt::Key_Escape);
        QTRY_VERIFY(window->isActiveWindow());
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(stack && stack->currentWidget());
        QVERIFY(stack->currentWidget()->isAncestorOf(window->focusWidget()));
    }

    void confirmedHome_measuresTenRowsAndEscapesPlainText() {
        DesktopPages pages({}, [] {});
        HomeCatalog view;
        view.total = 12;
        view.canWrite = true;
        view.target = QString(300, 'A');
        for (std::uint64_t id = 1; id <= 12; ++id) {
            view.nodes.push_back({id, QString(300, 'A'), "HTTP", false, id == 1});
        }
        pages.presentNodes(view, {});
        auto* window = pages.window();
        window->show();
        auto* tree = window->findChild<QTreeView*>("nodeList");
        auto* stack = window->findChild<QStackedWidget*>();
        auto* toolbar = window->findChild<QWidget*>("nodeToolbar");
        auto* controls = window->findChild<QWidget*>("connectionControls");
        QVERIFY(tree && stack && toolbar && controls);
        QCOMPARE(stack->contentsMargins().right(), 9);
        QCOMPARE(controls->height(), 114);
        QCOMPARE(toolbar->height(), 40);
        const auto group = tree->model()->index(0, 0);
        const auto first = tree->model()->index(0, 0, group);
        const auto rect = tree->visualRect(first);
        QCOMPARE(rect.height(), 38);
        QCOMPARE(tree->viewport()->mapTo(window, rect.topLeft()).y(), 262);
        QCOMPARE((tree->viewport()->height() - rect.y()) / rect.height(), 10);
        QCOMPARE(first.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        window->resize(660, 480);
        const auto details = tree->model()->index(0, 2, group);
        QVERIFY(tree->visualRect(details).width() >= 28);
        QVERIFY(tree->visualRect(details).right() < tree->viewport()->width());
        int attempts = 0;
        pages.previewNode("<b>测试</b>", [&](bool) { ++attempts; });
        auto* dialog = window->findChild<QDialog*>("httpPreview");
        QVERIFY(dialog);
        auto* label = dialog->findChild<QLabel*>();
        QVERIFY(label);
        QCOMPARE(label->textFormat(), Qt::PlainText);
        QVERIFY(label->text().startsWith("<b>测试</b>"));
        pages.dismissConfirmation();
        dialog->accept();
        QCOMPARE(attempts, 0);
    }

    void emptyCatalog_offersOnlyImportEntries() {
        int add = 0;
        int subscribe = 0;
        int manual = 0;
        int samples = 0;
        auto page = HomePage::emptyCatalog(
            {[&] { ++add; }, [&] { ++subscribe; }, [&] { ++manual; }, {}, [&] { ++samples; }});
        QCOMPARE(page.root, RootPage::Home);
        QCOMPARE(page.title, "nuclearboat");
        QVERIFY(!page.hasNodeList);
        auto* list = qobject_cast<QTreeView*>(page.body.get());
        QVERIFY(list);
        QCOMPARE(list->accessibleName(), "节点导入");
        list->resize(480, 240);
        list->show();
        const QStringList entries{"添加订阅", "手动添加节点", "扫描二维码（演示）", "从文件导入"};
        QCOMPARE(list->model()->rowCount(), entries.size());
        for (int row = 0; row < entries.size(); ++row) {
            const auto entry = list->model()->index(row, 0);
            QCOMPARE(entry.data().toString(), entries.at(row));
            QVERIFY(entry.data(Qt::AccessibleDescriptionRole).toString().isEmpty());
            QCOMPARE(entry.flags().testFlag(Qt::ItemIsEnabled), row < 3);
            const auto hit = list->visualRect(entry).center();
            QCOMPARE(list->indexAt(hit), entry);
            QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, hit);
            QCOMPARE(subscribe, 1);
            QCOMPARE(manual, row == 0 ? 0 : 1);
            QCOMPARE(samples, row < 2 ? 0 : 1);
        }
        QCOMPARE(add, 0);
        QVERIFY(page.add && !page.back && !page.save && !page.search);
        page.add();
        QCOMPARE(add, 1);
        QCOMPARE(subscribe, 1);
        QCOMPARE(manual, 1);
    }

    void addNode_replacesRootActionWithBack() {
        auto child = HomePage::addNode([] {});
        QVERIFY(child.back);
        QVERIFY(child.showSave);
        QVERIFY(!child.add);
        QCOMPARE(child.root, RootPage::Home);
    }
};

QTEST_MAIN(HomePageTests)
#include "home.unit-tests.moc"
