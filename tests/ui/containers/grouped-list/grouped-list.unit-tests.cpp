// U07-1 至 U07-4 · grouped-list　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 grouped-list.unit-tests.cpp 对应目标。
#include "grouped-list.hpp"
#include "node-list.hpp"
#include "node-tree-model.hpp"

#include <QAbstractItemModelTester>
#include <QAccessible>
#include <QApplication>
#include <QDialog>
#include <QScrollBar>
#include <QSignalSpy>
#include <QToolButton>
#include <QtTest/QTest>

#include <algorithm>
#include <utility>

using namespace nuclearboat::ui::containers;

class GroupedListTests final : public QObject {
    Q_OBJECT

private slots:
    void measurementAndRefreshCanBeWithdrawnWithoutLosingTheLastResult() {
        NodeListActions actions{};
        actions.testLatency = [](auto) { QFAIL("Unexpected measurement"); };
        actions.refreshGroup = [](auto) { QFAIL("Unexpected refresh"); };
        NodeList list(std::move(actions));
        NodeListView state;
        state.groups = {
            {8, "Pacific", {{11, "A", "HTTP", true, true, "42 ms"}}, 1, true, true, "12:30"}};
        list.resize(500, 360);
        list.present(state);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        for (bool enabled : {true, false, true}) {
            state.canMeasure = state.canRefreshGroup = enabled;
            list.present(state);
            const auto group = tree->model()->index(0, 0);
            auto latency = tree->model()->index(0, NodeTreeModel::Latency, group);
            QCOMPARE(
                group.siblingAtColumn(NodeTreeModel::Latency).flags().testFlag(Qt::ItemIsEnabled),
                enabled);
            QCOMPARE(latency.flags().testFlag(Qt::ItemIsEnabled), enabled);
            QCOMPARE(latency.data().toString(), "42 ms");
            QCOMPARE(latency.data(Qt::AccessibleTextRole).toString(),
                     enabled ? "A，测速" : "A，测速不可用");
        }
    }

    void checkedTargetCanRequestSelectionAgainWithoutMovingTheMark() {
        std::vector<std::uint64_t> selected;
        NodeListActions actions{};
        actions.select = [&](auto id) { selected.push_back(id); };
        NodeList list(std::move(actions));
        NodeListView state;
        state.total = 2;
        state.canSelect = true;
        state.rows = {{7, "Same", "HTTP", false, true}, {9, "Same", "HTTP", false, false}};
        list.resize(400, 220);
        list.present(state);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        const auto checked = model->index(0, 0, model->index(0, 0));
        tree->setCurrentIndex(checked);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(selected, std::vector<std::uint64_t>{7});
        QCOMPARE(checked.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        QCOMPARE(checked.siblingAtRow(1).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        state.canSelect = false;
        list.present(state);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(selected.size(), 1u);
    }

    void fallbackSwitchNeverChangesItsOwnConfirmedState() {
        int requests = 0;
        for (bool enabled : {false, true}) {
            ActionRow toggle{"Enable fallback",
                             ItemSymbol::None,
                             [&] { ++requests; },
                             {},
                             {},
                             enabled ? RowIndicator::SwitchOn : RowIndicator::SwitchOff,
                             enabled ? "On" : "Off"};
            GroupedList list(std::vector<ActionGroup>{{{}, {toggle}}});
            list.resize(320, 38);
            list.show();
            const auto cell = list.model()->index(0, 0);
            list.setCurrentIndex(cell);
            QTest::keyClick(&list, Qt::Key_Space);
            QTest::mouseClick(list.viewport(), Qt::LeftButton, {}, list.visualRect(cell).center());
            QCOMPARE(cell.data(GroupedList::IndicatorRole).toInt(),
                     static_cast<int>(toggle.indicator));
            QCOMPARE(cell.data(Qt::AccessibleDescriptionRole).toString(), toggle.status);
            toggle.activate = {};
            GroupedList pending(std::vector<ActionGroup>{{{}, {toggle}}});
            const auto locked = pending.model()->index(0, 0);
            QVERIFY(!locked.flags().testFlag(Qt::ItemIsEnabled));
            QCOMPARE(locked.data(Qt::AccessibleDescriptionRole).toString(), toggle.status);
        }
        QCOMPARE(requests, 4);
    }

    void selectedSceneStillAllowsItsIndependentEditAction() {
        int edits = 0, selections = 0;
        ActionRow selected{"家庭 Wi-Fi",           ItemSymbol::None,        {}, {}, "代理 · 生效中",
                           RowIndicator::Selected, "代理 · 已选择 · 生效中"};
        selected.detailsName = "家庭 Wi-Fi，编辑策略";
        selected.showDetails = [&] { ++edits; };
        ActionRow other{"办公网络", ItemSymbol::None, [&] { ++selections; }};
        GroupedList list({{"模拟网络", {selected, other}}});
        list.resize(400, 200);
        list.show();
        const auto scene = list.model()->index(0, 0);
        const auto edit = scene.siblingAtColumn(1);
        QVERIFY(!scene.flags().testFlag(Qt::ItemIsEnabled) &&
                edit.flags().testFlag(Qt::ItemIsEnabled));
        QCOMPARE(edit.data(Qt::AccessibleTextRole).toString(), selected.detailsName);
        QCOMPARE(scene.data(Qt::AccessibleDescriptionRole).toString(), selected.status);
        list.setCurrentIndex(edit);
        QTest::keyClick(&list, Qt::Key_Space);
        const auto area = list.visualRect(edit);
        QTest::mouseClick(list.viewport(), Qt::LeftButton, {},
                          QPoint(area.center().x(), area.bottom() - 18));
        QCOMPARE(edits, 2);
        QCOMPARE(selections, 0);
    }

    void disabledSelectedRowReservesTheCheckmarkBesideItsValue() {
        auto render = [](const QString& value) {
            ActionRow row{"Proxy",
                          ItemSymbol::None,
                          {},
                          {},
                          value,
                          RowIndicator::Selected,
                          "Selected · Active"};
            GroupedList list(std::vector<ActionGroup>{{{}, {row}}});
            list.resize(300, 80);
            list.show();
            const auto rect = list.visualRect(list.model()->index(0, 0));
            return list.viewport()
                ->grab(QRect(rect.right() - 30, rect.bottom() - 35, 29, 34))
                .toImage();
        };
        const auto mark = render({});
        QVERIFY(!mark.isNull());
        QCOMPARE(render("Active"), mark);
        QCOMPARE(render("生效中"), mark);
    }

    void independentDetailsColumnKeepsTheObjectAndExcludesHeadingClicks() {
        int opens = 0, activations = 0;
        ActionRow item{"work.conf", ItemSymbol::None, [&] { ++activations; }};
        item.objectId = 7;
        item.detailsName = "Details";
        item.showDetails = [&] { ++opens; };
        GroupedList list({{{}, {{"Tools", ItemSymbol::Cloud, [] {}}}}, {"Profiles", {item}}});
        list.resize(380, 220);
        list.show();
        QVERIFY(list.isFirstColumnSpanned(0, {}));
        const auto name = list.model()->index(1, 0);
        const auto details = name.siblingAtColumn(1);
        QCOMPARE(details.data(GroupedList::ObjectIdRole).toULongLong(), 7u);
        QVERIFY(list.visualRect(name).right() < list.visualRect(details).left());
        const auto box = list.visualRect(details);
        QTest::mouseClick(list.viewport(), Qt::LeftButton, {},
                          QPoint(box.center().x(), box.top() + 5));
        QCOMPARE(opens, 0);
        QTest::mouseClick(list.viewport(), Qt::LeftButton, {},
                          QPoint(box.center().x(), box.bottom() - 18));
        QCOMPARE(opens, 1);
        QCOMPARE(activations, 0);
        list.setCurrentIndex(name);
        QTest::keyClick(&list, Qt::Key_Space);
        QCOMPARE(activations, 1);
        list.setEnabled(false);
        list.setCurrentIndex(details);
        QTest::keyClick(&list, Qt::Key_Return);
        QCOMPARE(opens, 1);
    }

    void replacementDetailsUseTheFailedGroupIdentityWithoutRenamePermission() {
        int opened = 0;
        NodeListActions actions{};
        actions.renameSubscription = [&](auto id) {
            QCOMPARE(id, 8u);
            ++opened;
        };
        NodeList list(std::move(actions));
        NodeListView view;
        view.groups = {{8, "Pacific", {}, 0, true, true, "12:30", "更新失败", false, true, true},
                       {9, "East", {}, 0, true, true}};
        list.present(view);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        const auto target = tree->model()->index(0, 2);
        QVERIFY(!tree->model()->index(1, 2).flags().testFlag(Qt::ItemIsEnabled));
        QCOMPARE(target.data(Qt::AccessibleTextRole).toString(), "Pacific，订阅详情");
        tree->setCurrentIndex(target);
        QTest::keyClick(tree, Qt::Key_Space);
        QCOMPARE(opened, 1);
        view.groups[0].canReplaceSource = false;
        list.present(view);
        QVERIFY(!target.flags().testFlag(Qt::ItemIsEnabled));
    }

    void singleRefreshKeepsTheGroupTimeAndKeyboardTarget() {
        int calls = 0;
        NodeListActions actions{};
        actions.refreshGroup = [&](auto id) {
            QCOMPARE(id, 8u);
            ++calls;
        };
        actions.expandGroup = [](auto, bool) { QFAIL("Refresh must not fold the group"); };
        NodeList list(std::move(actions));
        NodeListView view;
        view.groups = {{8, "Pacific", {{11, "A", "HTTP", true, true}}, 1, true, true, "12:30"},
                       {9, "本地", {{12, "B", "HTTP", false, false}}, 1}};
        list.resize(500, 360);
        list.present(view);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        const auto group = tree->model()->index(0, 0);
        const auto refresh = group.siblingAtColumn(NodeTreeModel::Latency);
        const auto local = tree->model()->index(1, NodeTreeModel::Latency);
        QVERIFY(!local.flags().testFlag(Qt::ItemIsEnabled));
        QVERIFY(!local.data(Qt::AccessibleTextRole).isValid());
        QCOMPARE(refresh.data(Qt::AccessibleTextRole).toString(), "Pacific，更新订阅");
        tree->setCurrentIndex(refresh);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(calls, 1);
        auto* cell = QAccessible::queryAccessibleInterface(tree)->tableInterface()->cellAt(0, 1);
        QVERIFY(cell && cell->actionInterface() && cell->role() == QAccessible::Button);
        view.groups[0].refreshPending = true;
        view.groups[0].refreshStatus = "更新中";
        list.present(view);
        QCOMPARE(tree->currentIndex(), refresh);
        QCOMPARE(group.data(NodeTreeModel::Subtitle).toString(), "12:30 · 更新中");
        QCOMPARE(refresh.data(Qt::AccessibleTextRole).toString(), "Pacific，更新中");
        QVERIFY(!refresh.flags().testFlag(Qt::ItemIsEnabled));
        QTest::keyClick(tree, Qt::Key_Return);
        cell->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        QCOMPARE(calls, 1);
        view.groups[0].refreshPending = false;
        view.groups[0].retryRefresh = true;
        view.groups[0].refreshStatus = "更新失败";
        list.present(view);
        QCOMPARE(tree->currentIndex(), refresh);
        QCOMPARE(refresh.data(Qt::AccessibleTextRole).toString(), "Pacific，重试更新");
        QCOMPARE(group.data(NodeTreeModel::Subtitle).toString(), "12:30 · 更新失败");
        cell->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualRect(refresh).center());
        QCOMPARE(calls, 3);
        view.canRefreshGroup = false;
        list.present(view);
        cell->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        QCOMPARE(calls, 3);
        view.canRefreshGroup = true;
        std::swap(view.groups[0], view.groups[1]);
        view.groups[1].name = "West";
        list.present(view);
        const auto moved = tree->model()->index(1, NodeTreeModel::Latency);
        QCOMPARE(moved.data(Qt::AccessibleTextRole).toString(), "West，重试更新");
        tree->setCurrentIndex(moved);
        QTest::keyClick(tree, Qt::Key_Space);
        QCOMPARE(calls, 4);
        view.groups[1].refreshPending = true;
        view.groups[1].refreshStatus = "更新中";
        list.present(view);
        QVERIFY(moved.data(NodeTreeModel::RetryRefresh).toBool());
        QVERIFY(!moved.flags().testFlag(Qt::ItemIsEnabled));
        view.groups[1].refreshPending = view.groups[1].retryRefresh = false;
        view.groups[1].refreshStatus.clear();
        view.groups[1].updatedAt = "14:20";
        list.present(view);
        QVERIFY(!moved.data(NodeTreeModel::RetryRefresh).toBool());
        QCOMPARE(moved.siblingAtColumn(0).data(NodeTreeModel::Subtitle).toString(), "14:20");
    }

    void subscriptionDetailsAreIndependentOfFoldRefreshAndNodeDetails() {
        int renames{}, folds{};
        NodeListActions actions{};
        actions.renameSubscription = [&](auto id) {
            QCOMPARE(id, 8u);
            ++renames;
        };
        actions.expandGroup = [&](auto id, bool open) {
            QCOMPARE(id, 8u);
            QVERIFY(!open);
            ++folds;
        };
        actions.details = [](auto) { QFAIL("Unexpected node details"); };
        NodeList list(std::move(actions));
        NodeListView view;
        view.canRenameSubscription = true;
        view.groups = {{8, "Pacific", {{11, "A", "HTTP", false, true}}, 1, true, true, "12:30"},
                       {9, "本地", {{12, "B", "HTTP", false, false}}, 1}};
        list.resize(500, 360);
        list.present(view);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        const auto group = tree->model()->index(0, 0);
        const auto rename = group.siblingAtColumn(NodeTreeModel::Details);
        const auto local = tree->model()->index(1, NodeTreeModel::Details);
        QVERIFY(!local.flags().testFlag(Qt::ItemIsEnabled));
        QVERIFY(!local.data(Qt::AccessibleTextRole).isValid());
        QVERIFY(rename.flags().testFlag(Qt::ItemIsEnabled));
        QCOMPARE(rename.data(Qt::AccessibleTextRole).toString(), "Pacific，重命名订阅");
        tree->setCurrentIndex(group);
        QTest::keyClick(tree, Qt::Key_Tab);
        QCOMPARE(tree->currentIndex(), rename);
        QTest::keyClick(tree, Qt::Key_Return);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualRect(rename).center());
        QCOMPARE(renames, 2);
        QCOMPARE(folds, 0);
        tree->setCurrentIndex(group);
        QTest::keyClick(tree, Qt::Key_Space);
        QCOMPARE(folds, 1);
        view.groups[0].expanded = false;
        list.present(view);
        auto* cell = QAccessible::queryAccessibleInterface(tree)->tableInterface()->cellAt(0, 2);
        QVERIFY(cell && cell->actionInterface() && cell->role() == QAccessible::Button);
        cell->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        QCOMPARE(renames, 3);
        QVERIFY(!tree->isExpanded(group));
        view.editing = true;
        list.present(view);
        QVERIFY(!rename.flags().testFlag(Qt::ItemIsEnabled));
        view.editing = false;
        view.canRenameSubscription = false;
        list.present(view);
        QVERIFY(!rename.flags().testFlag(Qt::ItemIsEnabled));
        QVERIFY(!rename.data(Qt::AccessibleTextRole).isValid());
        cell->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        QCOMPARE(renames, 3);
        view.groups[0].canDeleteSubscription = true;
        view.groups[1].canDeleteSubscription = true;
        list.present(view);
        QCOMPARE(rename.data(Qt::AccessibleTextRole).toString(), "Pacific，订阅详情");
        QVERIFY(!local.flags().testFlag(Qt::ItemIsEnabled));
        tree->setCurrentIndex(rename);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(renames, 4);
        view.groups[0].canDeleteSubscription = false;
        list.present(view);
        QVERIFY(!rename.flags().testFlag(Qt::ItemIsEnabled));
    }

    void readOnlyRowsKeepObjectIdentityAndCanBeBrowsedByKeyboard() {
        int calls{};
        GroupedList list({{"Local", {{"A", ItemSymbol::None, {}, "11 bytes", {},
                                      RowIndicator::Selected, "11 bytes · Default · Active", 42, true},
                                     {"B", ItemSymbol::None, {}, "25 bytes", {},
                                      RowIndicator::Unselected, "25 bytes", 9}}},
                          {{}, {{"Import", ItemSymbol::Cloud, [&] { ++calls; }}}}});
        list.resize(320, 180);
        list.show();
        const auto first = list.model()->index(0, 0);
        QCOMPARE(first.data(GroupedList::ObjectIdRole).toULongLong(), 42ULL);
        QVERIFY(first.data(GroupedList::DefaultMarkRole).toBool());
        QCOMPARE(first.data(GroupedList::IndicatorRole).toInt(), int(RowIndicator::Selected));
        const auto image = list.viewport()->grab().toImage();
        const auto dot = list.visualRect(first).bottomLeft() + QPoint(11, -18);
        QCOMPARE(image.pixelColor(dot * image.devicePixelRatio()), QColor("#f4a332"));
        list.setCurrentIndex(first);
        QTest::keyClick(&list, Qt::Key_Down);
        QCOMPARE(list.currentIndex().data(GroupedList::ObjectIdRole).toULongLong(), 9ULL);
        QVERIFY(!list.currentIndex().data(GroupedList::DefaultMarkRole).toBool());
        QTest::keyClick(&list, Qt::Key_Return);
        QTest::mouseClick(list.viewport(), Qt::LeftButton, {}, list.visualRect(first).center());
        QCOMPARE(calls, 0);
    }

    void groupMarksUseOnlyVisibleIdsAndNeverDispatchNodeActions() {
        int commands = 0;
        std::vector<std::uint64_t> marked;
        bool add = false;
        NodeListActions actions{};
        actions.markNodes = [&](auto ids, bool mark) {
            marked = std::move(ids);
            add = mark;
        };
        actions.select = actions.testLatency = actions.details = [&](auto) { ++commands; };
        NodeTreeModel model(actions, nullptr);
        NodeListView state;
        state.rows = {{15, "A", "HTTP", false, true}, {28, "B", "HTTP", false, false}};
        state.total = 5;
        state.canSelect = true;
        state.editing = true;
        state.markedNodes = {28};
        model.present(state);
        const auto group = model.index(0, 0);
        model.activate(group);
        QVERIFY((marked == std::vector<std::uint64_t>{15, 28}) && add);
        for (int col = 0; col < 3; ++col)
            model.activate(model.index(1, col, group));
        QVERIFY((marked == std::vector<std::uint64_t>{28}) && !add);
        QCOMPARE(commands, 0);
        state.editing = false;
        model.present(state);
        QCOMPARE(model.index(0, 0, group).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        QCOMPARE(model.index(1, 0, group).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
    }

    void nodeAndActionRowsIgnoreModifiedActivationKeys() {
        int measures = 0;
        int commands = 0;
        NodeListActions actions{};
        actions.testLatency = [&](auto) { ++measures; };
        NodeList nodes(std::move(actions));
        NodeListView state;
        state.total = 1;
        state.rows = {{81, "A", "HTTP", false, true}};
        nodes.present(state);
        nodes.show();
        auto* tree = nodes.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        tree->setCurrentIndex(tree->model()->index(0, 1, tree->model()->index(0, 0)));
        GroupedList menu({{{}, {{"A", ItemSymbol::Link, [&] { ++commands; }}}}});
        menu.show();
        menu.setCurrentIndex(menu.model()->index(0, 0));
        for (auto* list : {tree, static_cast<QTreeView*>(&menu)}) {
            QTest::keyClick(list, Qt::Key_Enter, Qt::ShiftModifier);
            QTest::keyClick(list, Qt::Key_Return, Qt::AltModifier);
            QTest::keyClick(list, Qt::Key_Space, Qt::ControlModifier);
        }
        QCOMPARE(measures + commands, 0);
        for (auto* list : {tree, static_cast<QTreeView*>(&menu)}) {
            QTest::keyClick(list, Qt::Key_Enter, Qt::KeypadModifier);
        }
        QCOMPARE(measures, 1);
        QCOMPARE(commands, 1);
    }

    void windowsGroupExpansionMapsOnlyToTheGroupName() {
        int folds = 0;
        NodeListActions actions{};
        actions.expandGroup = [&](auto id, bool expanded) {
            QCOMPARE(id, 5u);
            QVERIFY(!expanded);
            ++folds;
        };
        actions.testLatency = [](auto) { QFAIL("show menu cannot measure"); };
        NodeList list(std::move(actions));
        NodeListView state;
        state.groups = {{5, "订阅", {{81, "A", "HTTP", false, true}}, 1, true, true}};

        list.present(state);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* accessible = QAccessible::queryAccessibleInterface(tree);
        QVERIFY(accessible && accessible->tableInterface());
        auto* table = accessible->tableInterface();
        auto* group = table->cellAt(0, 0);
        auto* latency = table->cellAt(1, 1);
        QVERIFY(group && group->actionInterface() && latency && latency->actionInterface());
        const auto menu = QAccessibleActionInterface::showMenuAction();
        latency->actionInterface()->doAction(menu);
        QCOMPARE(folds, 0);
        group->actionInterface()->doAction(menu);
        QCOMPARE(folds, 1);
        group->actionInterface()->doAction(QAccessibleActionInterface::toggleAction());
        QCOMPARE(folds, 2);
        list.hide();
        group->actionInterface()->doAction(menu);
        QCOMPARE(folds, 2);
    }

    void accessibleCellHeldAcrossModalCannotDispatchBehindIt() {
        int measures = 0;
        NodeListActions actions{};
        actions.testLatency = [&](auto) { ++measures; };
        NodeList list(std::move(actions));
        NodeListView state;
        state.total = 1;
        state.rows = {{81, "A", "HTTP", false, true}};
        list.present(state);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* accessible = QAccessible::queryAccessibleInterface(tree);
        QVERIFY(accessible && accessible->tableInterface());
        auto* item = accessible->tableInterface()->cellAt(1, 1);
        QVERIFY(item && item->actionInterface());
        auto* action = item->actionInterface();
        const auto press = QAccessibleActionInterface::pressAction();
        QVERIFY(action->actionNames().contains(press));
        QDialog modal(&list);
        modal.open();
        action->doAction(press);
        QCOMPARE(measures, 0);
        QVERIFY(item->state().disabled);
        modal.reject();
        action->doAction(press);
        QCOMPARE(measures, 1);
        list.hide();
        action->doAction(press);
        QCOMPARE(measures, 1);
    }

    void selectionIsAudibleWithoutChangingVisibleText() {
        NodeList list({});
        NodeListView state;
        state.total = 2;
        state.rows = {{1, "东京", "HTTP", false, true}, {2, "大阪", "HTTP", false, false}};
        list.present(state);
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        const auto cell = model->index(0, 0, model->index(0, 0));
        QCOMPARE(cell.data(Qt::AccessibleTextRole).toString(), "东京，已选中");
        QCOMPARE(cell.data().toString(), "东京");
        state.rows[0].selected = false;
        state.rows[1].selected = true;
        list.present(state);
        QCOMPARE(cell.data(Qt::AccessibleTextRole).toString(), "东京");
        QCOMPARE(cell.siblingAtRow(1).data(Qt::AccessibleTextRole).toString(), "大阪，已选中");
    }

    void U07_1_threeCellsFollowStableIdAndUpdateOnlyLatency() {
        std::vector<std::uint64_t> selected, tested, details;
        NodeListActions actions{};
        actions.select = [&](auto id) { selected.push_back(id); };
        actions.testLatency = [&](auto id) { tested.push_back(id); };
        actions.details = [&](auto id) { details.push_back(id); };
        actions.expandGroup = [](auto, bool) {};
        NodeList list(std::move(actions));
        NodeListView view;
        view.groups = {
            {5,
             "订阅",
             {{8, "同名", "HTTP", false, true}, {9, "同名", "HTTP", true, false, "22 ms"}},
             2,
             true,
             true}};
        view.canSelect = true;
        list.resize(500, 300);
        list.present(view);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        QAbstractItemModelTester tester(model,
                                        QAbstractItemModelTester::FailureReportingMode::QtTest);
        const auto group = model->index(0, 0);
        const auto name = model->index(1, 0, group);
        const auto latency = model->index(1, 1, group);
        const auto info = model->index(1, 2, group);
        QCOMPARE(model->columnCount(group), 3);
        QCOMPARE(latency.data().toString(), "22 ms");
        QCOMPARE(model->index(0, 1, group).data().toString(), "—");
        QCOMPARE(name.data(Qt::AccessibleTextRole).toString(), "同名");
        QCOMPARE(latency.data(Qt::AccessibleTextRole).toString(), "同名，测速");
        QCOMPARE(info.data(Qt::AccessibleTextRole).toString(), "同名，详情");
        auto* accessible = QAccessible::queryAccessibleInterface(tree);
        QVERIFY(accessible && accessible->tableInterface());
        auto* table = accessible->tableInterface();
        for (const auto& item : {name, latency, info}) {
            auto* cell = table->cellAt(2, item.column());
            QVERIFY(cell && cell->actionInterface());
            QCOMPARE(cell->text(QAccessible::Name), item.data(Qt::AccessibleTextRole).toString());
            QVERIFY(cell->actionInterface()->actionNames().contains(
                QAccessibleActionInterface::pressAction()));
            const auto center = tree->visualRect(item).center();
            QCOMPARE(tree->indexAt(center), item);
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, center);
        }
        QCOMPARE(selected, std::vector<std::uint64_t>{9});
        QCOMPARE(tested, selected);
        QCOMPARE(details, selected);
        QTest::keyClick(tree, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(tree->currentIndex(), latency);
        QTest::keyClick(tree, Qt::Key_Space);
        QTest::keyClick(tree, Qt::Key_Tab);
        QCOMPARE(tree->currentIndex(), info);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(selected.size(), 1u);
        QCOMPARE(tested, (std::vector<std::uint64_t>{9, 9}));
        QCOMPARE(details, tested);

        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        QSignalSpy changed(model, &QAbstractItemModel::dataChanged);
        QSignalSpy moved(tree->selectionModel(), &QItemSelectionModel::currentChanged);
        view.groups[0].rows[1].latency = "超时";
        list.present(view);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(changed.front()[0].toModelIndex(), latency);
        QCOMPARE(changed.front()[1].toModelIndex(), latency);
        QCOMPARE(changed.front()[2].value<QList<int>>(), QList<int>{NodeTreeModel::LatencyText});
        QCOMPARE(latency.data().toString(), "超时");
        QCOMPARE(table->cellAt(2, 1)->text(QAccessible::Value), "超时");
        QCOMPARE(tree->currentIndex(), info);
        QCOMPARE(moved.size(), 0);

        const auto hit = tree->visualRect(info).center();
        QTest::mousePress(tree->viewport(), Qt::LeftButton, {}, hit);
        std::swap(view.groups[0].rows[0], view.groups[0].rows[1]);
        list.present(view);
        QTest::mouseRelease(tree->viewport(), Qt::LeftButton, {}, hit);
        QCOMPARE(details.size(), 2u);
        QCOMPARE(tree->currentIndex(), model->index(0, 2, group));
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(details, (std::vector<std::uint64_t>{9, 9, 9}));
        QCOMPARE(resets.size(), 0);
    }

    void U07_1_remountRestoresSameCellAndClampsLogicalOffset() {
        NodeListActions actions{};
        actions.select = [](auto) { QFAIL("restoration cannot select"); };
        actions.details = [](auto) { QFAIL("restoration cannot open details"); };
        actions.expandGroup = [](auto, bool) { QFAIL("restoration cannot expand"); };
        NodeListView view;
        view.canSelect = true;
        view.groups = {{4, "本地", {}, 0}, {5, "订阅", {}, 40, true, true}};
        for (std::uint64_t id = 1; id <= 40; ++id) {
            view.groups[1].rows.push_back({id, "同名", "HTTP", false, id == 1});
        }
        NodePosition saved;
        {
            NodeList original(actions);
            original.resize(500, 300);
            original.present(view);
            original.show();
            auto* tree = original.findChild<QTreeView*>("nodeList");
            QVERIFY(tree);
            auto* model = tree->model();
            tree->setCurrentIndex(model->index(9, NodeTreeModel::Details, model->index(1, 0)));
            tree->verticalScrollBar()->setValue(327);
            saved = original.position();
            QCOMPARE(saved.groupId, 5u);
            QCOMPARE(saved.nodeId, 10u);
            QCOMPARE(saved.column, int(NodeTreeModel::Details));
            QCOMPARE(saved.offset, tree->visualRect(tree->currentIndex()).top());
            QVERIFY(saved.offset > 0);
        }
        std::swap(view.groups[0], view.groups[1]);
        auto& rows = view.groups[0].rows;
        std::swap(rows[9], rows[12]);
        NodeList list(actions);
        list.resize(480, 240);
        list.show();
        list.present(view);
        list.restorePosition(saved);
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        QTRY_COMPARE(QApplication::focusWidget(), tree);
        auto* model = tree->model();
        auto* scroll = tree->verticalScrollBar();
        const auto group = model->index(0, 0);
        QCOMPARE(tree->currentIndex(), model->index(12, NodeTreeModel::Details, group));
        QCOMPARE(tree->visualRect(tree->currentIndex()).top(), saved.offset);
        QCOMPARE(model->index(0, 0, group).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));

        list.restorePosition({5, 10, NodeTreeModel::Latency, -1});
        QCOMPARE(tree->currentIndex(), model->index(12, NodeTreeModel::Name, group));
        QCOMPARE(tree->visualRect(tree->currentIndex()).top(), 0);
        list.restorePosition({5, 10, NodeTreeModel::Details, 9000});
        QCOMPARE(tree->visualRect(tree->currentIndex()).bottom(),
                 tree->viewport()->rect().bottom());
        scroll->setValue(877);
        const auto scrolled = list.position();
        QCOMPARE(scrolled.groupId, 0u);
        QCOMPARE(scrolled.nodeId, 0u);
        QCOMPARE(scrolled.offset, 877);
        scroll->setValue(0);
        list.restorePosition(scrolled);
        QCOMPARE(scroll->value(), 877);
        QVERIFY(tree->visualRect(tree->currentIndex()).intersects(tree->viewport()->rect()));
        rows.erase(rows.begin() + 12);
        list.present(view);
        list.restorePosition({5, 10, NodeTreeModel::Details, 9000});
        QCOMPARE(tree->currentIndex(), group);
        QVERIFY(scroll->maximum() > 0);
        QCOMPARE(scroll->value(), 0);
        view.groups[0].expanded = false;
        list.present(view);
        list.restorePosition({5, 11, NodeTreeModel::Details, 327});
        QCOMPARE(tree->currentIndex(), group);
        QCOMPARE(scroll->value(), 0);
        QVERIFY(!tree->isExpanded(group));
        view.groups.erase(view.groups.begin());
        list.present(view);
        list.restorePosition(saved);
        QCOMPARE(list.position().groupId, 4u);
        QCOMPARE(list.position().nodeId, 0u);
    }

    void U07_2_refreshAndExpansionUseConfirmedGroupState() {
        std::vector<std::uint64_t> refreshed;
        int batches = 0;
        int folds = 0;
        NodeListActions actions{};
        actions.select = [](auto) { QFAIL("navigation cannot select"); };
        actions.refreshGroup = [&](auto id) { refreshed.push_back(id); };
        actions.refreshAll = [&] { ++batches; };
        actions.expandGroup = [&](auto id, bool expanded) {
            QCOMPARE(id, 5u);
            QVERIFY(!expanded);
            ++folds;
        };
        NodeList list(std::move(actions));
        NodeListView view;
        view.canSelect = true;
        view.groups = {{4, "本地", {{41, "A", "HTTP", false, true}}, 1},
                       {5, "订阅", {{51, "B", "HTTP", false, false}}, 1, true, true},
                       {6, "订阅", {{61, "C", "HTTP", false, false}}, 1, true, true, "昨天 12:34"}};
        list.resize(500, 360);
        list.present(view);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        auto* refresh = list.findChild<QToolButton*>("refreshAll");
        QVERIFY(tree && refresh && refresh->isVisible());
        auto* model = tree->model();
        QAbstractItemModelTester tester(model,
                                        QAbstractItemModelTester::FailureReportingMode::QtTest);
        const auto local = model->index(0, 0);
        const auto pending = model->index(1, 0);
        const auto updated = model->index(2, 0);
        QCOMPARE(model->rowCount(), 3);
        QCOMPARE(local.data(Qt::AccessibleDescriptionRole).toString(), "1 个节点，已展开");
        QCOMPARE(pending.data(Qt::AccessibleDescriptionRole).toString(), "已展开");
        QCOMPARE(updated.data(Qt::AccessibleDescriptionRole).toString(), "昨天 12:34，已展开");
        QVERIFY(!model->index(0, 1).flags().testFlag(Qt::ItemIsEnabled));
        tree->setCurrentIndex(local);
        QTest::keyClick(tree, Qt::Key_Tab);
        QCOMPARE(tree->currentIndex(), model->index(0, 0, local));
        QTest::keyClick(tree, Qt::Key_Tab);
        QCOMPARE(tree->currentIndex(), pending);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(folds, 1);
        QVERIFY(tree->isExpanded(pending));
        view.groups[1].expanded = false;
        list.present(view);
        QVERIFY(!tree->isExpanded(pending));
        QCOMPARE(pending.data(Qt::AccessibleDescriptionRole).toString(), "已折叠");
        QCOMPARE(folds, 1);
        QTest::keyClick(tree, Qt::Key_Tab);
        QCOMPARE(tree->currentIndex(), model->index(1, 1));
        QTest::keyClick(tree, Qt::Key_Space);
        QCOMPARE(refreshed, std::vector<std::uint64_t>{5});
        QTest::mouseClick(refresh, Qt::LeftButton);
        QCOMPARE(batches, 1);
        QCOMPARE(refreshed.size(), 1u);
        const auto idleIcon = refresh->icon().cacheKey();
        view.batchAction = "取消更新";
        list.present(view);
        auto* accessible = QAccessible::queryAccessibleInterface(refresh);
        QVERIFY(accessible && accessible->actionInterface());
        QCOMPARE(accessible->text(QAccessible::Name), "取消更新");
        QCOMPARE(refresh->toolTip(), "取消更新");
        QVERIFY(refresh->icon().cacheKey() != idleIcon);
        QTest::keyClick(refresh, Qt::Key_Space);
        QCOMPARE(batches, 2);
        view.canRefreshAll = false;
        view.batchAction = "正在取消";
        list.present(view);
        QCOMPARE(accessible->text(QAccessible::Name), "正在取消");
        accessible->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        QCOMPARE(batches, 2);
        view.canRefreshAll = true;
        view.batchAction.clear();
        std::swap(view.groups[1], view.groups[2]);
        list.present(view);
        QCOMPARE(refresh->accessibleName(), "全部更新");
        QCOMPARE(tree->currentIndex(), model->index(2, 1));
        QTest::keyClick(tree, Qt::Key_Space);
        QCOMPARE(refreshed, (std::vector<std::uint64_t>{5, 5}));
        view.groups.resize(1);
        list.present(view);
        QVERIFY(!refresh->isVisible());
        QCOMPARE(folds, 1);
    }

    void U07_4_largeGroupsHaveNoWidgetsOrClickableGap() {
        NodeListActions actions{};
        actions.expandGroup = [](auto, bool) { QFAIL("gap cannot fold"); };
        NodeList list(std::move(actions));
        NodeListView view;
        view.showToolbar = false;
        view.groups = {{8, "订阅", {}, 5000, true, true}, {9, "本地", {}, 0}};
        for (std::uint64_t id = 1; id <= 5000; ++id) {
            view.groups.front().rows.push_back({id, "测试", "HTTP", false, false});
        }
        list.resize(500, 300);
        list.present(view);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        QCOMPARE(tree->height(), list.height());
        auto* model = tree->model();
        const auto subscription = model->index(0, 0);
        QCOMPARE(model->rowCount(subscription), 5000);
        QCOMPARE(tree->visualRect(model->index(0, 0, subscription)).height(), 38);
        QVERIFY(tree->viewport()->findChildren<QWidget*>().isEmpty());
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        view.groups.front().expanded = false;
        list.present(view);
        QCOMPARE(model->rowCount(), 2);
        QCOMPARE(tree->indexBelow(subscription), model->index(1, 0));
        const auto header = tree->visualRect(model->index(1, 0));
        QCOMPARE(header.top(), 38);
        QCOMPARE(header.height(), 51);
        const auto gap = header.topLeft() + QPoint(14, 12);
        QVERIFY(!tree->indexAt(gap).isValid());
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, gap);
        QCOMPARE(tree->indexAt(gap + QPoint(0, 1)), model->index(1, 0));
        QCOMPARE(resets.size(), 0);
    }

    void actions_followNodeIdentityAndSkipUnavailableLatency() {
        std::vector<std::uint64_t> selected;
        std::vector<std::uint64_t> details;
        NodeListActions actions{};
        actions.select = [&](auto id) { selected.push_back(id); };
        actions.details = [&](auto id) { details.push_back(id); };
        int folds = 0;
        actions.expand = [&](bool) { ++folds; };
        NodeList list(std::move(actions));
        NodeListView view;
        view.rows = {{9, "同名", "HTTP", false, true}, {42, "同名", "HTTP", true, false}};
        view.total = 2;
        view.canSelect = true;
        list.resize(500, 300);
        list.present(view);
        list.show();
        auto* tree = list.findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        const auto group = model->index(0, 0);
        QVERIFY(tree->isExpanded(group));
        QCOMPARE(model->rowCount(group), 2);
        QCOMPARE(group.data(Qt::AccessibleDescriptionRole).toString(), "2 个节点，已展开");
        const auto name = model->index(1, 0, group);
        const auto latency = model->index(1, 1, group);
        const auto info = model->index(1, 2, group);
        QVERIFY(!latency.flags().testFlag(Qt::ItemIsEnabled));
        QCOMPARE(info.data(Qt::AccessibleTextRole).toString(), "同名，详情");
        QCOMPARE(tree->visualRect(name).height(), 38);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualRect(name).center());
        QCOMPARE(selected.size(), 1u);
        QCOMPARE(selected.front(), 42u);
        QTest::keyClick(tree, Qt::Key_Tab);
        QCOMPARE(tree->currentIndex(), info);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(details.size(), 1u);
        QCOMPARE(details.front(), 42u);
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        std::swap(view.rows[0], view.rows[1]);
        list.present(view);
        QCOMPARE(tree->currentIndex(), model->index(0, 2, group));
        QTest::keyClick(tree, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(tree->currentIndex(), model->index(0, 0, group));
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualRect(latency).center());
        QCOMPARE(selected.size(), 1u);
        QCOMPARE(details.size(), 1u);
        tree->setCurrentIndex(group);
        QTest::keyClick(tree, Qt::Key_Space);
        QCOMPARE(folds, 1);
        view.expanded = false;
        list.present(view);
        QVERIFY(!tree->isExpanded(group));
        QCOMPARE(folds, 1);
        QCOMPARE(resets.size(), 0);
    }

    void switchTailSharesTheRowActionAndKeepsItsConfirmedStatus() {
        int calls = 0;
        ActionRow row{"Switch", ItemSymbol::Bell, [&] { ++calls; }, {}, {}, RowIndicator::SwitchOn,
                      "On"};
        GroupedList list(std::vector<ActionGroup>{{{}, {row}}});
        list.resize(300, 80);
        list.show();
        const auto index = list.model()->index(0, 0);
        const auto rect = list.visualRect(index);
        const QPoint tail(rect.right() - 24, rect.center().y());
        QTest::mouseClick(list.viewport(), Qt::LeftButton, {}, tail);
        QCOMPARE(calls, 1);
        QTest::keyClick(&list, Qt::Key_Space, Qt::ControlModifier);
        QCOMPARE(calls, 1);
        QTest::keyClick(&list, Qt::Key_Space);
        QCOMPARE(calls, 2);
        QCOMPARE(index.data(Qt::AccessibleDescriptionRole).toString(), "On");
    }

    void groups_measureOneGapAndIgnoreDisabledEntries() {
        int calls = 0;
        GroupedList list(
            {{{}, {{"A", ItemSymbol::Link, [&] { ++calls; }}}}, {{}, {{"B", ItemSymbol::File}}}});
        list.show();
        QCOMPARE(list.sizeHintForRow(0), 38);
        QCOMPARE(list.sizeHintForRow(1), 51);
        list.setCurrentIndex(list.model()->index(0, 0));
        QTest::keyClick(&list, Qt::Key_Return);
        QCOMPARE(calls, 1);
        const auto next = list.model()->index(1, 0);
        QVERIFY(!next.flags().testFlag(Qt::ItemIsEnabled));
        QTest::mouseClick(list.viewport(), Qt::LeftButton, {}, list.visualRect(next).center());
        QCOMPARE(calls, 1);
    }
};

QTEST_MAIN(GroupedListTests)
#include "grouped-list.unit-tests.moc"
