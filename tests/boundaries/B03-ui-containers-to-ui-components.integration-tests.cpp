// B03-1、B03-2 · 真实树格、工具带与开关只记录本地意图，不触发真实业务。
// 验证　CTest 运行 B03-ui-containers-to-ui-components.integration-tests.cpp 对应目标。
#include "connection-controls.hpp"
#include "input-controls.hpp"
#include "list-row.hpp"
#include "node-list.hpp"

#include <QAccessible>
#include <QApplication>
#include <QDebug>
#include <QImage>
#include <QScopeGuard>
#include <QToolButton>
#include <QTreeView>
#include <QWindow>
#include <QtTest/QTest>

#include <cstdint>
#include <utility>

using namespace nuclearboat::ui::containers;
using AccessibleAction = QAccessibleActionInterface;

class ContainersComponentsTests final : public QObject {
    Q_OBJECT

private slots:
    void sameNode_activatesEachColumnOnceByMouseKeyboardAndAccessibleAction() {
        QList<std::pair<int, std::uint64_t>> calls;
        NodeListActions actions{};
        actions.select = [&](auto id) { calls.append({0, id}); };
        actions.testLatency = [&](auto id) { calls.append({1, id}); };
        actions.details = [&](auto id) { calls.append({2, id}); };
        NodeList list(std::move(actions));
        NodeListView view;
        view.canSelect = true;
        view.total = 2;
        const QString name(120, QChar(u'测'));
        const std::uint64_t target = 0x10000002aULL;
        view.rows = {{42, name, "HTTP", false, true}, {target, name, "HTTP", false, false}};
        list.resize(480, 250);
        list.present(view);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        tree->setFocus();
        QTRY_VERIFY(tree->hasFocus());
        auto* accessible = QAccessible::queryAccessibleInterface(tree);
        QVERIFY(accessible && accessible->tableInterface());
        QCOMPARE(accessible->role(), QAccessible::Tree);
        auto* table = accessible->tableInterface();
        QCOMPARE(table->columnCount(), 3);
        QCOMPARE(table->rowCount(), 3);
        const auto group = tree->model()->index(0, 0);
        const auto first = tree->model()->index(1, 0, group);
        for (int column = 0; column < 3; ++column) {
            const auto cell = first.siblingAtColumn(column);
            const QPoint center = tree->visualRect(cell).center();
            QVERIFY(tree->viewport()->rect().contains(center));
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, center);
            QCOMPARE(calls.size(), column + 1);
            QCOMPARE(calls.back().first, column);
            QCOMPARE(calls.back().second, target);
        }
        calls.clear();
        tree->setCurrentIndex(first);
        for (int column = 0; column < 3; ++column) {
            if (column) {
                QTest::keyClick(tree, Qt::Key_Tab);
            }
            QCOMPARE(tree->currentIndex(), first.siblingAtColumn(column));
            QCOMPARE(calls.size(), column);
            QTest::keyClick(tree, column == 1 ? Qt::Key_Space : Qt::Key_Return);
            QCOMPARE(calls.size(), column + 1);
            QCOMPARE(calls.back().first, column);
            QCOMPARE(calls.back().second, target);
        }
        calls.clear();
        const QStringList labels{name, name + "，测速", name + "，详情"};
        for (int column = 0; column < 3; ++column) {
            auto* item = table->cellAt(2, column);
            QVERIFY(item && item->isValid() && item->actionInterface());
            QCOMPARE(item->text(QAccessible::Name), labels[column]);
            QCOMPARE(item->role(), column == 0 ? QAccessible::TreeItem : QAccessible::Button);
            QVERIFY(!item->state().disabled);
            QVERIFY(!item->state().selected);
            const auto center = tree->viewport()->mapToGlobal(
                tree->visualRect(first.siblingAtColumn(column)).center());
            QCOMPARE(accessible->childAt(center.x(), center.y()), item);
            QCOMPARE(accessible->child(accessible->indexOfChild(item)), item);
            QVERIFY(item->tableCellInterface());
            QCOMPARE(item->tableCellInterface()->columnIndex(), column);
            QCOMPARE(item->tableCellInterface()->rowIndex(), 2);
            auto* action = item->actionInterface();
            QVERIFY(action->actionNames().contains(AccessibleAction::pressAction()));
            action->doAction(AccessibleAction::setFocusAction());
            QCOMPARE(accessible->focusChild(), item);
            QVERIFY(item->state().focused);
            QCOMPARE(calls.size(), column);
            action->doAction(AccessibleAction::pressAction());
            QCOMPARE(calls.size(), column + 1);
            QCOMPARE(calls.back().first, column);
            QCOMPARE(calls.back().second, target);
        }
        QCOMPARE(table->selectedRows(), QList<int>{1});
        const auto oldAction = QAccessible::uniqueId(table->cellAt(2, 2));
        std::swap(view.rows[0], view.rows[1]);
        list.present(view);
        QCOMPARE(calls.size(), 3);
        // 重排时，旧接口可以失效或跟随原 ID，绝不能操作占据旧位置的同名节点。
        if (auto* old = QAccessible::accessibleInterface(oldAction); old && old->isValid()) {
            QVERIFY(old->actionInterface());
            old->actionInterface()->doAction(AccessibleAction::pressAction());
            QCOMPARE(calls.size(), 4);
            QCOMPARE(calls.back().second, target);
        }
        QCOMPARE(accessible->focusChild(), table->cellAt(1, 2));
        QCOMPARE(table->selectedRows(), QList<int>{2});
        calls.clear();
        auto* moved = table->cellAt(1, 2);
        QVERIFY(moved && moved->actionInterface());
        moved->actionInterface()->doAction(AccessibleAction::pressAction());
        QCOMPARE(calls.size(), 1);
        QCOMPARE(calls.back().first, 2);
        QCOMPARE(calls.back().second, target);
    }

    void accessibleState_separatesGroupExpansionFromConfirmedSelection() {
        int folds = 0;
        int requests = 0;
        NodeListActions actions{};
        actions.expand = [&](bool expanded) {
            QVERIFY(!expanded);
            ++folds;
        };
        actions.select = [&](auto) { ++requests; };
        NodeList list(std::move(actions));
        NodeListView view;
        view.total = 1;
        view.rows = {{1, "A", "HTTP", false, true}};
        list.present(view);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* accessible = QAccessible::queryAccessibleInterface(tree);
        QVERIFY(accessible && accessible->tableInterface());
        auto* table = accessible->tableInterface();
        auto* group = table->cellAt(0, 0);
        auto* selected = table->cellAt(1, 0);
        auto* latency = table->cellAt(1, 1);
        QVERIFY(group && selected && latency);
        QVERIFY(group->state().expanded && !group->state().selected);
        QVERIFY(selected->state().selected && !selected->state().expandable);
        QVERIFY(selected->text(QAccessible::Description).contains("HTTP"));
        QVERIFY(latency->text(QAccessible::Name).contains("不可用"));
        for (auto* item : {selected, latency}) {
            QVERIFY(item->state().disabled);
            QVERIFY(item->actionInterface());
            QVERIFY(item->actionInterface()->actionNames().isEmpty());
            item->actionInterface()->doAction(AccessibleAction::pressAction());
        }
        QCOMPARE(requests, 0);
        QVERIFY(group->actionInterface());
        QVERIFY(group->actionInterface()->actionNames().contains(AccessibleAction::toggleAction()));
        group->actionInterface()->doAction(AccessibleAction::toggleAction());
        QCOMPARE(folds, 1);
        QVERIFY(group->state().expanded);
        view.expanded = false;
        list.present(view);
        QCOMPARE(folds, 1);
        QCOMPARE(table->rowCount(), 1);
        QVERIFY(!table->cellAt(1, 0));
        group = table->cellAt(0, 0);
        QVERIFY(group && group->state().collapsed && !group->state().selected);
        view.expanded = true;
        list.present(view);
        QVERIFY(table->cellAt(1, 0) && table->cellAt(1, 0)->state().selected);
        QCOMPARE(requests, 0);
    }

    void updatingLatency_keepsDetailsFocusWithoutAnnouncements() {
        static QList<QAccessible::Event> events;
        static QAccessibleInterface* focused = nullptr;
        const bool wasActive = QAccessible::isActive();
        QAccessible::setActive(true);
        const auto previous = QAccessible::installUpdateHandler([](QAccessibleEvent* event) {
            events.append(event->type());
            if (event->type() == QAccessible::Focus && event->child() >= 0) {
                focused = event->accessibleInterface();
            }
        });
        const auto restore = qScopeGuard([&] {
            QAccessible::installUpdateHandler(previous);
            QAccessible::setActive(wasActive);
            events.clear();
            focused = nullptr;
        });
        NodeListActions actions{};
        actions.details = [](auto) {};
        actions.testLatency = [](auto) {};
        NodeList list(std::move(actions));
        NodeListView view;
        view.total = 2;
        view.rows = {{8, "A", "HTTP", false, true}, {9, "B", "HTTP", false, false}};
        list.present(view);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        tree->setFocus();
        QTRY_VERIFY(tree->hasFocus());
        auto* accessible = QAccessible::queryAccessibleInterface(tree);
        QVERIFY(accessible && accessible->tableInterface());
        auto* details = accessible->tableInterface()->cellAt(1, 2);
        auto* latency = accessible->tableInterface()->cellAt(1, 1);
        QVERIFY(details && details->actionInterface() && latency);
        events.clear();
        details->actionInterface()->doAction(AccessibleAction::setFocusAction());
        QTRY_VERIFY(events.contains(QAccessible::Focus));
        QCOMPARE(focused, details);
        QCOMPARE(accessible->focusChild(), details);
        events.clear();
        for (const auto& value : {"测试中", "123 ms", "超时"}) {
            view.rows[0].latency = value;
            view.rows[1].latency = value;
            list.present(view);
            QCoreApplication::processEvents();
            QCOMPARE(latency->text(QAccessible::Value), value);
            QCOMPARE(accessible->focusChild(), details);
            QVERIFY(details->state().focused);
        }
        QVERIFY(events.contains(QAccessible::TableModelChanged));
        for (const auto type :
             {QAccessible::Focus, QAccessible::ActiveDescendantChanged, QAccessible::NameChanged,
              QAccessible::DescriptionChanged, QAccessible::ValueChanged, QAccessible::Announcement,
              QAccessible::Alert}) {
            QVERIFY2(!events.contains(type), qPrintable(QString("意外的可访问事件 %1").arg(type)));
        }
    }

    void groupGap_hasNoAccessibleActionAndCellLifetimeEndsWithView() {
        QAccessible::Id cellId = 0;
        QList<std::uint64_t> updates;
        {
            NodeListActions actions{};
            actions.refreshGroup = [&](auto id) { updates.append(id); };
            NodeList list(std::move(actions));
            NodeListView view;
            view.groups = {{1, "订阅", {{1, "A", "HTTP", false, false}}, 1, true, true},
                           {2, "订阅", {}, 0, true, true}};
            list.resize(480, 250);
            list.present(view);
            list.show();
            auto* tree = list.findChild<QTreeView*>("nodeList");
            QVERIFY(tree);
            auto* accessible = QAccessible::queryAccessibleInterface(tree);
            QVERIFY(accessible && accessible->tableInterface());
            auto* update = accessible->tableInterface()->cellAt(2, 1);
            QVERIFY(update && update->actionInterface());
            cellId = QAccessible::uniqueId(update);
            const auto rect = update->rect();
            QCOMPARE(rect.height(), nuclearboat::ui::components::ListRowLayout::height);
            QVERIFY(!accessible->childAt(rect.center().x(), rect.top() - 1));
            QCOMPARE(accessible->childAt(rect.center().x(), rect.top()), update);
            update->actionInterface()->doAction(AccessibleAction::pressAction());
            QCOMPARE(updates, QList<std::uint64_t>{2});
        }
        QVERIFY(!QAccessible::accessibleInterface(cellId));
    }

    void refreshAll_toolbarButtonSharesOneIntentAcrossInputMethods() {
        int updates = 0;
        NodeListActions actions{};
        actions.refreshAll = [&] { ++updates; };
        NodeList list(std::move(actions));
        NodeListView view;
        view.groups = {{7, "订阅", {}, 0, true, true}};
        list.resize(480, 250);
        list.present(view);
        list.show();
        auto* button = list.findChild<QToolButton*>("refreshAll");
        QVERIFY(button && button->isVisible() && button->isEnabled());
        QTest::mouseClick(button, Qt::LeftButton);
        QCOMPARE(updates, 1);
        button->setFocus();
        QTRY_VERIFY(button->hasFocus());
        QTest::keyClick(button, Qt::Key_Backtab, Qt::ShiftModifier);
        QVERIFY(QApplication::focusWidget());
        QCOMPARE(QApplication::focusWidget()->accessibleName(), "搜索");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backtab, Qt::ShiftModifier);
        QVERIFY(QApplication::focusWidget());
        QCOMPARE(QApplication::focusWidget()->accessibleName(), "排序");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
        QVERIFY(QApplication::focusWidget());
        QCOMPARE(QApplication::focusWidget()->accessibleName(), "搜索");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
        QVERIFY(button->hasFocus());
        QTest::keyClick(button, Qt::Key_Tab);
        QVERIFY(QApplication::focusWidget());
        QCOMPARE(QApplication::focusWidget()->accessibleName(), "更多");
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backtab, Qt::ShiftModifier);
        QVERIFY(button->hasFocus());
        QTest::keyClick(button, Qt::Key_Space);
        QCOMPARE(updates, 2);
        auto* accessible = QAccessible::queryAccessibleInterface(button);
        QVERIFY(accessible && accessible->actionInterface());
        QCOMPARE(accessible->text(QAccessible::Name), "全部更新");
        QCOMPARE(accessible->role(), QAccessible::Button);
        auto* action = accessible->actionInterface();
        QVERIFY(action->actionNames().contains(AccessibleAction::pressAction()));
        action->doAction(AccessibleAction::pressAction());
        QTRY_COMPARE(updates, 3);
    }

    void confirmReturn_preservesGeometryAndSeparatesAccessibleActions_data() {
        QTest::addColumn<int>("width");
        QTest::newRow("default") << 720;
        QTest::newRow("minimum") << 456;
    }

    void confirmReturn_preservesGeometryAndSeparatesAccessibleActions() {
        using nuclearboat::ui::components::ListRowLayout;
        QFETCH(int, width);
        QStringList intents;
        ConnectionActions actions{};
        actions.showDetails = [&] { intents << "详情"; };
        actions.toggle = [&] { intents << "开关"; };
        actions.showRouting = [&] { intents << "路由"; };
        ConnectionControls controls(actions);
        const auto longName = QStringLiteral("東京 Montréal <A&B> ").repeated(16);
        controls.resize(width, 114);
        controls.present(longName, false, true);
        controls.show();
        QTRY_VERIFY(controls.isActiveWindow());
        QCOMPARE(controls.height(), 3 * ListRowLayout::height);
        const auto row = ListRowLayout::measure(width, 11 + 40, false);
        auto* name = qobject_cast<QToolButton*>(controls.childAt(row.title.center()));
        auto* power = qobject_cast<QAbstractButton*>(controls.childAt(width - 31, 19));
        auto* route = controls.childAt(41, 57);
        auto* test = controls.childAt(41, 95);
        QVERIFY(name && power && route && test);
        const QRect switchRect(width - 51, 7, 40, 24);
        const auto verifyLayout = [&] {
            QCOMPARE(name->geometry(), row.leadingArea());
            QCOMPARE(power->geometry(), switchRect);
            QVERIFY(!name->geometry().intersects(power->geometry()));
            QCOMPARE(route->geometry(), QRect(0, 38, width - 11, 38));
            QCOMPARE(test->geometry(), QRect(0, 76, width - 11 - 28, 38));
            QCOMPARE(controls.childAt(switchRect.left() - 1, 19), name);
            QCOMPARE(controls.childAt(switchRect.left(), 19), power);
        };
        verifyLayout();
        auto* details = QAccessible::queryAccessibleInterface(name);
        auto* toggle = QAccessible::queryAccessibleInterface(power);
        QVERIFY(details && details->actionInterface() && toggle && toggle->actionInterface());
        QCOMPARE(details->role(), QAccessible::Button);
        QCOMPARE(details->text(QAccessible::Name), longName);
        QCOMPARE(toggle->role(), QAccessible::CheckBox);
        QCOMPARE(toggle->text(QAccessible::Name), "连接");
        QVERIFY(toggle->state().checkable && !toggle->state().checked);
        QVERIFY(!details->rect().intersects(toggle->rect()));
        name->setFocus();
        QTRY_VERIFY(details->state().focused);
        const auto text = controls.grab(row.title).toImage();
        QTest::keyClick(controls.windowHandle(), Qt::Key_Tab);
        QVERIFY(power->hasFocus() && toggle->state().focused);
        QCOMPARE(controls.grab(row.title).toImage(), text);
        const auto image = power->grab().toImage();
        QCOMPARE(image.pixelColor(image.width() / 2, 0), QColor("#72b1fc"));

        // 在操作中撤回许可。已拿到的可访问动作也要按当前模型重新检查。
        QTest::keyPress(controls.windowHandle(), Qt::Key_Space);
        QVERIFY(power->isDown());
        controls.present("正在核查", false, false);
        QTest::keyRelease(controls.windowHandle(), Qt::Key_Space);
        verifyLayout();
        QVERIFY(name->hasFocus() && details->state().focused);
        QCOMPARE(details->text(QAccessible::Name), "正在核查");
        QVERIFY(toggle->state().disabled && toggle->actionInterface()->actionNames().isEmpty());
        QTest::keyClick(controls.windowHandle(), Qt::Key_Tab);
        QVERIFY(route->hasFocus());
        QTest::keyClick(controls.windowHandle(), Qt::Key_Backtab, Qt::ShiftModifier);
        QVERIFY(name->hasFocus());
        QTest::mouseClick(controls.windowHandle(), Qt::LeftButton, {}, switchRect.center());
        QTest::keyClick(power, Qt::Key_Return);
        QTest::keyClick(power, Qt::Key_Space);
        toggle->actionInterface()->doAction(AccessibleAction::toggleAction());
        QVERIFY(intents.isEmpty());
        controls.present(longName, false, true);
        verifyLayout();
        QVERIFY(!toggle->state().disabled && !toggle->state().checked);
        QVERIFY(!power->isDown() && intents.isEmpty());

        const auto press = AccessibleAction::pressAction();
        const auto change = AccessibleAction::toggleAction();
        QVERIFY(details->actionInterface()->actionNames().contains(press));
        details->actionInterface()->doAction(press);
        QTRY_COMPARE(intents, QStringList{"详情"});
        QVERIFY(toggle->actionInterface()->actionNames().contains(change));
        toggle->actionInterface()->doAction(AccessibleAction::setFocusAction());
        QVERIFY(power->hasFocus());
        toggle->actionInterface()->doAction(change);
        QCOMPARE(intents, (QStringList{"详情", "开关"}));
        QVERIFY(!power->isChecked() && !toggle->state().checked);
        controls.present(longName, true, true);
        QVERIFY(power->isChecked() && toggle->state().checked && power->hasFocus());
        QCOMPARE(intents, (QStringList{"详情", "开关"}));
        qInfo() << "B03-2 DPR" << controls.devicePixelRatioF() << name->geometry()
                << power->geometry() << "disabled=0 details=1 toggle=1 confirmed=1";
    }
};

QTEST_MAIN(ContainersComponentsTests)
#include "B03-ui-containers-to-ui-components.integration-tests.moc"
