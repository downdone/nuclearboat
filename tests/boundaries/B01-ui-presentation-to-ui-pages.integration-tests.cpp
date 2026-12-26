// B01-2 · B01-ui-presentation-to-ui-pages　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 B01-ui-presentation-to-ui-pages.integration-tests.cpp 对应目标。
#include "../support/desktop-screenshot.hpp"
#include "home.hpp"
#include "view-state.hpp"
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QStackedWidget>
#include <QTextEdit>
#include <QToolButton>
#include <QTreeView>
#include <QWidget>
#include <QtTest/QTest>

using namespace nuclearboat::ui::presentation;

class PresentationPagesTests final : public QObject {
    Q_OBJECT

    static QToolButton* visibleAction(QWidget* window, const QString& name) {
        for (auto* button : window->findChildren<QToolButton*>()) {
            if (button->isVisible() && button->accessibleName() == name)
                return button;
        }
        return nullptr;
    }

private slots:
    void rebuiltPauseNeedsAPlanAndOffersOnlyResumeOrCancel() {
        CatalogView state;
        state.nodes = {{7, "First", "HTTP"}};
        state.selected = 7;
        state.canToggleConnection = true;
        state.pause = ConnectionPauseView{41, "09:05", 5};
        CatalogActions actions;
        actions.toggleConnection = [] { QFAIL("Paused actions need a matching plan"); };
        actions.resolvePause = [](auto, auto) { QFAIL("Unbound window delivered an action"); };
        {
            ViewState old([] {});
            old.bindCatalog(actions);
            old.presentCatalog(state);
            old.show();
            auto* row = visibleAction(old.window(), "暂停至 09:05");
            QVERIFY(row && row->isEnabled());
            old.bindCatalog({});
            row->click();
        }
        for (bool keyboard : {false, true}) {
            ViewState view([] {});
            auto paused = state;
            int requests = 0;
            actions.resolvePause = [&](ConnectionPauseView plan, PauseAction action) {
                QVERIFY(plan == state.pause);
                QVERIFY(action == PauseAction::Cancel);
                ++requests;
                paused.busy = true;
                paused.canToggleConnection = false;
                paused.pauseAction = action;
                view.presentCatalog(paused);
            };
            view.bindCatalog(actions);
            paused.pause->pauseId = 0;
            view.presentCatalog(paused);
            view.show();
            auto* window = view.window();
            window->activateWindow();
            QTRY_VERIFY(window->isActiveWindow());
            auto* row = window->findChild<QToolButton*>("connectionTarget");
            auto* power = window->findChild<QAbstractButton*>("connectionSwitch");
            QVERIFY(row && power && !row->isEnabled() && !power->isEnabled());
            paused = state;
            view.presentCatalog(paused);
            QCOMPARE(row->accessibleName(), "暂停至 09:05");
            QVERIFY(row->isEnabled() && power->isEnabled() && power->isChecked());
            if (keyboard)
                QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
            else
                power->click();
            QTRY_COMPARE(requests, 1);
            QVERIFY(!row->isEnabled() && !power->isEnabled() && power->isChecked());
            QCOMPARE(row->accessibleName(), "暂停至 09:05");
            auto* status = window->findChild<QLabel*>("catalogFeedback");
            QVERIFY(status && status->isVisible());
            QCOMPARE(status->text(), "正在取消暂停");
            paused = state;
            paused.pause.reset();
            paused.available = true;
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(paused);
            QCOMPARE(row->accessibleName(), "First");
            QVERIFY(!row->isEnabled() && !power->isChecked() && power->isEnabled());
            QCOMPARE(requests, 1);
        }
    }

    void leavingListEditingRestoresOrdinaryHomeActions() {
        CatalogView state;
        state.available = true;
        state.nodes = {{1, "A", "HTTP"}, {2, "B", "HTTP"}};
        state.selected = 1;
        ViewState view([] {});
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        QTRY_VERIFY(window->isActiveWindow());
        for (auto* action : window->findChildren<QAction*>())
            if (action->text() == "编辑节点列表")
                action->trigger();
        QVERIFY(visibleAction(window, "完成"));
        visibleAction(window, "设置")->click();
        QVERIFY(!visibleAction(window, "完成"));
        visibleAction(window, "首页")->click();
        QVERIFY(visibleAction(window, "添加节点") && !visibleAction(window, "完成"));
    }

    void offlineReferenceRestoresTwoLevelsOfFocus() {
        ViewState view([] {});
        view.show();
        auto* window = view.window();
        window->resize(660, 480);
        window->activateWindow();
        QTRY_VERIFY(window->isActiveWindow());
        QTest::keyClick(window, Qt::Key_4, Qt::AltModifier);
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(stack);
        auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
        QVERIFY(list());
        const auto row = list()->model()->rowCount() - 1;
        list()->setCurrentIndex(list()->model()->index(row, 0));
        QTest::keyClick(list(), Qt::Key_Return);
        for (int i = 0; i < 3; ++i) {
            QVERIFY(list() && list()->objectName() == "aboutDocuments");
            list()->setCurrentIndex(list()->model()->index(i, 0));
            QTest::keyClick(list(), Qt::Key_Return);
            auto* reader = qobject_cast<QTextEdit*>(stack->currentWidget());
            QVERIFY(reader && reader->isReadOnly() && !visibleAction(window, "保存"));
            QTRY_VERIFY(reader->hasFocus());
            if (QApplication::platformName() == "windows" || window->devicePixelRatioF() == 1.0)
                QVERIFY(nuclearboat::tests::recordScreenshot(
                    QString("references/") + QApplication::platformName() +
                        QString("-%1.png").arg(i),
                    window->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
            QTest::keyClick(reader, Qt::Key_Escape);
            QVERIFY(list() && list()->hasFocus() && list()->currentIndex().row() == i);
        }
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(list() && list()->hasFocus());
        QCOMPARE(list()->currentIndex().data().toString(), "关于 nuclearboat");
    }

    void groupsReturnThroughRoutingToSemanticCell() {
        CatalogView state;
        state.available = true;
        state.routingAvailable = true;
        state.routing.choices = {{"配置", true, true}};
        state.routing.groupsAvailable = true;
        state.groups = {{42, "Pacific"}};
        for (std::uint64_t i = 1; i <= 50; ++i)
            state.nodes.push_back({i, "A " + std::to_string(i), "HTTP", false, 42});
        state.selected = 7;
        int selections = 0;
        CatalogActions actions;
        actions.select = [&](auto) { ++selections; };
        ViewState view([] {});
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        QTRY_VERIFY(window->isActiveWindow());
        auto* title = window->findChild<QLabel*>("pageTitle");
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(stack && title);
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
        auto* search = window->findChild<QLineEdit*>("nodeSearch");
        QVERIFY(search && search->isVisible());
        QTest::keyClicks(search, "HTTP");
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        const auto cell = model->index(24, 2, model->index(0, 0));
        tree->setCurrentIndex(cell);
        tree->scrollTo(cell, QAbstractItemView::PositionAtCenter);
        const auto offset = tree->visualRect(cell).top();
        QVERIFY(offset > 0);
        auto* route = visibleAction(window, "全局路由");
        QVERIFY(route && route->isEnabled());
        route->click();
        QCOMPARE(title->accessibleName(), "全局路由");
        QVERIFY(!visibleAction(window, "保存"));
        auto* list = qobject_cast<QTreeView*>(stack->currentWidget());
        QVERIFY(list);
        const auto matches = list->model()->match(list->model()->index(0, 0), Qt::DisplayRole,
                                                  QString("分组"), 1, Qt::MatchExactly);
        QCOMPARE(matches.size(), 1);
        list->setCurrentIndex(matches.front());
        QTest::keyClick(list, Qt::Key_Return);
        QCOMPARE(title->accessibleName(), "分组");
        // 页面已拆卸但 deleteLater 尚未执行，排队的旧页搜索不应替换分组。
        QMetaObject::invokeMethod(search, "textEdited", Qt::QueuedConnection,
                                  Q_ARG(QString, QString("old")));
        QCoreApplication::sendPostedEvents(search, QEvent::MetaCall);
        QCOMPARE(title->accessibleName(), "分组");
        std::swap(state.nodes[24], state.nodes[30]);
        view.presentCatalog(state);
        window->resize(820, 600);
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(title->accessibleName(), "全局路由");
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(title->accessibleName(), "nuclearboat");
        tree = stack->currentWidget()->findChild<QTreeView*>("nodeList");
        search = stack->currentWidget()->findChild<QLineEdit*>("nodeSearch");
        QVERIFY(tree && search);
        QCOMPARE(search->text(), "HTTP");
        // 焦点回到路由入口，列表单独保留原节点、动作列和像素偏移。
        QTRY_VERIFY(visibleAction(window, "全局路由") &&
                    visibleAction(window, "全局路由")->hasFocus());
        const auto restored = tree->currentIndex();
        QCOMPARE(restored.column(), 2);
        QCOMPARE(restored.row(), 30);
        QCOMPARE(restored.siblingAtColumn(0).data().toString(), "A 25");
        QCOMPARE(tree->visualRect(restored).top(), offset);
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(search->isHidden() && search->text().isEmpty());
        QCOMPARE(selections, 0);
    }

    void tabSwitchKeepsOnlyRemarkUntilBack() {
        ViewState view([] {});
        CatalogActions actions;
        actions.preview = [](auto) { QFAIL("unexpected preview"); };
        actions.confirm = [] { QFAIL("unexpected commit"); };
        actions.discard = [] { QFAIL("no candidate to release"); };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        CatalogView state;
        state.available = true;
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        QTRY_VERIFY(window->isActiveWindow());
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(stack);
        for (int round = 0; round < 3; ++round) {
            QTest::keyClick(window, Qt::Key_N, Qt::AltModifier);
            auto* body = stack->currentWidget();
            auto* type = body->findChild<QComboBox*>("nodeType");
            auto* remark = body->findChild<QLineEdit*>("httpRemark");
            auto* host = body->findChild<QLineEdit*>("httpServer");
            QVERIFY(type && remark && host);
            type->setCurrentText("HTTP");
            QCOMPARE(remark->text(), round == 1 ? "Office" : "");
            QVERIFY(host->text().isEmpty());
            if (!round) {
                remark->setText("Office");
                host->setText("host.example");
                QTest::keyClick(window, Qt::Key_3, Qt::AltModifier);
                QTest::keyClick(window, Qt::Key_1, Qt::AltModifier);
            } else {
                QTest::keyClick(window, Qt::Key_Escape);
            }
        }
    }

    void addNode_returnsToHomeOnEscape() {
        nuclearboat::ui::presentation::ViewState view([] {});
        view.setDisconnectedConfirmed(true);
        view.show();
        auto* window = view.window();
        QTRY_VERIFY(window->isActiveWindow());
        auto* title = window->findChild<QLabel*>("pageTitle");
        QVERIFY(title);
        QTest::keyClick(window, Qt::Key_N, Qt::AltModifier);
        QCOMPARE(title->accessibleName(), "添加节点");
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(title->accessibleName(), nuclearboat::ui::pages::HomePage::emptyCatalog({}).title);
    }
};

QTEST_MAIN(PresentationPagesTests)
#include "B01-ui-presentation-to-ui-pages.integration-tests.moc"
