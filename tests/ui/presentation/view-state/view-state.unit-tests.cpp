// U11-1 至 U11-4 · view-state　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 view-state.unit-tests.cpp 对应目标。
#include "view-state.hpp"
#include "../../../support/desktop-screenshot.hpp"
#include "desktop-text.hpp"
#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPointer>
#include <QScopeGuard>
#include <QStackedWidget>
#include <QToolButton>
#include <QTreeView>
#include <QWidget>
#include <QtTest/QTest>
#include <algorithm>
#include <utility>

using namespace nuclearboat::ui::presentation;
Q_DECLARE_METATYPE(PasswordViewProtocol)

class ViewStateTests final : public QObject {
    Q_OBJECT

    static QToolButton* button(QWidget* parent, const QString& name) {
        for (auto* action : parent->findChildren<QToolButton*>()) {
            if (action->accessibleName() == name && action->isVisible()) {
                return action;
            }
        }
        return nullptr;
    }

    static QAction* menuAction(QWidget* parent, const QString& name) {
        for (auto* action : parent->findChildren<QAction*>()) {
            if (action->text() == name) {
                return action;
            }
        }
        return nullptr;
    }

private slots:
    void statisticsReplaceChartAndTotalsTogetherAndIgnoreSupersededRanges() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            CatalogView state;
            state.activityInstance = 17;
            CatalogActions actions;
            int cancelled{}, read{};
            ShowTrafficStats reply;
            TrafficPeriod latest{};
            actions.requestStatistics = [&](auto period, auto show) {
                latest = period;
                reply = std::move(show);
                ++read;
            };
            actions.cancelActivity = [&] { ++cancelled; };
            ViewState view([] {});
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* stack = window->findChild<QStackedWidget*>();
            auto* data = button(window, english ? "Data" : "数据");
            QVERIFY(stack && data);
            QTRY_VERIFY(window->isActiveWindow());
            data->click();
            const auto body = [&] { return stack->currentWidget(); };
            const auto status = [&] { return body()->findChild<QLabel*>("trafficStatus"); };
            const auto open = [&] {
                auto* list = qobject_cast<QTreeView*>(body());
                QVERIFY(list && list->objectName() == "dataActions");
                list->setCurrentIndex(list->model()->index(8, 0));
                QTest::keyClick(list, Qt::Key_Return);
                QVERIFY(body()->objectName() == "trafficStats" && latest == TrafficPeriod::Today);
                QVERIFY(status() && status()->text() == (english ? "Loading" : "读取中"));
                QVERIFY(!body()->findChild<QWidget*>("trafficChart") &&
                        !body()->findChild<QLabel*>("trafficUpload"));
            };
            const auto toggle = [&](bool week) {
                auto* option =
                    body()->findChild<QToolButton*>(week ? "trafficWeek" : "trafficToday");
                QVERIFY(option && option->isEnabled());
                QTest::keyClick(option, Qt::Key_Space);
            };
            open();
            auto old = reply;
            toggle(true);
            QVERIFY(read == 2 && latest == TrafficPeriod::Week);
            old(TrafficStatsView{});
            QVERIFY(status() && status()->text() == (english ? "Loading" : "读取中"));
            TrafficStatsView week{TrafficPeriod::Week, true, "2026-12-20", 8, 50, 100, {}};
            week.buckets.resize(7);
            week.buckets[1] = {50, 100, true, true};
            auto seven = reply;
            seven(week);
            auto* total = body()->findChild<QLabel*>("trafficUpload");
            QVERIFY(total && total->accessibleName() == (english ? "Upload 50 B" : "上传 50 B"));
            QVERIFY(body()->findChild<QWidget*>("trafficBucket6") &&
                    !body()->findChild<QWidget*>("trafficBucket7"));
            toggle(false);
            QVERIFY(read == 3 && !body()->findChild<QWidget*>("trafficChart") &&
                    !body()->findChild<QLabel*>("trafficUpload"));
            seven(week);
            reply(TrafficStatsView{});
            QVERIFY(status() && status()->text() == (english ? "Not collected" : "未采集"));
            toggle(true);
            reply({});
            QVERIFY(status() &&
                    status()->text() == (english ? "Could not load statistics" : "读取失败"));
            toggle(true);
            QVERIFY(read == 5);
            auto late = reply;
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(body()->objectName() == "dataActions");
            QCOMPARE(qobject_cast<QTreeView*>(body())->currentIndex().row(), 8);
            QCOMPARE(cancelled, 1);
            open();
            late(week);
            QVERIFY(read == 6 && !body()->findChild<QWidget*>("trafficChart"));
            ++state.activityInstance;
            view.presentCatalog(state);
            reply(TrafficStatsView{});
            QVERIFY(body()->objectName() == "dataActions" && cancelled == 2);
        }
    }

    void logClearKeepsRowsUntilSuccessThenReadsTheSameCategoryAgain() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            CatalogView state;
            state.activityInstance = 7;
            CatalogActions actions;
            int queries = 0, writes = 0;
            ShowActivityPage reply;
            std::function<void(bool)> complete;
            actions.requestActivity = [&](auto category, auto step, ShowActivityPage show) {
                QCOMPARE(category, ActivityCategory::Dns);
                QCOMPARE(step, ActivityNavigation::First);
                ++queries;
                reply = std::move(show);
            };
            actions.cancelActivity = [] {};
            actions.clearActivity = [&](auto category, auto scope, auto done) {
                QCOMPARE(category, ActivityCategory::Dns);
                QCOMPARE(scope, 40u + queries);
                ++writes;
                complete = std::move(done);
            };
            ViewState view([] {});
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* stack = window->findChild<QStackedWidget*>();
            auto* data = button(window, english ? "Data" : "数据");
            auto* feedback = window->findChild<QLabel*>("catalogFeedback");
            QVERIFY(stack && data && feedback);
            QTRY_VERIFY(window->isActiveWindow());
            data->click();
            const auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
            const auto activate = [&](int index) {
                auto* tree = list();
                QVERIFY(tree);
                const auto item = tree->model()->index(index, 0);
                QVERIFY(item.flags().testFlag(Qt::ItemIsEnabled));
                tree->setCurrentIndex(item);
                QTest::keyClick(tree, Qt::Key_Return);
            };
            const auto old = [&] {
                return list() && list()->objectName() == "dnsLogs" &&
                       list()->model()->index(0, 0).data().toString() == "Old";
            };
            const auto open = [&] {
                activate(2);
                QVERIFY(reply);
                reply(ActivityPageView{true,
                                       {{"2026-12-26 19:02:03", "Old", 11}},
                                       false,
                                       false,
                                       40u + std::uint64_t(queries)});
                QVERIFY(old() && list()->model()->rowCount() == 2);
            };
            const auto confirm = [&](bool accept) {
                activate(1);
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog && dialog->objectName() == "clearLogs");
                if (accept)
                    dialog->accept();
                else
                    QTest::keyClick(dialog, Qt::Key_Escape);
            };
            open();
            confirm(false);
            QVERIFY(old() && !writes && queries == 1);
            confirm(true);
            QVERIFY(old() && list()->model()->rowCount() == 1 && writes == 1 && complete);
            QCOMPARE(feedback->text(), english ? "Clearing logs" : "正在清空日志");
            auto failed = complete;
            failed(false);
            QVERIFY(old() && list()->model()->rowCount() == 1 && queries == 1);
            QCOMPARE(feedback->text(),
                     english ? "Could not clear logs. Try again." : "清空失败，请重试");
            window->activateWindow();
            QTRY_VERIFY(window->isActiveWindow());
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(list() && list()->objectName() == "dataActions");
            open();
            confirm(true);
            failed(true);
            QVERIFY(old() && queries == 2 && writes == 2);
            auto success = complete;
            success(true);
            QCOMPARE(queries, 3);
            reply(ActivityPageView{true, {{"2026-12-26 19:02:05", "New", 12}}, false, false, 43});
            QCOMPARE(list()->model()->index(0, 0).data().toString(), "New");
            QVERIFY(!feedback->isVisible());
            activate(1);
            QPointer<QDialog> stale = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(stale);
            ++state.activityInstance;
            view.presentCatalog(state);
            QVERIFY(!stale || !stale->isVisible());
            if (stale)
                stale->accept();
            success(true);
            QVERIFY(list() && list()->objectName() == "dataActions" && writes == 2 && queries == 3);
        }
    }

    void logQueriesAreScopedToTheCategoryCurrentPageAndInstance() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.activityInstance = 3;
            CatalogActions actions;
            int queries = 0, cancellations = 0;
            ActivityNavigation step{};
            ActivityCategory category{};
            ShowActivityPage reply;
            actions.requestActivity = [&](auto kind, auto after, auto show) {
                ++queries;
                category = kind;
                step = after;
                reply = std::move(show);
            };
            actions.cancelActivity = [&] { ++cancellations; };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* stack = window->findChild<QStackedWidget*>();
            auto* data = button(window, english ? "Data" : "数据");
            QVERIFY(stack && data);
            // Esc 属于窗口快捷键。离屏窗口首次 show 后需要等激活事件交付。
            QTRY_VERIFY(window->isActiveWindow());
            data->click();
            auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
            auto activate = [&](int row) {
                auto* tree = list();
                QVERIFY(tree);
                const auto item = tree->model()->index(row, 0);
                QVERIFY(item.flags().testFlag(Qt::ItemIsEnabled));
                tree->setCurrentIndex(item);
                QTest::keyClick(tree, Qt::Key_Return);
            };
            QCOMPARE(queries, 0);
            activate(1);
            QVERIFY(queries == 1 && category == ActivityCategory::Proxy &&
                    step == ActivityNavigation::First);
            QVERIFY(list() && list()->objectName() == "proxyLogs");
            auto first = reply;
            first(ActivityPageView{true, {{"2026-12-26 19:02:03", "First", 11}}, true});
            QVERIFY(list() && list()->model()->rowCount() == 2);
            ++state.catalogRevision;
            view.presentCatalog(state);
            QCOMPARE(list()->model()->index(0, 0).data().toString(), "First");
            activate(1);
            QVERIFY(queries == 2 && step == ActivityNavigation::Next &&
                    category == ActivityCategory::Proxy);
            auto late = reply;
            first(ActivityPageView{true, {}, 0});
            QCOMPARE(list()->model()->index(0, 0).data().toString(),
                     english ? "Loading" : "读取中");
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(list() && list()->objectName() == "dataActions");
            QCOMPARE(list()->currentIndex().row(), 1);
            QCOMPARE(cancellations, 1);
            activate(2);
            QVERIFY(queries == 3 && step == ActivityNavigation::First &&
                    category == ActivityCategory::Dns);
            reply(ActivityPageView{});
            late(ActivityPageView{true, {{"2026-12-26 19:00:01", "Old", 20}}, 0});
            QVERIFY(list() && list()->objectName() == "dnsLogs");
            QCOMPARE(list()->model()->index(0, 0).data().toString(),
                     english ? "Not collected" : "未采集");
            QTest::keyClick(window, Qt::Key_Escape);
            QTRY_VERIFY(list() && list()->objectName() == "dataActions");
            QCOMPARE(list()->currentIndex().row(), 2);
            activate(2);
            reply({});
            QVERIFY(list() && list()->currentIndex().row() == 1);
            QCOMPARE(list()->currentIndex().data().toString(), english ? "Retry" : "重试");
            activate(1);
            QVERIFY(queries == 5 && category == ActivityCategory::Dns &&
                    step == ActivityNavigation::First);
            ++state.activityInstance;
            view.presentCatalog(state);
            reply(ActivityPageView{true, {}, 0});
            QVERIFY(list() && list()->objectName() == "dataActions");
            QCOMPARE(cancellations, 3);
            QCOMPARE(queries, 5);
        }
    }

    void waitingNetworkKeepsTheSelectedNameAndOffersOnlyCancellation() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.nodes = {{7, "A", "HTTP"}, {9, "B", "HTTP"}};
            state.selected = 7;
            state.waitingNetwork = state.canToggleConnection = true;
            state.networkStatus = NetworkViewStatus::Offline;
            int cancellations = 0;
            CatalogActions actions;
            actions.toggleConnection = [&] {
                ++cancellations;
                state.busy = true;
                state.canToggleConnection = false;
                view.presentCatalog(state);
            };
            actions.requestConnectionDetails = [](auto) { QFAIL("No active generation"); };
            actions.select = [](auto) { QFAIL("No online selection while waiting"); };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* header = window->findChild<QToolButton*>("connectionTarget");
            auto* power = window->findChild<QAbstractButton*>("connectionSwitch");
            QVERIFY(header && power);
            for (auto status : {NetworkViewStatus::Offline, NetworkViewStatus::Unknown,
                                NetworkViewStatus::Online}) {
                state.networkStatus = status;
                view.presentCatalog(state);
                QCOMPARE(header->accessibleName(),
                         english ? "Waiting for network · A" : "等待联网 · A");
                QCOMPARE(power->accessibleDescription(),
                         english ? "Cancel automatic reconnect" : "取消自动重连");
                QVERIFY(!header->isEnabled() && power->isChecked() && power->isEnabled());
            }
            QCOMPARE(cancellations, 0);
            QTest::keyClick(power, Qt::Key_Space);
            power->click();
            QCOMPARE(cancellations, 1);
            QVERIFY(!power->isEnabled() && power->isChecked());
            state.busy = state.waitingNetwork = false;
            state.available = true;
            state.networkStatus = NetworkViewStatus::Offline;
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(state);
            QVERIFY(!power->isChecked() && !power->isEnabled());
            QVERIFY(power->accessibleDescription().isEmpty());
            QCOMPARE(header->accessibleName(), english ? "Offline · A" : "已离线 · A");
            state.networkStatus = NetworkViewStatus::Online;
            state.canToggleConnection = true;
            state.interruption = InterruptedConnectionView{41, 7};
            view.presentCatalog(state);
            QCOMPARE(header->accessibleName(),
                     english ? "Connection interrupted · A" : "连接已中断 · A");
            QVERIFY(header->isEnabled() && power->isEnabled() && !power->isChecked());
            QCOMPARE(cancellations, 1);
        }
    }

    void networkObservationUpdatesOnlyTheOriginalHeaderAndRemoteActions() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.available = state.canToggleConnection = state.canRefreshSubscription = true;
            state.canTestSingle = state.canTestAll = true;
            state.nodes = {{7, "A", "HTTP", false, 8, "42 ms"}, {9, "B", "HTTP", false, 8}};
            state.groups = {{8, "Pacific", 71, "12:30"}};
            state.selected = 7;
            int toggles = 0;
            CatalogActions actions;
            actions.toggleConnection = [&] { ++toggles; };
            actions.select = [](auto) {};
            actions.refreshSubscription = [](auto) { QFAIL("Unexpected refresh"); };
            actions.refreshAll = [] { QFAIL("Unexpected batch"); };
            actions.testLatency = [](auto) { QFAIL("Unexpected measurement"); };
            actions.testAll = [] { QFAIL("Unexpected batch measurement"); };
            view.bindCatalog(actions);
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* header = window->findChild<QToolButton*>("connectionTarget");
            auto* power = window->findChild<QAbstractButton*>("connectionSwitch");
            auto* tree = window->findChild<QTreeView*>("nodeList");
            auto* refresh = window->findChild<QToolButton*>("refreshAll");
            auto* test = button(window, english ? "Connectivity test" : "连通性测试");
            QVERIFY(header && power && tree && refresh && test);
            auto check = [&](const QString& label, bool enabled) {
                view.presentCatalog(state);
                QCOMPARE(header->accessibleName(), label);
                QCOMPARE(power->isEnabled(), enabled);
                QVERIFY(test->isVisible() && refresh->isVisible());
                QCOMPARE(test->isEnabled(), enabled);
                QCOMPARE(refresh->isEnabled(), enabled);
                const auto group = tree->model()->index(0, 0);
                const auto latency = tree->model()->index(0, 1, group);
                QCOMPARE(latency.data().toString(), "42 ms");
                QCOMPARE(latency.flags().testFlag(Qt::ItemIsEnabled), enabled);
                QCOMPARE(group.siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled), enabled);
                QVERIFY(tree->model()->index(1, 0, group).flags().testFlag(Qt::ItemIsEnabled));
            };
            check("A", true);
            state.networkStatus = NetworkViewStatus::Offline;
            check(english ? "Offline · A" : "已离线 · A", false);
            test->click();
            refresh->click();
            power->click();
            QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
            QCOMPARE(toggles, 0);
            state.networkStatus = NetworkViewStatus::Unknown;
            check(english ? "Network unknown · A" : "网络状态未知 · A", true);
            state.networkStatus = NetworkViewStatus::Online;
            check("A", true);
            state.networkStatus.reset();
            check("A", true);
            state.networkStatus = NetworkViewStatus::Offline;
            state.available = false;
            state.connectionGeneration = 6;
            state.connection = ActiveConnectionDetailsView{"A", "Profile", {}, {}, 7};
            view.setDisconnectedConfirmed(false);
            view.presentCatalog(state);
            QVERIFY(power->isEnabled() && power->isChecked() && !refresh->isEnabled());
            power->click();
            QCOMPARE(toggles, 1);
        }
    }

    void pauseIsBoundToTheDisplayedGenerationAndRequiresASchedule() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            CatalogView state;
            state.nodes = {{7, "First", "HTTP"}, {9, "Exit", "HTTP"}};
            state.selected = 7;
            state.connection = ActiveConnectionDetailsView{"Exit", "Profile", "00:00:30", {}, 9};
            state.connectionGeneration = 6;
            state.canPauseConnection = state.canToggleConnection = state.canSelectOnline = true;
            ViewState view([] {});
            int requests = 0;
            int resumes = 0;
            CatalogActions actions;
            actions.toggleConnection = [] { QFAIL("Unexpected toggle"); };
            actions.select = [](auto) { QFAIL("Unexpected selection"); };
            actions.pauseConnection = [&](auto generation) {
                QCOMPARE(generation, 7u);
                ++requests;
                state.busy = state.pausing = true;
                state.canPauseConnection = state.canToggleConnection = state.canSelectOnline =
                    false;
                view.presentCatalog(state);
            };
            actions.resolvePause = [&](ConnectionPauseView plan, PauseAction action) {
                QVERIFY(plan.pauseId == 51 && plan.instance == 3 && action == PauseAction::Resume);
                ++resumes;
                state.busy = true;
                state.canToggleConnection = false;
                state.pauseAction = action;
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* header = window->findChild<QToolButton*>("connectionTarget");
            auto* power = window->findChild<QAbstractButton*>("connectionSwitch");
            QVERIFY(header && power && header->isEnabled());
            header->click();
            auto* sheet = QApplication::activeModalWidget();
            QVERIFY(sheet);
            QPointer<QToolButton> stale = sheet->findChild<QToolButton*>("pauseConnection");
            QVERIFY(stale);
            ++state.connectionGeneration;
            view.presentCatalog(state);
            QVERIFY(!QApplication::activeModalWidget());
            if (stale)
                stale->click();
            QCOMPARE(requests, 0);
            header->click();
            sheet = QApplication::activeModalWidget();
            QVERIFY(sheet);
            auto* pause = sheet->findChild<QToolButton*>("pauseConnection");
            QVERIFY(pause);
            QTRY_VERIFY(pause->isVisible());
            pause->click();
            QCOMPARE(requests, 1);
            QCOMPARE(header->accessibleName(), english ? "Pausing" : "正在暂停");
            QVERIFY(power->isChecked() && !power->isEnabled() && !header->isEnabled());
            state.busy = state.pausing = false;
            state.connection.reset();
            state.connectionGeneration = 0;
            state.pause = ConnectionPauseView{51, "09:05", 3};
            state.canToggleConnection = true;
            view.presentCatalog(state);
            QCOMPARE(header->accessibleName(), english ? "Paused until 09:05" : "暂停至 09:05");
            QVERIFY(header->isEnabled() && power->isEnabled() && power->isChecked());
            QTest::keyClick(header, Qt::Key_Space);
            QCOMPARE(resumes, 1);
            QVERIFY(!header->isEnabled() && power->isChecked() && !power->isEnabled());
            auto* feedback = window->findChild<QLabel*>("catalogFeedback");
            QVERIFY(feedback && feedback->isVisible());
            QCOMPARE(feedback->text(), english ? "Resuming connection" : "正在恢复连接");
            QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
            power->click();
            header->click();
            QVERIFY(!QApplication::activeModalWidget());
            QCOMPARE(resumes, 1);
            state.busy = false;
            state.pauseAction = PauseAction::Idle;
            state.pause.reset();
            state.canPauseConnection = state.canToggleConnection = true;
            state.connection = ActiveConnectionDetailsView{"First", "Profile", {}, {}, 7};
            state.connectionGeneration = 8;
            view.presentCatalog(state);
            QCOMPARE(header->accessibleName(), "First");
            QVERIFY(header->isEnabled() && power->isEnabled() && power->isChecked());
            QCOMPARE(requests, 1);
        }
    }

    void fallbackUsesTheExitForTheHeaderButTheSelectionForSearchAndReturn() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            CatalogView state;
            state.groups = {{1, "Local"}, {8, "River", 71}};
            state.nodes = {{7, "First", "HTTP", false, 1},
                           {9, "Exit", "HTTP", false, 8},
                           {11, "Exit", "HTTP", false, 8}};
            state.selected = 7;
            state.catalogRevision = 3;
            state.runtimeRevision = 4;
            state.connectionGeneration = 6;
            state.connection = ActiveConnectionDetailsView{"Exit", "Profile", {}, {}, 9};
            state.canTestAll = state.canTestSingle = state.canSelectOnline = true;
            std::vector<std::uint64_t> requests;
            CatalogActions actions;
            actions.select = [&](auto id) { requests.push_back(id); };
            actions.testAll = [] { QFAIL("Online fallback must not start a manual probe"); };
            actions.testLatency = [](auto) { QFAIL("Unexpected probe"); };
            actions.requestConnectionDetails = [&](auto show) {
                auto details = *state.connection;
                details.duration = "00:01:11";
                details.previousNodeId = 11;
                show(details);
            };
            ViewState view([] {});
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            window->activateWindow();
            QTRY_VERIFY(window->isActiveWindow());
            auto* tree = window->findChild<QTreeView*>("nodeList");
            auto* search = window->findChild<QLineEdit*>("nodeSearch");
            auto* locate = menuAction(window, english ? "Locate current node" : "定位当前节点");
            auto* header = window->findChild<QToolButton*>("connectionTarget");
            QVERIFY(tree && search && locate && header);
            const auto fallback = english ? "Fallback · Exit" : "回退 · Exit";
            QCOMPARE(header->accessibleName(), fallback);
            const auto group = [&](int i) { return tree->model()->index(i, 0); };
            const auto row = [&](int i) { return tree->model()->index(0, 0, group(i)); };
            QCOMPARE(row(0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            QCOMPARE(row(1).data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
            QVERIFY(!row(0).siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled));
            QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
            QTest::keyClicks(search, "River");
            QCOMPARE(tree->model()->rowCount(group(0)), 0);
            QCOMPARE(tree->model()->rowCount(group(1)), 2);
            QCOMPARE(header->accessibleName(), fallback);
            locate->trigger();
            QVERIFY(search->text().isEmpty() && requests.empty());
            QCOMPARE(tree->currentIndex().data(Qt::UserRole).toULongLong(), 7u);
            QTest::keyClick(tree, Qt::Key_Return);
            QCOMPARE(requests, std::vector<std::uint64_t>{7});
            header->click();
            QPointer<QDialog> prior = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(prior);
            state.connection->activeNodeId = 11;
            view.presentCatalog(state);
            QVERIFY(!QApplication::activeModalWidget());
            if (prior)
                prior->accept();
            QCOMPARE(requests.size(), 1u);
            header->click();
            auto* dialog = QApplication::activeModalWidget();
            QVERIFY(dialog);
            auto* submit = dialog->findChild<QToolButton*>("confirmAction");
            QVERIFY(submit && submit->isEnabled());
            QCOMPARE(submit->text(), english ? "Use selected node" : "切回所选节点");
            QString facts;
            for (auto* label : dialog->findChildren<QLabel*>())
                facts += label->text().simplified();
            QVERIFY(facts.contains(english ? "Selected node First" : "所选节点 First"));
            QVERIFY(facts.contains(english ? "Active node Exit" : "实际出口 Exit"));
            submit->click();
            QCOMPARE(requests.size(), 2u);
            QCOMPARE(requests.back(), 7u);
            QCOMPARE(header->accessibleName(), fallback);
            state.connection->activeNodeId = 7;
            state.connection->active = "First";
            ++state.runtimeRevision;
            view.presentCatalog(state);
            QCOMPARE(header->accessibleName(), "First");
            tree->setCurrentIndex(row(0));
            QTest::keyClick(tree, Qt::Key_Return);
            QCOMPARE(requests.size(), 2u);
        }
    }

    void fallbackScopeKeepsTheConfirmedChoiceAndRestoresTheOriginalFocus() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state{};
            state.catalogRevision = 7;
            state.runtimeRevision = 3;
            state.groups = {{1, "本地"}, {8, "Pacific", 71}, {9, "Empty", 72}};
            state.nodes = {{7, "First", "HTTP", false, 1}, {9, "Other", "HTTP", false, 8}};
            state.selected = 7;
            state.connection = ActiveConnectionDetailsView{"First", "Profile", {}};
            state.connectionGeneration = 4;
            auto& route = state.routing;
            state.routingAvailable = route.canChangeMode = route.canChangeFallback = true;
            route.fallback = false;
            route.choices = {{"Profile", true, true, RouteViewMode::Profile},
                             {"Proxy", false, false, RouteViewMode::Proxy},
                             {"Direct", false, false, RouteViewMode::Direct}};
            route.scenes = {{SceneViewId::Home, "Home", RouteViewMode::Profile}};
            int submissions = 0;
            CatalogActions actions{};
            actions.setRouteMode = [](auto, auto, auto) { QFAIL("Unexpected mode change"); };
            actions.selectScene = [](auto, auto, auto) { QFAIL("Unexpected scene selection"); };
            actions.setSceneMode = [](auto, auto, auto, auto) { QFAIL("Unexpected mapping"); };
            actions.setFallbackPolicy = [&](bool enabled, auto group, auto catalog, auto runtime) {
                QVERIFY(catalog == 7 && runtime == state.runtimeRevision);
                QVERIFY(enabled && (submissions == 0 ? !group : group == 8));
                ++submissions;
                state.busy = route.changingFallback = true;
                route.canChangeMode = route.canChangeFallback = false;
                state.error.clear();
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            window->activateWindow();
            QTRY_VERIFY(window->isActiveWindow());
            auto* stack = window->findChild<QStackedWidget*>();
            const auto entry = [&] {
                return button(window, english ? "Global routing" : "全局路由");
            };
            QVERIFY(stack && entry());
            entry()->click();
            const auto list = [&](const QString& name) {
                auto* body = stack->currentWidget();
                return body->objectName() == name ? qobject_cast<QTreeView*>(body)
                                                  : body->findChild<QTreeView*>(name);
            };
            const auto policy = [&] { return list("fallbackActions"); };
            const auto modes = [&] { return list("routingActions"); };
            const auto groups = [&] { return list("groupActions"); };
            const auto status = [](QTreeView* tree, int row) {
                return tree->model()->index(row, 0).data(Qt::AccessibleDescriptionRole).toString();
            };
            const auto activate = [](QTreeView* tree, int row) {
                QVERIFY(tree);
                const auto item = tree->model()->index(row, 0);
                QVERIFY(item.flags().testFlag(Qt::ItemIsEnabled));
                tree->setCurrentIndex(item);
                QTest::keyClick(tree, Qt::Key_Return);
            };
            const auto complete = [&](bool saved) {
                state.busy = route.changingFallback = false;
                route.canChangeMode = route.canChangeFallback = true;
                if (saved)
                    ++state.runtimeRevision;
                else
                    state.error = english ? "Could not save fallback settings. Try again."
                                          : "无法保存回退设置，请重试";
                view.presentCatalog(state);
            };
            QVERIFY(policy() && modes() && modes()->model()->rowCount() == 4);
            activate(modes(), 3);
            QVERIFY(list("sceneActions"));
            QTest::keyClick(list("sceneActions"), Qt::Key_Escape);
            QTRY_VERIFY(modes() && modes()->hasFocus() && modes()->currentIndex().row() == 3);
            QCOMPARE(policy()->model()->rowCount(), 1);
            activate(policy(), 0);
            QCOMPARE(status(policy(), 0), english ? "Off" : "关闭");
            QVERIFY(!modes()->model()->index(1, 0).flags().testFlag(Qt::ItemIsEnabled));
            route.fallback = route.groupsAvailable = true;
            complete(true);
            QCOMPARE(status(policy(), 0), english ? "On" : "开启");
            QCOMPARE(status(policy(), 1), english ? "Current node’s group" : "当前节点所在分组");
            activate(policy(), 1);
            QVERIFY(groups() && groups()->model()->rowCount() == 3);
            QCOMPARE(groups()->model()->index(1, 0).data().toString(),
                     english ? "Local nodes" : "本地");
            QVERIFY(!groups()->model()->index(0, 0).flags().testFlag(Qt::ItemIsEnabled));
            activate(groups(), 2);
            QCOMPARE(status(groups(), 0), english ? "Selected" : "已选择");
            QVERIFY(!groups()->model()->index(1, 0).flags().testFlag(Qt::ItemIsEnabled));
            complete(false);
            QCOMPARE(status(groups(), 0), english ? "Selected" : "已选择");
            activate(groups(), 2);
            route.fallbackGroupId = 8;
            complete(true);
            QCOMPARE(status(groups(), 2), english ? "Selected" : "已选择");
            QCOMPARE(submissions, 3);
            QTest::keyClick(groups(), Qt::Key_Escape);
            QTRY_VERIFY(policy() && policy()->hasFocus() && policy()->currentIndex().row() == 1);
            QCOMPARE(status(policy(), 1), "Pacific");
            QTest::keyClick(policy(), Qt::Key_Escape);
            QTRY_VERIFY(entry() && entry()->hasFocus());
        }
    }

    void interruptedActionsExpireOnInstanceVersionOrSelectionChange() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state{};
            state.available = state.canToggleConnection = true;
            state.catalogRevision = 2;
            state.runtimeRevision = 3;
            state.nodes = {{7, "Same", "HTTP"}, {9, "Same", "SOCKS5"}};
            state.selected = 7;
            state.interruption = InterruptedConnectionView{41, 7};
            int retries = 0, selections = 0;
            CatalogActions actions{};
            actions.toggleConnection = [&] { ++retries; };
            actions.select = [&](auto id) {
                QCOMPARE(id, 9u);
                ++selections;
            };
            actions.requestConnectionDetails = [](auto) { QFAIL("No active generation"); };
            view.bindCatalog(actions);
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(state);
            view.show();
            auto* target = view.window()->findChild<QToolButton*>("connectionTarget");
            auto* power = view.window()->findChild<QAbstractButton*>("connectionSwitch");
            QVERIFY(target && power && target->isEnabled() && power->isEnabled() &&
                    !power->isChecked());
            QCOMPARE(target->accessibleName(),
                     english ? "Connection interrupted · Same" : "连接已中断 · Same");
            for (int update = 0; update < 5; ++update) {
                target->click();
                QPointer<QDialog> old = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(old && old->objectName() == "interruptedConnection");
                power->click();
                if (update == 0)
                    ++state.interruption->instance;
                if (update == 1)
                    ++state.catalogRevision;
                if (update == 2)
                    ++state.runtimeRevision;
                if (update == 3)
                    view.bindCatalog(actions);
                if (update == 4)
                    state.selected = 9;
                view.presentCatalog(state);
                QVERIFY(!QApplication::activeModalWidget());
                if (old)
                    old->accept();
                QVERIFY(!retries && !selections);
            }
            QVERIFY(!target->isEnabled() && target->accessibleName() == "Same");
            state.selected = 7;
            view.presentCatalog(state);
            target->click();
            auto* modal = QApplication::activeModalWidget();
            QVERIFY(modal);
            auto* list = modal->findChild<QTreeView*>("interruptionChoices");
            QVERIFY(list && list->model()->rowCount() == 1);
            QTest::keyClick(list, Qt::Key_Return);
            QVERIFY(!QApplication::activeModalWidget() && selections == 1 && !retries);
            target->click();
            modal = QApplication::activeModalWidget();
            QVERIFY(modal);
            modal->findChild<QToolButton*>("confirmAction")->click();
            QCOMPARE(retries, 1);
            power->click();
            QCOMPARE(retries, 2);
            QCOMPARE(selections, 1);
            state.available = state.canToggleConnection = false;
            view.presentCatalog(state);
            QVERIFY(!target->isEnabled() && !power->isEnabled());
        }
    }

    void sceneSelectionAndPolicyEditingKeepSeparateFocusAndConfirmedMarkers() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state{};
            state.catalogRevision = 2;
            state.runtimeRevision = 3;
            state.nodes = {{7, "First", "HTTP"}};
            state.selected = 7;
            const auto* profile = english ? "Profile" : "配置";
            const auto* proxy = english ? "Proxy" : "代理";
            const auto* home = english ? "Home Wi-Fi" : "家庭 Wi-Fi";
            state.connection = ActiveConnectionDetailsView{"First", profile, {}};
            state.connectionGeneration = 4;
            state.routingAvailable = state.routing.canChangeMode = true;
            state.routing.choices = {
                {profile, true, true, RouteViewMode::Profile},
                {proxy, false, false, RouteViewMode::Proxy},
                {english ? "Direct" : "直连", false, false, RouteViewMode::Direct}};
            state.routing.scenes = {{SceneViewId::Home, home, RouteViewMode::Profile},
                                    {SceneViewId::Office, english ? "Office network" : "办公网络",
                                     RouteViewMode::Proxy},
                                    {SceneViewId::PublicNetwork,
                                     english ? "Public Wi-Fi" : "公共 Wi-Fi",
                                     RouteViewMode::Direct}};
            int selections = 0, mappings = 0;
            CatalogActions actions{};
            actions.setRouteMode = [](auto, auto, auto) {
                QFAIL("Scene editing must not switch to manual routing");
            };
            actions.selectScene = [&](auto id, auto catalog, auto runtime) {
                QVERIFY(id == SceneViewId::Home && catalog == 2 && runtime == 3);
                ++selections;
            };
            actions.setSceneMode = [&](auto id, auto mode, auto catalog, auto runtime) {
                QVERIFY(id == SceneViewId::Home && mode == RouteViewMode::Proxy && catalog == 2 &&
                        runtime == 4);
                ++mappings;
                state.busy = state.routing.changingMode = true;
                state.routing.canChangeMode = false;
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            window->activateWindow();
            QTRY_VERIFY(window->isActiveWindow());
            auto* stack = window->findChild<QStackedWidget*>();
            const auto route = [&] {
                return button(window, english ? "Global routing" : "全局路由");
            };
            QVERIFY(stack && route());
            route()->click();
            const auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
            const auto status = [&](int row) {
                return list()
                    ->model()
                    ->index(row, 0)
                    .data(Qt::AccessibleDescriptionRole)
                    .toString();
            };
            auto choose = [&](int row, int column = 0) {
                auto* tree = list();
                QVERIFY(tree);
                const auto cell = tree->model()->index(row, column);
                QVERIFY(cell.flags().testFlag(Qt::ItemIsEnabled));
                tree->setCurrentIndex(cell);
                QTest::keyClick(tree, Qt::Key_Return);
            };
            choose(3);
            QVERIFY(list() && list()->objectName() == "sceneActions");
            QCOMPARE(status(0), profile);
            choose(0);
            QCOMPARE(selections, 1);
            QCOMPARE(status(0), profile);
            state.routing.choices[0].selected = false;
            state.routing.scenes[0].selected = true;
            ++state.runtimeRevision;
            view.presentCatalog(state);
            QCOMPARE(status(0), english ? "Profile · Selected · Active" : "配置 · 已选择 · 生效中");
            QVERIFY(!list()->model()->index(0, 0).flags().testFlag(Qt::ItemIsEnabled));
            choose(0, 1);
            QVERIFY(list() && list()->objectName() == "sceneModeActions");
            choose(1);
            QCOMPARE(mappings, 1);
            QCOMPARE(status(0), english ? "Selected · Active" : "已选择 · 生效中");
            QVERIFY(status(1).isEmpty() &&
                    !list()->model()->index(1, 0).flags().testFlag(Qt::ItemIsEnabled));
            state.busy = state.routing.changingMode = false;
            state.routing.canChangeMode = true;
            state.routing.scenes[0].mode = RouteViewMode::Proxy;
            state.routing.choices[0].effective = false;
            state.routing.choices[1].effective = true;
            state.connection->route = proxy;
            ++state.runtimeRevision;
            view.presentCatalog(state);
            QCOMPARE(status(1), english ? "Selected · Active" : "已选择 · 生效中");
            QTest::keyClick(list(), Qt::Key_Escape);
            QTRY_VERIFY(list() && list()->objectName() == "sceneActions");
            QCOMPARE(list()->currentIndex(), list()->model()->index(0, 1));
            QTest::keyClick(list(), Qt::Key_Escape);
            QTRY_VERIFY(list() && list()->objectName() == "routingActions");
            QCOMPARE(list()->currentIndex().row(), 3);
            QCOMPARE(status(3), english ? "Home Wi-Fi · Selected" : "家庭 Wi-Fi · 已选择");
            QCOMPARE(status(1), english ? "Active" : "生效中");
            QVERIFY(list()->model()->index(1, 0).flags().testFlag(Qt::ItemIsEnabled));
            QTest::keyClick(list(), Qt::Key_Escape);
            QTRY_VERIFY(route() && route()->hasFocus());
            QCOMPARE(route()->accessibleDescription(),
                     english ? "Home Wi-Fi · Proxy" : "家庭 Wi-Fi · 代理");
            QCOMPARE(selections, 1);
            QCOMPARE(mappings, 1);
        }
    }

    void deletingSubscriptionKeepsTheOriginalSourceThroughBothDialogs() {
        ViewState view([] {});
        CatalogView state;
        state.catalogRevision = 5;
        state.runtimeRevision = 4;
        state.selected = 7;
        state.nodes = {{7, "Same", "HTTP", false, 1},
                       {9, "Same", "HTTP", false, 8},
                       {10, "Third", "HTTP", false, 8}};
        state.groups = {{1, "Local"}, {8, "Pacific", 71, "12:30"}};
        state.connection = ActiveConnectionDetailsView{"Same", "代理", {}};
        state.connectionGeneration = 6;
        state.clearScope = ClearNodesScope{41, 5, 4, 6, 7, 9, 3};
        auto& group = state.groups.back();
        auto& grant = state.subscriptionRemovals[group.id];
        grant = SubscriptionRemovalScope{*state.clearScope, 71, 8, 2, true, false};
        CatalogActions actions;
        int removals = 0;
        actions.deleteSubscription = [&](SubscriptionRemovalScope scope) {
            QVERIFY(grant == scope);
            ++removals;
        };
        actions.clear = [](auto) { QFAIL("Must not clear all groups"); };
        actions.toggleConnection = [] { QFAIL("No separate stop"); };
        view.bindCatalog(actions);
        view.presentCatalog(state);
        view.show();
        auto* tree = view.window()->findChild<QTreeView*>("nodeList");
        QVERIFY(tree && !tree->model()->index(0, 2).flags().testFlag(Qt::ItemIsEnabled));
        const auto detail = [&] { return tree->model()->index(1, 2); };
        const auto open = [&] {
            QVERIFY(detail().flags().testFlag(Qt::ItemIsEnabled));
            tree->setCurrentIndex(detail());
            QTest::keyClick(tree, Qt::Key_Return);
            auto* dialog = QApplication::activeModalWidget();
            QVERIFY(dialog && dialog->objectName() == "subscriptionDetails");
            auto* remove = dialog->findChild<QToolButton*>("deleteSubscription");
            QVERIFY(remove && remove->isEnabled());
            remove->click();
            dialog = QApplication::activeModalWidget();
            QVERIFY(dialog && dialog->objectName() == "deleteSubscriptionConfirmation");
            auto* question = dialog->findChild<QLabel*>();
            QVERIFY(question && question->text().contains("先断开连接") &&
                    question->text().contains("Pacific") && question->text().contains("2 个节点"));
        };
        for (int change = 0; change < 4; ++change) {
            open();
            QPointer<QDialog> old = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(old);
            if (change == 0)
                group.subscriptionId = ++grant.subscriptionId;
            if (change == 1)
                grant.catalog.generation = state.clearScope->generation =
                    ++state.connectionGeneration;
            if (change == 2)
                view.bindCatalog(actions);
            if (change == 3)
                old->reject();
            view.presentCatalog(state);
            QVERIFY(!QApplication::activeModalWidget());
            if (old)
                old->accept();
            QCOMPARE(removals, 0);
        }
        open();
        QPointer<QDialog> dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        dialog->accept();
        if (dialog)
            dialog->accept();
        QCOMPARE(removals, 1);
        state.busy = true;
        state.deletingSubscription = group.subscriptionId;
        view.presentCatalog(state);
        QVERIFY(!detail().flags().testFlag(Qt::ItemIsEnabled));
        auto* feedback = view.window()->findChild<QLabel*>("catalogFeedback");
        QVERIFY(feedback && feedback->text() == "正在删除订阅");
        state.busy = false;
        state.deletingSubscription.reset();
        state.error = "删除失败，请重试";
        view.presentCatalog(state);
        QVERIFY(feedback->text() == "删除失败，请重试" &&
                detail().flags().testFlag(Qt::ItemIsEnabled));
        QCOMPARE(removals, 1);
    }

    void clearingAllNodesRevokesDataActionsAndResetsTheEmptyHomePage() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.available = true;
            state.nodes = {{7, "Local", "HTTP", true, 1}, {9, "Imported", "HTTP", false, 8}};
            state.groups = {{1, "Local"}, {8, "Pacific", 71}};
            state.selected = 7;
            state.catalogRevision = 5;
            state.runtimeRevision = 4;
            state.clearScope = ClearNodesScope{41, 5, 4, {}, 7, {}, 2};
            int submitted = 0;
            CatalogActions actions{};
            actions.exportNodeList = [] { QFAIL("Unexpected export"); };
            actions.clear = [&](ClearNodesScope scope) {
                QVERIFY(state.clearScope == scope);
                ++submitted;
            };
            view.bindCatalog(actions);
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* stack = window->findChild<QStackedWidget*>();
            auto* data = button(window, english ? "Data" : "数据");
            auto* home = button(window, english ? "Home" : "首页");
            auto* search = window->findChild<QLineEdit*>("nodeSearch");
            QVERIFY(stack && data && home && search);
            QTest::keyClicks(search, "Imported");
            data->click();
            auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
            QVERIFY(list() && list()->objectName() == "dataActions");
            const auto canUse = [&](int row) {
                return list()->model()->index(row, 0).flags().testFlag(Qt::ItemIsEnabled);
            };
            QVERIFY(canUse(6) && canUse(7));
            list()->setCurrentIndex(list()->model()->index(7, 0));
            QTest::keyClick(list(), Qt::Key_Return);
            QPointer<QDialog> sheet = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(sheet && sheet->objectName() == "clearNodes");
            sheet->accept();
            QCOMPARE(submitted, 1);
            state.busy = state.clearingNodes = true;
            state.clearScope.reset();
            view.presentCatalog(state);
            QVERIFY(list() && !canUse(6) && !canUse(7));
            state.busy = state.clearingNodes = false;
            state.nodes.clear();
            state.groups.clear();
            state.selected.reset();
            ++state.catalogRevision;
            ++state.runtimeRevision;
            view.presentCatalog(state);
            QVERIFY(list() && !canUse(6) && !canUse(7));
            if (sheet)
                sheet->accept();
            QCOMPARE(submitted, 1);
            home->click();
            QVERIFY(list() && list()->model()->rowCount() == 4);
            QCOMPARE(list()->accessibleName(), english ? "Import nodes" : "节点导入");
            QVERIFY(!QApplication::activeModalWidget());
            data->click();
            QVERIFY(list() && !canUse(6) && !canUse(7));
            state.nodes = {{7, "New", "HTTP", false, 1}};
            state.groups = {{1, "Local"}};
            state.clearScope = ClearNodesScope{41, 7, 5, {}, {}, {}, 1};
            ++state.catalogRevision;
            view.presentCatalog(state);
            QVERIFY(list() && canUse(7) && list()->currentIndex().row() != 7);
            home->click();
            auto* newSearch = stack->currentWidget()->findChild<QLineEdit*>("nodeSearch");
            QVERIFY(newSearch && newSearch->text().isEmpty());
            QCOMPARE(submitted, 1);
        }
    }

    void onlineDeletionFreezesIdsEvenWhenDisplayNamesAreIdentical() {
        ViewState view([] {});
        CatalogView state;
        state.catalogRevision = 5;
        state.runtimeRevision = 4;
        state.selected = 7;
        state.nodes = {{7, "Same", "HTTP"}, {9, "Same", "HTTP"}};
        state.connection = ActiveConnectionDetailsView{"Same", "代理", {}};
        state.connectionGeneration = 6;
        state.clearScope = ClearNodesScope{41, 5, 4, 6, 7, 9, 2};
        CatalogActions actions;
        int submissions = 0;
        actions.clear = [&](ClearNodesScope scope) {
            QCOMPARE(scope, *state.clearScope);
            ++submissions;
        };
        actions.toggleConnection = [] { QFAIL("The SDK owns the stop before deletion"); };
        view.bindCatalog(actions);
        view.presentCatalog(state);
        view.show();
        auto* data = button(view.window(), "数据");
        auto* stack = view.window()->findChild<QStackedWidget*>();
        QVERIFY(data && stack);
        data->click();
        const auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
        const auto open = [&] {
            auto* tree = list();
            QVERIFY(tree);
            const auto item = tree->model()->index(7, 0);
            QVERIFY(item.flags().testFlag(Qt::ItemIsEnabled));
            tree->setCurrentIndex(item);
            QTest::keyClick(tree, Qt::Key_Return);
            QVERIFY(QApplication::activeModalWidget());
        };
        for (int change = 0; change < 8; ++change) {
            open();
            QPointer<QDialog> prior = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(prior);
            auto& scope = *state.clearScope;
            if (change == 0)
                ++scope.instance;
            if (change == 1)
                scope.catalogRevision = ++state.catalogRevision;
            if (change == 2)
                scope.runtimeRevision = ++state.runtimeRevision;
            if (change == 3)
                scope.generation = ++state.connectionGeneration;
            if (change == 4)
                scope.active = 7;
            if (change == 5)
                scope.selected = state.selected = 9;
            if (change == 6)
                view.bindCatalog(actions);
            if (change == 7) {
                scope.active.reset();
                state.connection = ActiveConnectionDetailsView{std::nullopt, "直连", {}};
            }
            view.presentCatalog(state);
            QVERIFY(!QApplication::activeModalWidget());
            if (prior)
                prior->accept();
            QCOMPARE(submissions, 0);
        }
        open();
        QPointer<QDialog> dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        state.nodes.front().latency = "14 ms";
        view.presentCatalog(state);
        QVERIFY(dialog && dialog->isVisible());
        dialog->accept();
        if (dialog)
            dialog->accept();
        QCOMPARE(submissions, 1);
        const auto grant = std::exchange(state.clearScope, {});
        state.busy = state.clearingNodes = true;
        view.presentCatalog(state);
        QVERIFY(list() && !list()->model()->index(7, 0).flags().testFlag(Qt::ItemIsEnabled));
        state.busy = state.clearingNodes = false;
        state.error = "删除失败，请重试";
        state.clearScope = grant;
        view.presentCatalog(state);
        QCOMPARE(list()->currentIndex().row(), 7);
        auto* feedback = view.window()->findChild<QLabel*>("catalogFeedback");
        QVERIFY(feedback && feedback->isVisible() && feedback->text() == "删除失败，请重试");
        QCOMPARE(submissions, 1);
    }

    void predictionRequiresConfirmationAndRetestsOnlyTheHostAfterSuccess_data() {
        QTest::addColumn<bool>("inScene");
        QTest::newRow("explicit proxy") << false;
        QTest::newRow("proxy through scene") << true;
    }

    void predictionRequiresConfirmationAndRetestsOnlyTheHostAfterSuccess() {
        QFETCH(bool, inScene);
        ViewState view([] {});
        CatalogView state;
        state.available = state.routingAvailable = state.routing.canChangeMode = true;
        state.catalogRevision = 4;
        state.runtimeRevision = 6;
        state.profiles = {{1, "default.conf", 0, 11, true, false}, {7, "work.conf", 1, 40, false, true}};
        state.routing.choices = {{"配置", false, false, RouteViewMode::Profile},
                                 {"代理", !inScene, false, RouteViewMode::Proxy}};
        if (inScene)
            state.routing.scenes = {{SceneViewId::Home, "家庭 Wi-Fi", RouteViewMode::Proxy, true}};
        CatalogActions actions{};
        ShowRoutePrediction deliver;
        std::vector<std::string> inputs;
        int switches = 0, cancelled = 0;
        actions.cancelDetails = [&] { ++cancelled; };
        actions.predictDomainRoute = [&](auto profile, std::string input, auto reply) {
            QCOMPARE(profile, 7u);
            inputs.push_back(std::move(input));
            deliver = std::move(reply);
        };
        actions.setRouteMode = [&](auto mode, auto catalog, auto runtime) {
            QVERIFY(mode == RouteViewMode::Profile && catalog == 4 && runtime == 6);
            ++switches;
            state.busy = state.routing.changingMode = true;
            state.routing.canChangeMode = false;
            view.presentCatalog(state);
        };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* config = button(view.window(), "配置");
        auto* stack = view.window()->findChild<QStackedWidget*>();
        QVERIFY(config && stack);
        config->click();
        const auto dialog = [] { return QApplication::activeModalWidget(); };
        const auto open = [&] {
            auto* tree = qobject_cast<QTreeView*>(stack->currentWidget());
            QVERIFY(tree);
            tree->setCurrentIndex(tree->model()->index(2, 0));
            QTest::keyClick(tree, Qt::Key_Return);
            QVERIFY(dialog() && dialog()->objectName() == "ruleTest");
            auto* field = dialog()->findChild<QLineEdit*>("routeDestination");
            auto* test = dialog()->findChild<QToolButton*>("confirmAction");
            QVERIFY(field && test);
            field->setText("https://X.local/path?private");
            test->click();
        };
        const RoutePredictionView summary{7, 4, 6, RouteViewMode::Proxy, 2, PredictedAction::Direct,
                                          PredictedAction::Proxy, "x.local"};
        open();
        QVERIFY(deliver && inputs.size() == 1);
        auto stale = deliver;
        QTest::keyClick(dialog(), Qt::Key_Escape);
        QCOMPARE(cancelled, 1);
        open();
        stale(summary);
        QVERIFY(dialog() && dialog()->objectName() == "ruleTest");
        deliver(summary);
        auto* result = dialog()->findChild<QLabel*>("predictionResult");
        QVERIFY(result);
        QCOMPARE(result->text(), "work.conf\nx.local\n命中第 2 行 · 直连\n模式覆盖 · 代理\n预测结果 · 代理\n目录 4 · 运行 6");
        QTest::keyClick(dialog(), Qt::Key_Escape);
        QVERIFY(!dialog() && !switches);
        open();
        deliver(summary);
        auto* confirm = dialog()->findChild<QToolButton*>("confirmAction");
        QVERIFY(confirm && confirm->isVisible());
        confirm->click();
        QVERIFY(!dialog() && switches == 1 && inputs.size() == 3);
        state.busy = state.routing.changingMode = false;
        state.routing.canChangeMode = true;
        state.routing.choices[0].selected = true;
        state.routing.choices[1].selected = false;
        if (inScene)
            state.routing.scenes.front().selected = false;
        ++state.runtimeRevision;
        view.presentCatalog(state);
        QVERIFY(dialog() && inputs.size() == 4 && inputs.back() == "x.local");
        auto fresh = summary;
        fresh.runtimeRevision = 7;
        fresh.mode = RouteViewMode::Profile;
        fresh.effective = PredictedAction::Direct;
        deliver(fresh);
        result = dialog()->findChild<QLabel*>("predictionResult");
        QVERIFY(result && result->text().contains("路由 · 配置") && result->text().contains("目录 4 · 运行 7"));
        QVERIFY(!dialog()->findChild<QToolButton*>("confirmAction")->isVisible());
        ++state.runtimeRevision;
        view.presentCatalog(state);
        QVERIFY(!dialog() && inputs.size() == 4 && switches == 1);
    }

    void directSelectionKeepsTheConfirmedEntryWithoutAnActiveProxy() {
        ViewState view([] {});
        CatalogView state{};
        state.catalogRevision = 2;
        state.runtimeRevision = 3;
        state.nodes = {{7, "First", "HTTP"}, {9, "Second", "HTTP"}};
        state.selected = 7;
        state.connection = ActiveConnectionDetailsView{"First", "代理", {}};
        state.connectionGeneration = 4;
        state.canSelectOnline = true;
        state.routingAvailable = state.routing.canChangeMode = true;
        state.routing.choices = {{"配置", false, false, RouteViewMode::Profile},
                                 {"代理", true, true, RouteViewMode::Proxy},
                                 {"直连", false, false, RouteViewMode::Direct}};
        int switches = 0, selections = 0;
        CatalogActions actions{};
        actions.setRouteMode = [&](auto mode, auto catalog, auto runtime) {
            QVERIFY(mode == RouteViewMode::Direct && catalog == 2 && runtime == 3);
            ++switches;
        };
        actions.select = [&](auto target) {
            QCOMPARE(target, 9u);
            ++selections;
        };
        view.bindCatalog(actions);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        window->activateWindow();
        QTRY_VERIFY(window->isActiveWindow());
        auto* route = button(window, "全局路由");
        QVERIFY(route && route->isEnabled());
        route->click();
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(stack);
        const auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
        QVERIFY(list() && list()->model()->rowCount() == 3);
        list()->setCurrentIndex(list()->model()->index(2, 0));
        QTest::keyClick(list(), Qt::Key_Return);
        QCOMPARE(switches, 1);
        QVERIFY(
            list()->model()->index(2, 0).data(Qt::AccessibleDescriptionRole).toString().isEmpty());
        state.connection = ActiveConnectionDetailsView{std::nullopt, "直连", "00:00:12", 7};
        ++state.runtimeRevision;
        state.routing.choices[1].selected = state.routing.choices[1].effective = false;
        state.routing.choices[2].selected = state.routing.choices[2].effective = true;
        view.presentCatalog(state);
        QCOMPARE(list()->model()->index(2, 0).data(Qt::AccessibleDescriptionRole).toString(),
                 "已选择 · 生效中");
        QTRY_VERIFY(window->focusWidget());
        QTest::keyClick(window->focusWidget(), Qt::Key_Escape);
        QTRY_VERIFY(button(window, "全局路由") && button(window, "全局路由")->hasFocus());
        QCOMPARE(button(window, "全局路由")->accessibleDescription(), "直连");
        auto* tree = stack->currentWidget()->findChild<QTreeView*>("nodeList");
        QVERIFY(tree && tree->isVisible());
        const auto row = tree->model()->index(1, 0, tree->model()->index(0, 0));
        tree->setCurrentIndex(row);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(selections, 1);
        QVERIFY(button(window, "First"));
        state.selected = 9;
        ++state.runtimeRevision;
        view.presentCatalog(state);
        auto* target = button(window, "Second");
        QVERIFY(target && target->isEnabled());
        target->click();
        auto* dialog = QApplication::activeModalWidget();
        QVERIFY(dialog && dialog->objectName() == "connectionDetails");
        QVERIFY(std::ranges::any_of(dialog->findChildren<QLabel*>(), [](auto* label) {
            const auto text = label->text().simplified();
            return text.contains("所选节点 Second") && text.contains("实际出口 无") &&
                   text.contains("路由 直连");
        }));
        auto* confirm = dialog->findChild<QToolButton*>("confirmAction");
        QVERIFY(confirm && !confirm->isVisible());
        QTest::keyClick(dialog, Qt::Key_Escape);
        QCOMPARE(selections, 1);
    }

    void routingKeepsThePriorChoiceUntilTheCurrentSnapshotConfirmsIt() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state{};
            state.catalogRevision = 3;
            state.runtimeRevision = 5;
            state.nodes = {{1, "First", "HTTP"}};
            state.selected = 1;
            const auto* profile = english ? "Profile" : "配置";
            const auto* proxy = english ? "Proxy" : "代理";
            state.connection = ActiveConnectionDetailsView{"First", profile, {}};
            state.connectionGeneration = 4;
            state.routingAvailable = state.routing.canChangeMode = true;
            state.routing.choices = {{profile, true, true, RouteViewMode::Profile},
                                     {proxy, false, false, RouteViewMode::Proxy}};
            CatalogActions actions{};
            int requests = 0;
            actions.setRouteMode = [&](auto mode, auto catalog, auto runtime) {
                QCOMPARE(mode, RouteViewMode::Proxy);
                QCOMPARE(catalog, 3u);
                QCOMPARE(runtime, 5u);
                ++requests;
                state.busy = state.routing.changingMode = true;
                state.routing.canChangeMode = false;
                state.error.clear();
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* route = button(window, english ? "Global routing" : "全局路由");
            auto* stack = window->findChild<QStackedWidget*>();
            auto* feedback = window->findChild<QLabel*>("catalogFeedback");
            QVERIFY(route && stack && feedback && route->isEnabled());
            QCOMPARE(route->accessibleDescription(), profile);
            route->click();
            const auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
            const auto cell = [&](int row) { return list()->model()->index(row, 0); };
            const auto enabled = [&](int row) {
                return cell(row).flags().testFlag(Qt::ItemIsEnabled);
            };
            const auto status = [&](int row) {
                return cell(row).data(Qt::AccessibleDescriptionRole).toString();
            };
            QVERIFY(list() && list()->model()->rowCount() == 2);
            QVERIFY(!enabled(0) && enabled(1));
            QTest::keyClick(list(), Qt::Key_Return);
            QCOMPARE(requests, 1);
            QVERIFY(list() && !enabled(0) && !enabled(1));
            QCOMPARE(status(0), english ? "Selected · Active" : "已选择 · 生效中");
            QVERIFY(status(1).isEmpty());
            QCOMPARE(feedback->text(), english ? "Switching routing mode" : "正在切换路由");
            QTest::keyClick(list(), Qt::Key_Return);
            QCOMPARE(requests, 1);
            state.busy = state.routing.changingMode = false;
            state.routing.canChangeMode = true;
            state.error =
                english ? "Could not switch routing mode. Try again." : "无法切换路由，请重试";
            view.presentCatalog(state);
            QVERIFY(list() && !enabled(0) && enabled(1) && status(1).isEmpty());
            QCOMPARE(feedback->text(), QString::fromStdString(state.error));
            QTest::keyClick(list(), Qt::Key_Return);
            QCOMPARE(requests, 2);
            state.busy = state.routing.changingMode = false;
            state.routing.canChangeMode = true;
            state.connection->route = proxy;
            ++state.runtimeRevision;
            state.routing.choices = {{profile, false, false, RouteViewMode::Profile},
                                     {proxy, true, true, RouteViewMode::Proxy}};
            view.presentCatalog(state);
            QVERIFY(list() && enabled(0) && !enabled(1) && status(0).isEmpty());
            QCOMPARE(status(1), english ? "Selected · Active" : "已选择 · 生效中");
            QVERIFY(!feedback->isVisible());
            view.setDisconnectedConfirmed(true);
            state.connection.reset();
            state.connectionGeneration = 0;
            state.available = true;
            state.routing.choices[1].effective = false;
            view.presentCatalog(state);
            QVERIFY(list() && enabled(0) && !enabled(1));
            QCOMPARE(status(1), english ? "Selected" : "已选择");
            view.bindCatalog({});
            QVERIFY(list() && !enabled(0) && !enabled(1));
            QCOMPARE(requests, 2);
        }
    }

    void restoringRequiresConfirmationOfTheCurrentDefaultAndBothVersions() {
        ViewState view([] {});
        CatalogView state{};
        state.catalogRevision = 3;
        state.runtimeRevision = 5;
        state.available = state.canActivateProfile = true;
        state.profiles = {{1, "default.conf", 0, 12, true, true},
                          {7, "work.conf", 1700000000, 11, false, false}};
        CatalogActions actions{};
        int defaults = 0, restores = 0;
        actions.requestProfileDetails = [](auto id, auto reply) {
            QCOMPARE(id, 7u);
            reply({"MATCH,PROXY"});
        };
        actions.activateProfile = [](auto, auto, auto) { QFAIL("Unexpected direct activation"); };
        actions.setDefaultProfile = [&](auto id, auto catalog, auto runtime) {
            QVERIFY(id == 7 && catalog == 3 && runtime == 5);
            ++defaults;
        };
        actions.restoreDefaultProfile = [&](auto id, auto catalog, auto runtime) {
            QVERIFY(id == 7 && catalog == 4 && runtime == 6);
            ++restores;
        };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* config = button(view.window(), "配置");
        auto* stack = view.window()->findChild<QStackedWidget*>();
        QVERIFY(config && stack);
        config->click();
        const auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
        const auto modal = [] { return qobject_cast<QDialog*>(QApplication::activeModalWidget()); };
        const auto press = [&](int row, int column) {
            auto* tree = list();
            QVERIFY(tree);
            tree->setCurrentIndex(tree->model()->index(row, column));
            QTest::keyClick(tree, Qt::Key_Return);
        };
        QVERIFY(!list()->model()->index(0, 0).flags().testFlag(Qt::ItemIsEnabled));
        press(4, 1);
        QVERIFY(modal());
        auto* makeDefault = modal()->findChild<QToolButton*>("setDefaultProfile");
        QVERIFY(makeDefault);
        makeDefault->click();
        QVERIFY(!modal() && defaults == 1 && !restores);
        QVERIFY(!list()->model()->index(0, 0).flags().testFlag(Qt::ItemIsEnabled));
        ++state.catalogRevision;
        state.profiles[0].isDefault = false;
        state.profiles[1].isDefault = true;
        view.presentCatalog(state);
        press(0, 0);
        QPointer<QDialog> old = modal();
        QVERIFY(old && old->objectName() == "restoreDefaultProfile");
        ++state.runtimeRevision;
        view.presentCatalog(state);
        if (old)
            old->accept();
        QVERIFY(!modal() && !restores);
        press(0, 0);
        QVERIFY(modal());
        modal()->reject();
        QCOMPARE(restores, 0);
        press(0, 0);
        QVERIFY(modal());
        modal()->accept();
        QCOMPARE(restores, 1);
        ++state.runtimeRevision;
        state.profiles[0].active = false;
        state.profiles[1].active = true;
        view.presentCatalog(state);
        QVERIFY(!list()->model()->index(0, 0).flags().testFlag(Qt::ItemIsEnabled));
    }

    void activationUsesTheDisplayedVersionsAndWaitsForTheNewMark() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state{};
            state.catalogRevision = 3;
            state.runtimeRevision = 5;
            state.connection = ActiveConnectionDetailsView{"First", "Profile", {}};
            state.connectionGeneration = 4;
            state.profiles = {{1, "default.conf", 0, 11, true, true},
                              {7, "work.conf", 1700000000, 41, false, false}};
            CatalogActions actions{};
            int saves = 0, cancelled = 0;
            ShowProfileRules reply;
            actions.requestProfileDetails = [&](auto id, auto display) {
                QCOMPARE(id, 7u);
                reply = std::move(display);
            };
            actions.cancelDetails = [&] { ++cancelled; };
            actions.activateProfile = [&](auto id, auto catalog, auto runtime) {
                QCOMPARE(id, 7u);
                QCOMPARE(catalog, 3u);
                QCOMPARE(runtime, 5u);
                ++saves;
                state.busy = state.activatingProfile = true;
                state.canActivateProfile = false;
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* config = button(window, english ? "Profiles" : "配置");
            auto* home = button(window, english ? "Home" : "首页");
            auto* stack = window->findChild<QStackedWidget*>();
            auto* feedback = window->findChild<QLabel*>("catalogFeedback");
            QVERIFY(config && home && stack && feedback);
            config->click();
            const auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
            auto press = [&](int column) {
                auto* tree = list();
                QVERIFY(tree);
                tree->setCurrentIndex(tree->model()->index(4, column));
                QTest::keyClick(tree, Qt::Key_Return);
            };
            const auto active = [&](int row) {
                return list()
                    ->model()
                    ->index(row, 0)
                    .data(Qt::AccessibleTextRole)
                    .toString()
                    .endsWith(english ? "Active" : "已启用");
            };
            press(0);
            QCOMPARE(saves, 0);
            press(1);
            QVERIFY(reply);
            home->click();
            reply({"MATCH,PROXY"});
            QVERIFY(!QApplication::activeModalWidget() && cancelled == 1);
            config->click();
            state.canActivateProfile = true;
            view.presentCatalog(state);
            press(1);
            reply({"DOMAIN,example.invalid,DIRECT", "MATCH,PROXY"});
            auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(modal && modal->objectName() == "profileDetails");
            modal->accept();
            QVERIFY(saves == 1 && active(3) && !active(4));
            QCOMPARE(list()->currentIndex().siblingAtColumn(0).data().toString(), "work.conf");
            QCOMPARE(feedback->text(), english ? "Activating profile" : "正在启用配置");
            press(0);
            QCOMPARE(saves, 1);
            state.busy = state.activatingProfile = false;
            state.canActivateProfile = true;
            ++state.runtimeRevision;
            state.profiles[0].active = false;
            state.profiles[1].active = true;
            view.presentCatalog(state);
            QVERIFY(!active(3) && active(4) && feedback->text().isEmpty());
            press(0);
            QCOMPARE(saves, 1);
        }
    }

    void replacementOnlyOpensForFailedGroupsAndCancelsStalePreviews() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.nodes = {{7, "A", "HTTP", true, 8}, {9, "B", "HTTP", false, 9}};
            state.groups = {{8, "Pacific", 71, "12:30", GroupRefresh::Failed, true},
                            {9, "East", 72, "12:31"}};
            state.selected = 7;
            state.connectionGeneration = 8;
            state.connection = ActiveConnectionDetailsView{"A", "Profile", {}};
            state.canRefreshSubscription = true;
            CatalogActions actions;
            actions.refreshSubscription = [](auto) { QFAIL("Unexpected refresh"); };
            int saves = 0, releases = 0;
            std::function<void(std::optional<SubscriptionPreviewView>)> ready;
            actions.prepareSubscriptionReplacement = [&](auto id, std::string url, auto deliver) {
                QCOMPARE(id, 71u);
                QCOMPARE(url, "https://source.invalid/new");
                ready = std::move(deliver);
            };
            actions.resolveSubscriptionReplacement = [&](bool accepted) {
                accepted ? ++saves : ++releases;
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* tree = view.window()->findChild<QTreeView*>("nodeList");
            QVERIFY(tree);
            const auto detail = tree->model()->index(0, 2);
            QVERIFY(!tree->model()->index(1, 2).flags().testFlag(Qt::ItemIsEnabled));
            const auto modal = [] {
                return qobject_cast<QDialog*>(QApplication::activeModalWidget());
            };
            for (int round = 0; round < 3; ++round) {
                tree->setCurrentIndex(detail);
                QTest::keyClick(tree, Qt::Key_Return);
                QVERIFY(modal() && modal()->objectName() == "subscriptionDetails");
                auto* replace = modal()->findChild<QToolButton*>("replaceSubscriptionSource");
                QVERIFY(replace && replace->isEnabled());
                replace->click();
                QVERIFY(modal() && modal()->objectName() == "subscriptionReplacement");
                auto* url = modal()->findChild<QLineEdit*>("subscriptionAddress");
                QVERIFY(url && url->text().isEmpty() && url->echoMode() == QLineEdit::Password);
                url->setText("https://source.invalid/new");
                modal()->accept();
                QVERIFY(ready && url->text().isEmpty());
                if (!round) {
                    ++state.runtimeRevision;
                    view.presentCatalog(state);
                    ready(SubscriptionPreviewView{"Pacific", 1});
                    QVERIFY(!modal() && releases == 1 && !saves);
                    continue;
                }
                ready(SubscriptionPreviewView{"Pacific", 1});
                QVERIFY(modal() && modal()->objectName() == "subscriptionPreview");
                if (round == 1)
                    modal()->reject();
                else
                    modal()->accept();
                QVERIFY(!modal());
            }
            QVERIFY(saves == 1 && releases == 2);
            state.groups[0].refresh = GroupRefresh::Idle;
            state.groups[0].replaceSource = false;
            view.presentCatalog(state);
            QVERIFY(!detail.flags().testFlag(Qt::ItemIsEnabled));
        }
    }

    void refreshAllCanCancelOnlyTheCurrentBatchAndRetryOnlyTheFailedSource() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.nodes = {{7, "A", "HTTP", true, 8},
                           {9, "B", "HTTP", false, 9},
                           {10, "C", "HTTP", false, 10}};
            state.groups = {
                {8, "Pacific", 71, "12:30"}, {9, "East", 72, "12:31"}, {10, "West", 73, "12:32"}};
            state.selected = 7;
            state.connectionGeneration = 8;
            state.connection = ActiveConnectionDetailsView{"A", "Profile", {}};
            state.canRefreshSubscription = true;
            int batches = 0, cancels = 0, singles = 0;
            CatalogActions actions;
            actions.refreshSubscription = [&](auto id) {
                QCOMPARE(id, 72u);
                ++singles;
            };
            actions.refreshAll = [&] {
                ++batches;
                state.busy = true;
                state.canRefreshSubscription = false;
                state.refreshBatch = RefreshBatchState::Waiting;
                for (auto& group : state.groups)
                    group.refresh = GroupRefresh::Pending;
                view.presentCatalog(state);
            };
            actions.cancelRefreshAll = [&] {
                ++cancels;
                state.refreshBatch = RefreshBatchState::Cancelling;
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* tree = window->findChild<QTreeView*>("nodeList");
            auto* batch = window->findChild<QToolButton*>("refreshAll");
            QVERIFY(tree && batch && batch->isEnabled());
            const auto group = [&](int i) { return tree->model()->index(i, 0); };
            const auto subtitle = [&](int i) { return group(i).data(Qt::UserRole + 1).toString(); };
            QCOMPARE(batch->accessibleName(), english ? "Refresh all" : "全部更新");
            batch->click();
            QVERIFY(!batch->isEnabled() && batches == 1);
            QCOMPARE(subtitle(2), english ? "12:32 · Pending" : "12:32 · 待更新");
            state.groups[0].refresh = GroupRefresh::Idle;
            state.groups[0].updatedAt = "14:10";
            state.groups[1].refresh = GroupRefresh::Failed;
            state.refreshBatch = RefreshBatchState::Cancellable;
            view.presentCatalog(state);
            QVERIFY(!group(1).siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled));
            QCOMPARE(batch->accessibleName(), english ? "Cancel refresh" : "取消更新");
            QTest::keyClick(batch, Qt::Key_Space);
            QCOMPARE(batch->accessibleName(), english ? "Cancelling" : "正在取消");
            batch->click();
            QVERIFY(!batch->isEnabled() && cancels == 1);
            state.groups[2].refresh = GroupRefresh::Skipped;
            state.refreshBatch = RefreshBatchState::Idle;
            state.busy = false;
            state.canRefreshSubscription = true;
            view.presentCatalog(state);
            QCOMPARE(batch->accessibleName(), english ? "Refresh all" : "全部更新");
            QCOMPARE(subtitle(0), "14:10");
            QCOMPARE(subtitle(1), english ? "12:31 · Update failed" : "12:31 · 更新失败");
            QCOMPARE(subtitle(2), english ? "12:32 · Skipped" : "12:32 · 未执行");
            tree->setCurrentIndex(group(1).siblingAtColumn(1));
            QTest::keyClick(tree, Qt::Key_Return);
            QVERIFY(singles == 1 && batches == 1 && cancels == 1);
        }
    }

    void priorityStopRemainsAvailableWhileTheSubscriptionIsChecked() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.nodes = {{7, "First", "HTTP", true, 8}};
            state.groups = {{8, "Pacific", 71, "12:30"}};
            state.selected = 7;
            state.connectionGeneration = 8;
            state.connection = ActiveConnectionDetailsView{"First", "Profile", {}};
            state.busy = state.canToggleConnection = true;
            int stops = 0;
            CatalogActions actions;
            actions.toggleConnection = [&] {
                ++stops;
                state.disconnecting = true;
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            QTRY_VERIFY(window->isActiveWindow());
            QAbstractButton* power = nullptr;
            for (auto* item : window->findChildren<QAbstractButton*>())
                if (item->accessibleName() == (english ? "Connect" : "连接"))
                    power = item;
            auto* tree = window->findChild<QTreeView*>("nodeList");
            QVERIFY(tree && power && !power->isEnabled() && power->isChecked());
            const auto group = tree->model()->index(0, 0);
            for (int attempt = 1; attempt <= 2; ++attempt) {
                state.groups[0].refresh =
                    attempt == 1 ? GroupRefresh::Updating : GroupRefresh::Checking;
                state.disconnecting = false;
                view.presentCatalog(state);
                QVERIFY(power->isEnabled() && power->isChecked());
                if (attempt == 1)
                    QTest::mouseClick(power, Qt::LeftButton);
                else
                    QTest::keyClick(tree, Qt::Key_Return, Qt::ControlModifier);
                QCOMPARE(stops, attempt);
                QVERIFY(button(window, english ? "Disconnecting" : "正在断开"));
                QVERIFY(!power->isEnabled() && power->isChecked());
                power->click();
                QTest::keyClick(tree, Qt::Key_Return, Qt::ControlModifier);
                QCOMPARE(stops, attempt);
            }
            view.setDisconnectedConfirmed(true);
            state.connection.reset();
            state.connectionGeneration = 0;
            state.disconnecting = false;
            view.presentCatalog(state);
            QVERIFY(!power->isEnabled() && !power->isChecked());
            QVERIFY(button(window, "First"));
            QCOMPARE(group.data(Qt::UserRole + 1).toString(),
                     english ? "12:30 · Checking" : "12:30 · 正在核查");
            QTest::keyClick(tree, Qt::Key_Return, Qt::ControlModifier);
            QCOMPARE(stops, 2);
        }
    }

    void subscriptionRefreshUsesTheSourceAndKeepsFeedbackOnThatGroup() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.catalogRevision = 4;
            state.runtimeRevision = 2;
            state.nodes = {{7, "First", "HTTP", true, 8}, {9, "Next", "HTTP", false, 10}};
            state.groups = {{8, "Pacific", 71, "12:30"}, {10, "East", 72, "13:20"}};
            state.selected = 7;
            state.connectionGeneration = 8;
            state.connection = ActiveConnectionDetailsView{"First", "Profile", {}};
            int calls = 0;
            CatalogActions actions;
            actions.refreshSubscription = [&](auto source) {
                QCOMPARE(source, 71u);
                ++calls;
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* tree = view.window()->findChild<QTreeView*>("nodeList");
            auto* feedback = view.window()->findChild<QLabel*>("catalogFeedback");
            auto* all = view.window()->findChild<QToolButton*>("refreshAll");
            QVERIFY(tree && feedback && all && all->isHidden());
            const auto group = tree->model()->index(0, 0);
            const auto refresh = group.siblingAtColumn(1);
            QVERIFY(!refresh.flags().testFlag(Qt::ItemIsEnabled));
            state.canRefreshSubscription = true;
            view.presentCatalog(state);
            QCOMPARE(refresh.data(Qt::AccessibleTextRole).toString(),
                     english ? "Pacific, refresh subscription" : "Pacific，更新订阅");
            tree->setCurrentIndex(refresh);
            QTest::keyClick(tree, Qt::Key_Return);
            QCOMPARE(calls, 1);
            state.busy = true;
            state.groups[0].refresh = GroupRefresh::Updating;
            view.presentCatalog(state);
            QCOMPARE(group.data(Qt::UserRole + 1).toString(),
                     english ? "12:30 · Updating" : "12:30 · 更新中");
            QVERIFY(!refresh.flags().testFlag(Qt::ItemIsEnabled));
            QTest::keyClick(tree, Qt::Key_Return);
            QCOMPARE(calls, 1);
            state.groups[0].refresh = GroupRefresh::Checking;
            view.presentCatalog(state);
            QCOMPARE(group.data(Qt::UserRole + 1).toString(),
                     english ? "12:30 · Checking" : "12:30 · 正在核查");
            state.busy = false;
            state.groups[0].refresh = GroupRefresh::Failed;
            view.presentCatalog(state);
            QCOMPARE(group.data(Qt::UserRole + 1).toString(),
                     english ? "12:30 · Update failed" : "12:30 · 更新失败");
            QCOMPARE(refresh.data(Qt::AccessibleTextRole).toString(),
                     english ? "Pacific, retry refresh" : "Pacific，重试更新");
            QVERIFY(feedback->text().isEmpty());
            QCOMPARE(tree->model()->index(1, 0).data(Qt::UserRole + 1).toString(), "13:20");
            QCOMPARE(tree->currentIndex(), refresh);
            QTest::keyClick(tree, Qt::Key_Return);
            QCOMPARE(calls, 2);
            state.groups[0].refresh = GroupRefresh::Idle;
            state.groups[0].updatedAt = "14:20";
            ++state.catalogRevision;
            view.presentCatalog(state);
            QCOMPARE(group.data(Qt::UserRole + 1).toString(), "14:20");
            state.canRefreshSubscription = false;
            view.presentCatalog(state);
            QVERIFY(!refresh.flags().testFlag(Qt::ItemIsEnabled));
        }
    }

    void onlineSubscriptionWaitsOnOneCancellableSaveAndKeepsBothGroupTimes() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.catalogRevision = 4;
            state.runtimeRevision = 2;
            state.nodes = {{7, "First", "HTTP", false, 2}};
            state.groups = {{2, "Pacific", 2, "2026-12-01 12:30:00"}};
            state.selected = 7;
            state.connectionGeneration = 8;
            state.connection = ActiveConnectionDetailsView{"First", "Profile", {}};
            state.canAppendSubscriptionOnline = true;
            int saves = 0, cancels = 0;
            CatalogActions actions;
            actions.prepareSubscription = [&](SubscriptionDraft input, auto ready) {
                QCOMPARE(input.name, "Studio");
                state.busy = true;
                state.error.clear();
                view.presentCatalog(state);
                state.busy = false;
                view.presentCatalog(state);
                ready(SubscriptionPreviewView{"Studio", 1});
            };
            actions.resolveSubscription = [&](bool accepted) {
                QVERIFY(accepted);
                ++saves;
                state.busy = true;
                view.presentCatalog(state);
            };
            actions.cancelSubscriptionCommit = [&] {
                ++cancels;
                state.canCancelSubscription = false;
                state.cancellingSubscription = true;
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* stack = window->findChild<QStackedWidget*>();
            auto* add = window->findChild<QToolButton*>("titleAdd");
            auto* feedback = window->findChild<QLabel*>("catalogFeedback");
            QVERIFY(stack && add && add->isEnabled() && feedback);
            add->click();
            auto* form = stack->currentWidget();
            auto* type = form->findChild<QComboBox*>("nodeType");
            auto* preview = form->findChild<QToolButton*>("previewSubscription");
            auto* name = form->findChild<QLineEdit*>("subscriptionRemark");
            auto* url = form->findChild<QLineEdit*>("subscriptionAddress");
            auto* agent = form->findChild<QLineEdit*>("subscriptionUserAgent");
            QVERIFY(type && preview && name && url && agent);
            QVERIFY(type->count() == 1 && !type->isEnabled());
            name->setText("Studio");
            for (int attempt = 1; attempt <= 3; ++attempt) {
                QCOMPARE(name->text(), "Studio");
                QVERIFY(agent->text().isEmpty() && url->text().isEmpty());
                agent->setText("Fixture");
                url->setText("https://source.invalid/list");
                preview->click();
                auto* summary = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(summary && summary->objectName() == "subscriptionPreview");
                auto* cancel = summary->findChild<QToolButton*>("cancelAction");
                summary->accept();
                summary->accept();
                QCOMPARE(saves, attempt);
                QVERIFY(cancel && !cancel->isEnabled());
                QCOMPARE(feedback->text(), english ? "Adding subscription" : "正在添加订阅");
                QCOMPARE(feedback->palette().color(QPalette::WindowText), QColor("#bdc7d3"));
                state.canCancelSubscription = true;
                view.presentCatalog(state);
                QVERIFY(cancel->isEnabled());
                if (attempt == 1) {
                    state.error = english ? "Could not add the subscription. Try again."
                                          : "添加订阅失败，请重试";
                } else if (attempt == 2) {
                    QTest::keyClick(summary, Qt::Key_Escape);
                    summary->reject();
                    QVERIFY(!cancel->isEnabled() && summary->isVisible());
                    QCOMPARE(cancels, 1);
                    QCOMPARE(feedback->text(), english ? "Cancelling" : "正在取消");
                    state.cancellingSubscription = false;
                    state.subscriptionCancelled = true;
                } else {
                    ++state.catalogRevision;
                    state.groups.push_back({3, "Studio", 3, "2026-12-26 13:00:00"});
                    state.nodes.push_back({9, "New", "HTTP", false, 3});
                    view.presentCatalog(state);
                    QVERIFY(summary->isVisible());
                }
                state.busy = false;
                state.canCancelSubscription = false;
                view.presentCatalog(state);
                QVERIFY(!QApplication::activeModalWidget());
                if (attempt == 1) {
                    QCOMPARE(feedback->text(), QString::fromStdString(state.error));
                } else if (attempt == 2) {
                    state.subscriptionCancelled = false;
                    view.presentCatalog(state);
                    QCOMPARE(feedback->text(),
                             english ? "Subscription cancelled." : "已取消添加订阅");
                }
            }
            auto* tree = stack->currentWidget()->findChild<QTreeView*>("nodeList");
            QVERIFY(tree && tree->isVisible() && !feedback->isVisible());
            auto* model = tree->model();
            QCOMPARE(model->rowCount(), 2);
            for (int i = 0; i < 2; ++i) {
                auto group = model->index(i, 0);
                QCOMPARE(group.data(Qt::UserRole + 1).toString(),
                         QString::fromStdString(state.groups[i].updatedAt));
                QCOMPARE(model->index(0, 0, group).data(Qt::CheckStateRole).toInt(),
                         int(i ? Qt::Unchecked : Qt::Checked));
            }
            QCOMPARE(cancels, 1);
        }
    }

    void onlineHttpUsesOnePreviewAndReturnsHomeOnlyAfterTheAppend() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.nodes = {{7, "First", "HTTP", false}};
            state.selected = 7;
            state.connection = ActiveConnectionDetailsView{"First", "Profile", {}};
            state.connectionGeneration = 5;
            state.catalogRevision = 4;
            state.runtimeRevision = 3;
            int previews = 0, commits = 0, discards = 0;
            CatalogActions actions;
            actions.preview = [&](ManualNodeInput input) {
                QVERIFY(!input.edit && !input.vless &&
                        input.passwordProtocol == PasswordViewProtocol::Http);
                QCOMPARE(input.host, "other.invalid");
                ++previews;
                state.busy = true;
                state.error.clear();
                view.presentCatalog(state);
            };
            actions.confirm = [&] {
                ++commits;
                state.busy = true;
                state.previewName.reset();
                view.presentCatalog(state);
            };
            actions.discard = [&] {
                ++discards;
                state.previewName.reset();
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            QTRY_VERIFY(window->isActiveWindow());
            auto* add = window->findChild<QToolButton*>("titleAdd");
            QVERIFY(add && !add->isEnabled());
            state.canAppendHttpOnline = true;
            view.presentCatalog(state);
            QVERIFY(add->isEnabled());
            QTest::keyClick(window, Qt::Key_N, Qt::AltModifier);
            auto* type = window->findChild<QComboBox*>("nodeType");
            auto* save = button(window, english ? "Save" : "保存");
            auto* feedback = window->findChild<QLabel*>("catalogFeedback");
            QVERIFY(type && save && feedback && save->isEnabled());
            QCOMPARE(type->count(), 1);
            QVERIFY(!type->isEnabled() && type->currentText() == "HTTP");
            auto* host = window->findChild<QLineEdit*>("httpServer");
            host->setText("other.invalid");
            window->findChild<QLineEdit*>("httpPort")->setText("80");
            for (int attempt = 1; attempt <= 3; ++attempt) {
                QCOMPARE(host->text(), "other.invalid");
                save->click();
                save->click();
                QCOMPARE(previews, attempt);
                state.busy = false;
                state.previewName = "Second";
                view.presentCatalog(state);
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog && dialog->objectName() == "httpPreview");
                if (attempt == 1) {
                    QTest::keyClick(dialog, Qt::Key_Escape);
                    QCOMPARE(discards, 1);
                    continue;
                }
                dialog->accept();
                QCOMPARE(commits, attempt - 1);
                QVERIFY(!save->isEnabled() && feedback->isVisible());
                QCOMPARE(feedback->text(), english ? "Adding node" : "正在添加节点");
                state.busy = false;
                if (attempt == 2) {
                    state.error =
                        english ? "Could not add the node. Try again." : "添加节点失败，请重试";
                    view.presentCatalog(state);
                    QCOMPARE(feedback->text(), QString::fromStdString(state.error));
                    QVERIFY(save->isEnabled());
                } else {
                    ++state.catalogRevision;
                    state.nodes.push_back({9, "Second", "HTTP", false});
                    view.presentCatalog(state);
                }
            }
            QVERIFY(button(window, "First"));
            // 加页前的旧列表在事件循环恢复后才析构。只核对当前正文中重新挂载的列表。
            auto* stack = window->findChild<QStackedWidget*>();
            QVERIFY(stack && stack->currentWidget());
            auto* tree = stack->currentWidget()->findChild<QTreeView*>("nodeList");
            QVERIFY(tree && tree->isVisible());
            const auto group = tree->model()->index(0, 0);
            QCOMPARE(tree->model()->rowCount(group), 2);
            QCOMPARE(tree->model()->index(0, 0, group).data(Qt::CheckStateRole).toInt(),
                     int(Qt::Checked));
            QCOMPARE(commits, 2);
            QCOMPARE(discards, 1);
        }
    }

    void selectionRecoveryMovesOnlyTheConfirmedCheckAndWaitsForASecondGesture() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            CatalogView state;
            state.nodes = {{7, "First", "HTTP", false},
                           {9, "Second", "HTTP", false},
                           {11, "Third", "HTTP", false}};
            state.selected = 7;
            state.connectionGeneration = 5;
            state.connection = ActiveConnectionDetailsView{"First", "Profile", {}};
            state.canSelectOnline = true;
            int writes = 0;
            CatalogActions actions;
            actions.select = [&](auto id) {
                QCOMPARE(id, 11u);
                ++writes;
            };
            ViewState view([] {});
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            QTRY_VERIFY(window->isActiveWindow());
            auto* tree = window->findChild<QTreeView*>("nodeList");
            auto* feedback = window->findChild<QLabel*>("catalogFeedback");
            QVERIFY(tree && feedback);
            auto row = [&](int i) {
                return tree->model()->index(i, 0, tree->model()->index(0, 0));
            };
            auto choose = [&] {
                tree->setCurrentIndex(row(2));
                QTest::keyClick(tree, Qt::Key_Return);
            };
            choose();
            QCOMPARE(writes, 1);
            state.busy = true;
            state.selected = 9;
            state.connection->active = "Second";
            ++state.runtimeRevision;
            view.presentCatalog(state);
            QVERIFY(!row(2).flags().testFlag(Qt::ItemIsEnabled));
            state.busy = false;
            state.error = english ? "Nodes changed. Select again." : "节点已变化，请重新选择";
            view.presentCatalog(state);
            QCOMPARE(row(1).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            QVERIFY(row(2).flags().testFlag(Qt::ItemIsEnabled));
            QVERIFY(feedback->isVisible() &&
                    feedback->text() == QString::fromStdString(state.error));
            QCOMPARE(writes, 1);
            choose();
            QCOMPARE(writes, 2);
            state.busy = true;
            state.connection.reset();
            state.connectionGeneration = 0;
            state.canSelectOnline = false;
            state.error = english ? "Checking node switch." : "正在核查切换结果";
            view.presentCatalog(state);
            QVERIFY(button(window, english ? "Checking" : "正在核查"));
            QVERIFY(!row(2).flags().testFlag(Qt::ItemIsEnabled));
            QCOMPARE(row(1).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            state.error.clear();
            state.busy = false;
            state.connectionGeneration = 5;
            state.connection = ActiveConnectionDetailsView{"Third", "Profile", {}};
            state.canSelectOnline = true;
            state.selected = 11;
            ++state.runtimeRevision;
            view.presentCatalog(state);
            QCOMPARE(row(2).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            QVERIFY(!feedback->isVisible() && button(window, "Third"));
            QCOMPARE(writes, 2);
        }
    }

    void switchingAndReturningUseTheSameActionAndRevokeMissingPreviousNodes() {
        using namespace nuclearboat;
        const auto restore = qScopeGuard([] { ui::setEnglish(false); });
        for (bool english : {false, true}) {
            ui::setEnglish(english);
            CatalogView state;
            state.nodes = {{7, "First", "HTTP", false}, {9, "Exit", "HTTP", false}};
            state.selected = 7;
            state.connectionGeneration = 3;
            state.catalogRevision = 4;
            state.runtimeRevision = 5;
            state.connection = ActiveConnectionDetailsView{"First", "Profile", {}};
            std::vector<std::uint64_t> requests;
            std::optional<std::uint64_t> previous;
            CatalogActions actions;
            actions.select = [&](auto id) { requests.push_back(id); };
            actions.requestConnectionDetails = [&](auto show) {
                auto detail = *state.connection;
                detail.previousNodeId = previous;
                detail.duration = "00:01:20";
                show(detail);
            };
            ViewState view([] {});
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            QTRY_VERIFY(window->isActiveWindow());
            auto* tree = window->findChild<QTreeView*>("nodeList");
            QVERIFY(tree);
            auto row = [&](int index) {
                return tree->model()->index(index, 0, tree->model()->index(0, 0));
            };
            QVERIFY(!row(1).flags().testFlag(Qt::ItemIsEnabled));
            state.canSelectOnline = true;
            view.presentCatalog(state);
            QVERIFY(row(1).flags().testFlag(Qt::ItemIsEnabled));
            tree->setCurrentIndex(row(1));
            QTest::keyClick(tree, Qt::Key_Return);
            QCOMPARE(requests, std::vector<std::uint64_t>{9});
            state.busy = true;
            view.presentCatalog(state);
            QVERIFY(!row(1).flags().testFlag(Qt::ItemIsEnabled));
            QCOMPARE(row(0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            state.busy = false;
            state.selected = 9;
            state.connection->active = "Exit";
            ++state.runtimeRevision;
            view.presentCatalog(state);
            auto* target = button(window, "Exit");
            QVERIFY(target && target->isEnabled());
            target->click();
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            QVERIFY(!dialog->findChild<QToolButton*>("confirmAction")->isVisible());
            dialog->reject();
            previous = 7;
            target->click();
            dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto* back = dialog->findChild<QToolButton*>("confirmAction");
            QVERIFY(back && back->isEnabled());
            QCOMPARE(back->text(), english ? "Use previous node" : "切回上一节点");
            const auto original = state.nodes;
            state.nodes.erase(state.nodes.begin());
            ++state.catalogRevision;
            view.presentCatalog(state);
            QVERIFY(dialog->isVisible() && !back->isEnabled());
            dialog->accept();
            QCOMPARE(requests.size(), 1u);
            dialog->reject();
            state.nodes = original;
            ++state.catalogRevision;
            view.presentCatalog(state);
            target->click();
            dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            dialog->accept();
            QCOMPARE(requests, (std::vector<std::uint64_t>{9, 7}));
            QCOMPARE(row(1).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            target->click();
            dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            ++state.connectionGeneration;
            view.presentCatalog(state);
            QVERIFY(!QApplication::activeModalWidget());
            QCOMPARE(requests.size(), 2u);
        }
    }

    void closeKeepsRetryButNeverReopensActionsFromLateCatalogs() {
        int shutdowns = 0, retries = 0, writes = 0;
        ViewState view([&] { ++shutdowns; });
        view.setCloseRetry([&] { ++retries; });
        CatalogView state;
        state.available = state.canToggleConnection = true;
        state.nodes = {{7, "Office", "HTTP", false}};
        state.selected = 7;
        CatalogActions actions;
        actions.toggleConnection = [&] { ++writes; };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        auto* window = view.window();
        view.show();
        QTRY_VERIFY(window->isActiveWindow());
        QAbstractButton* power = nullptr;
        for (auto* item : window->findChildren<QAbstractButton*>())
            if (item->accessibleName() == "连接")
                power = item;
        QVERIFY(power && power->isEnabled());
        QVERIFY(!window->close());
        view.setCloseFailure(true);
        state.catalogRevision = 6;
        state.demoListResult = DemoListCounts{1};
        view.presentCatalog(state);
        QVERIFY(!power->isEnabled() && !QApplication::activeModalWidget());
        auto* retry = window->findChild<QToolButton*>("retryProxyRelease");
        QVERIFY(retry && retry->isVisible() && retry->isEnabled());
        power->click();
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(writes, 0);
        retry->click();
        QCOMPARE(shutdowns, 1);
        QCOMPARE(retries, 1);
        QVERIFY(window->isVisible());
        view.allowClose();
        QVERIFY(!window->isVisible());
    }

    void subscriptionRenameUsesTheCapturedIdentityAndNeverPrewritesTheHeader() {
        CatalogView state{};
        state.available = true;
        state.catalogRevision = 7;
        state.runtimeRevision = 3;
        state.groups = {{5, "Pacific", 42, "11:55"}, {1, "本地"}};
        state.nodes = {{51, "Office", "HTTP", false, 5, "8 ms"}, {17, "Local", "HTTP", false, 1}};
        state.selected = 51;
        int writes{};
        CatalogActions actions;
        actions.renameSubscription = [&](auto id, std::string name, auto catalog, auto runtime) {
            QCOMPARE(id, 42u);
            QCOMPARE(name, std::string("Studio"));
            QCOMPARE(catalog, 8u);
            QCOMPARE(runtime, 4u);
            ++writes;
        };
        ViewState view([] {});
        view.setDisconnectedConfirmed(true);
        view.bindCatalog(actions);
        view.presentCatalog(state);
        view.show();
        auto* tree = view.window()->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        const auto heading = model->index(0, 0);
        const auto detail = model->index(0, 2);
        QVERIFY(!model->index(1, 2).flags().testFlag(Qt::ItemIsEnabled));
        auto open = [&] {
            tree->setCurrentIndex(detail);
            QTest::keyClick(tree, Qt::Key_Return);
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (dialog)
                dialog->findChild<QLineEdit*>("subscriptionName")->setText(" Studio ");
            return QPointer<QDialog>(dialog);
        };
        auto old = open();
        QVERIFY(old);
        ++state.runtimeRevision;
        view.presentCatalog(state);
        if (old)
            old->accept();
        QVERIFY(!QApplication::activeModalWidget());
        old = open();
        QVERIFY(old);
        ++state.catalogRevision;
        view.presentCatalog(state);
        if (old)
            old->accept();
        QVERIFY(!QApplication::activeModalWidget());
        old = open();
        QVERIFY(old);
        view.bindCatalog({});
        if (old)
            old->accept();
        QVERIFY(!detail.flags().testFlag(Qt::ItemIsEnabled) && !writes);
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(false);
        QVERIFY(!detail.flags().testFlag(Qt::ItemIsEnabled));
        view.setDisconnectedConfirmed(true);
        auto current = open();
        QVERIFY(current && current->objectName() == "renameSubscription");
        current->accept();
        if (current)
            current->accept();
        QCOMPARE(writes, 1);
        QCOMPARE(heading.data().toString(), "Pacific");
        state.busy = true;
        view.presentCatalog(state);
        QVERIFY(!detail.flags().testFlag(Qt::ItemIsEnabled));
        state.busy = false;
        state.error = "保存失败";
        view.presentCatalog(state);
        QCOMPARE(heading.data().toString(), "Pacific");
        state.error.clear();
        ++state.catalogRevision;
        state.groups.front().name = "Studio";
        view.presentCatalog(state);
        QCOMPARE(heading.data().toString(), "Studio");
        QCOMPARE(heading.data(Qt::UserRole).toULongLong(), 5ULL);
        QCOMPARE(heading.data(Qt::UserRole + 1).toString(), "11:55");
        QCOMPARE(model->index(0, 0, heading).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        QCOMPARE(model->index(0, 1, heading).data().toString(), "8 ms");
    }

    void subscriptionSaveRequiresANewGroupAndPreservesTheSelectionOnAppend() {
        CatalogView state{};
        state.available = true;
        state.catalogRevision = 4;
        state.runtimeRevision = 1;
        int saves{}, discards{};
        ViewState view([] {});
        CatalogActions actions;
        actions.select = [](auto) { QFAIL("Subscription must not issue a selection"); };
        actions.toggleConnection = [] { QFAIL("Subscription must not start a connection"); };
        actions.confirm = [] { QFAIL("Manual token confirmation"); };
        actions.prepareSubscription = [&](SubscriptionDraft input, auto ready) {
            state.error.clear();
            view.presentCatalog(state);
            ready(SubscriptionPreviewView{input.name, 1});
        };
        actions.resolveSubscription = [&](bool accepted) {
            if (!accepted) {
                ++discards;
                return;
            }
            ++saves;
            state.busy = true;
            view.presentCatalog(state);
        };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto* stack = window->findChild<QStackedWidget*>();
        auto modal = [] { return qobject_cast<QDialog*>(QApplication::activeModalWidget()); };
        auto* list = qobject_cast<QTreeView*>(stack->currentWidget());
        QVERIFY(list);
        list->setCurrentIndex(list->model()->index(0, 0));
        QTest::keyClick(list, Qt::Key_Return);
        auto save = [&](bool quick, QString name) {
            auto* fields = quick ? static_cast<QWidget*>(modal()) : stack->currentWidget();
            QVERIFY(fields);
            fields->findChild<QLineEdit*>("subscriptionAddress")->setText("https://example.invalid/feed");
            fields->findChild<QLineEdit*>("subscriptionRemark")->setText(name);
            if (!quick) {
                fields->findChild<QLineEdit*>("subscriptionFilter")->setText("Asia");
                fields->findChild<QLineEdit*>("subscriptionLimit")->setText("1");
                fields->findChild<QLineEdit*>("subscriptionUserAgent")->setText("Client");
            }
            auto* preview = fields->findChild<QToolButton*>(quick ? "confirmAction"
                                                                 : "previewSubscription");
            QVERIFY(preview && preview->isEnabled());
            preview->click();
            auto* summary = modal();
            QVERIFY(summary && summary->objectName() == "subscriptionPreview");
            const int before = saves;
            summary->accept();
            summary->accept();
            summary->reject();
            QCOMPARE(saves, before + 1);
            QVERIFY(state.busy && modal() == summary && !discards);
        };
        auto failed = [&] {
            state.busy = false;
            state.error = "保存失败";
            view.presentCatalog(state);
        };
        auto committed = [&](std::uint64_t id, const char* name) {
            ++state.catalogRevision;
            state.groups.push_back({id, name, id + 8, "2026-12-26 12:34"});
            state.nodes.push_back({id + 10, "Asia", "HTTP", false, id});
            if (!state.selected)
                state.selected = id + 10;
            view.presentCatalog(state);
            QVERIFY(modal() && modal()->objectName() == "subscriptionPreview");
            state.busy = false;
            view.presentCatalog(state);
            QVERIFY(!modal());
        };
        save(true, "Pacific");
        failed();
        QVERIFY(modal() && modal()->objectName() == "quickSubscription");
        QCOMPARE(modal()->findChild<QLineEdit*>("subscriptionRemark")->text(), "Pacific");
        QVERIFY(modal()->findChild<QLineEdit*>("subscriptionAddress")->text().isEmpty());
        QVERIFY(modal()->findChild<QLabel*>("fieldError")->isVisible());
        save(true, "Pacific");
        committed(2, "Pacific");
        auto tree = [&] { return stack->currentWidget()->findChild<QTreeView*>("nodeList"); };
        QVERIFY(tree());
        auto group = tree()->model()->index(0, 0);
        QCOMPARE(group.data().toString(), "Pacific");
        QCOMPARE(group.data(Qt::UserRole + 1).toString(), "2026-12-26 12:34");
        QVERIFY(!group.siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled));
        auto* refresh = stack->currentWidget()->findChild<QToolButton*>("refreshAll");
        QVERIFY(refresh && !refresh->isVisible());
        tree()->setCurrentIndex(group);
        QTest::keyClick(tree(), Qt::Key_Return);
        QTRY_VERIFY(!tree()->isExpanded(group));
        button(window, "添加节点")->click();
        auto* originalEditor = stack->currentWidget();
        save(false, "Atlantic");
        failed();
        QVERIFY(!modal() && originalEditor == stack->currentWidget());
        auto input = [originalEditor](const char* id) {
            return originalEditor->findChild<QLineEdit*>(id)->text();
        };
        QCOMPARE(input("subscriptionRemark"), "Atlantic");
        QCOMPARE(input("subscriptionFilter"), "Asia");
        QCOMPARE(input("subscriptionLimit"), "1");
        QVERIFY(input("subscriptionAddress").isEmpty() && input("subscriptionUserAgent").isEmpty());
        save(false, "Atlantic");
        // 另一项变更也能推进版本，不能据此离开添加页。
        ++state.catalogRevision;
        state.busy = false;
        view.presentCatalog(state);
        QVERIFY(!modal() && originalEditor == stack->currentWidget());
        save(false, "Atlantic");
        committed(3, "Atlantic");
        QVERIFY(tree());
        auto* model = tree()->model();
        QCOMPARE(model->rowCount(), 2);
        QVERIFY(!tree()->isExpanded(model->index(0, 0)));
        auto first = model->index(0, 0, model->index(0, 0));
        auto second = model->index(0, 0, model->index(1, 0));
        QCOMPARE(first.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        QCOMPARE(second.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        QCOMPARE(second.data(Qt::UserRole + 1).toString(), "HTTP");
        QCOMPARE(saves, 5);
        QCOMPARE(discards, 0);
    }

    void bothSubscriptionEntriesRejectCancelledAndStalePreviews() {
        using Reply = std::function<void(std::optional<SubscriptionPreviewView>)>;
        std::vector<Reply> replies;
        int discarded{};
        const SubscriptionPreviewView result{"Pacific", 2};
        {
            CatalogView state{};
            state.available = true;
            state.catalogRevision = 4;
            state.runtimeRevision = 7;
            ViewState view([] {});
            CatalogActions actions;
            actions.preview = [](auto) { QFAIL("Unexpected manual node preview"); };
            actions.confirm = [] { QFAIL("Unexpected manual node commit"); };
            actions.discard = [] { QFAIL("Unexpected manual node cancellation"); };
            actions.prepareSubscription = [&](SubscriptionDraft input, Reply ready) {
                QCOMPARE(input.name, std::string("Pacific"));
                QVERIFY(input.url == "https://example.invalid/list");
                if (!input.filter.empty()) {
                    QCOMPARE(input.filter, std::string("Work"));
                    QVERIFY(input.userAgent == "Client");
                    QCOMPARE(input.limit, 2u);
                } else {
                    QCOMPARE(input.limit, 500u);
                    QVERIFY(input.userAgent.empty());
                }
                replies.push_back(std::move(ready));
                state.busy = true;
                view.presentCatalog(state);
            };
            actions.resolveSubscription = [&](bool accept) {
                QVERIFY(!accept);
                ++discarded;
                state.busy = false;
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* stack = window->findChild<QStackedWidget*>();
            QVERIFY(stack);
            auto modal = [] { return qobject_cast<QDialog*>(QApplication::activeModalWidget()); };
            auto openQuick = [&] {
                auto* list = qobject_cast<QTreeView*>(stack->currentWidget());
                QVERIFY(list);
                list->setCurrentIndex(list->model()->index(0, 0));
                QTest::keyClick(list, Qt::Key_Return);
                QVERIFY(modal() && modal()->objectName() == "quickSubscription");
            };
            auto submit = [&](QWidget* form, bool quick) {
                QVERIFY(form);
                auto field = [&](const char* id) { return form->findChild<QLineEdit*>(id); };
                field("subscriptionAddress")->setText("https://example.invalid/list");
                field("subscriptionRemark")->setText("Pacific");
                if (!quick) {
                    field("subscriptionUserAgent")->setText("Client");
                    field("subscriptionFilter")->setText("Work");
                    field("subscriptionLimit")->setText("2");
                }
                auto* preview = form->findChild<QToolButton*>(quick ? "confirmAction"
                                                                   : "previewSubscription");
                QVERIFY(preview && preview->isEnabled());
                const auto before = replies.size();
                preview->click();
                preview->click();
                QCOMPARE(replies.size(), before + 1);
                QVERIFY(modal() && field("subscriptionAddress")->text().isEmpty());
            };
            auto idle = [&] {
                state.busy = false;
                view.presentCatalog(state);
            };
            openQuick();
            submit(modal(), true);
            modal()->reject();
            QCOMPARE(discarded, 1);
            openQuick();
            submit(modal(), true);
            replies[0](result);
            QCOMPARE(modal()->objectName(), "quickSubscription");
            idle();
            replies[1]({});
            QVERIFY(modal()->findChild<QLabel*>("fieldError")->isVisible());
            submit(modal(), true);
            replies[1](result);
            QCOMPARE(modal()->objectName(), "quickSubscription");
            idle();
            replies[2](result);
            QCOMPARE(modal()->objectName(), "subscriptionPreview");
            QVERIFY(modal()->findChild<QToolButton*>("confirmAction")->isEnabled());
            modal()->reject();
            QCOMPARE(discarded, 2);
            button(window, "添加节点")->click();
            auto* form = stack->currentWidget();
            submit(form, false);
            QCOMPARE(modal()->objectName(), "subscriptionReading");
            ++state.runtimeRevision;
            view.presentCatalog(state);
            replies[3](result);
            QVERIFY(!modal());
            QCOMPARE(discarded, 3);
            submit(form, false);
            view.bindCatalog(actions);
            replies[4](result);
            QVERIFY(!modal());
            QCOMPARE(discarded, 4);
            actions.resolveSubscription = [&](bool accepted) {
                QVERIFY(!accepted);
                ++discarded;
            };
            view.bindCatalog(actions);
            submit(form, false);
        }
        QCOMPARE(discarded, 5);
        replies.back()(result);
        QVERIFY(!QApplication::activeModalWidget());
    }

    void profileUrlCancellationAndRetryRejectOldReplies() {
        using Reply = std::function<void(std::optional<ProfilePreviewView>)>;
        std::vector<Reply> replies;
        int saves{}, cancellations{};
        const ProfilePreviewView result{"work.conf", 3, 92};
        {
            ViewState view([] {});
            CatalogView state{};
            state.available = true;
            state.catalogRevision = 3;
            state.runtimeRevision = 2;
            state.profiles = {{1, "default.conf", 0, 12, true, true}};
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            button(window, "配置")->click();
            CatalogActions actions;
            actions.prepareProfile = [](auto, auto, auto) { QFAIL("Unexpected manual editor"); };
            actions.prepareProfileFile = [](auto) { QFAIL("Unexpected file selection"); };
            actions.prepareProfileUrl = [&](std::string name, std::string url, Reply complete) {
                QCOMPARE(name, std::string("work"));
                QVERIFY(url == "https://feed.example.invalid/test.conf");
                replies.push_back(std::move(complete));
                state.busy = true;
                view.presentCatalog(state);
            };
            actions.resolveProfile = [&](bool accepted) {
                accepted ? ++saves : ++cancellations;
                state.busy = false;
                view.presentCatalog(state);
            };
            view.bindCatalog(actions);
            auto current = [] { return qobject_cast<QDialog*>(QApplication::activeModalWidget()); };
            auto open = [&] {
                auto* stack = window->findChild<QStackedWidget*>();
                auto* list = qobject_cast<QTreeView*>(stack->currentWidget());
                QVERIFY(list);
                list->setCurrentIndex(list->model()->index(1, 0));
                QTest::keyClick(list, Qt::Key_Return);
                QVERIFY(current() && current()->objectName() == "profileUrlEditor");
                current()->findChild<QLineEdit*>("profileName")->setText("work");
            };
            auto read = [&] {
                auto* address = current()->findChild<QLineEdit*>("profileUrl");
                QVERIFY(address && address->text().isEmpty());
                address->setText("https://feed.example.invalid/test.conf");
                const auto before = replies.size();
                current()->accept();
                QVERIFY(current() && current()->isVisible() && address->text().isEmpty());
                current()->accept();
                QCOMPARE(replies.size(), before + 1);
            };
            auto idle = [&] {
                state.busy = false;
                view.presentCatalog(state);
            };
            open();
            read();
            QTest::keyClick(current(), Qt::Key_Escape);
            QCOMPARE(cancellations, 1);
            open();
            read();
            replies[0](result);
            QCOMPARE(current()->objectName(), "profileUrlEditor");
            idle();
            replies[1]({});
            QVERIFY(current()->findChild<QLabel*>("fieldError")->isVisible());
            read();
            replies[1](result);
            QCOMPARE(current()->objectName(), "profileUrlEditor");
            idle();
            replies[2](result);
            QCOMPARE(current()->objectName(), "profilePreview");
            QPointer<QDialog> old = current();
            ++state.runtimeRevision;
            view.presentCatalog(state);
            if (old)
                old->accept();
            QCOMPARE(cancellations, 2);
            QCOMPARE(saves, 0);
            open();
            read();
            idle();
            replies[3](result);
            current()->accept();
            QCOMPARE(saves, 1);
            open();
            read();
            view.bindCatalog(actions);
            replies[4](result);
            QVERIFY(!current());
            QCOMPARE(cancellations, 3);
            // 析构期间不向已经释放的视图发布忙碌变更。
            actions.resolveProfile = [&](bool accepted) {
                QVERIFY(!accepted);
                ++cancellations;
            };
            view.bindCatalog(actions);
            open();
            read();
        }
        QCOMPARE(cancellations, 4);
        replies.back()(result);
        QVERIFY(!QApplication::activeModalWidget());
        QCOMPARE(saves, 1);
    }

    void profileFileSelectionCannotOutliveThePageOrReplaceANewerAttempt() {
        using Reply = std::function<void(std::optional<ProfilePreviewView>, bool)>;
        Reply late;
        int picks{}, cancels{}, commits{};
        const ProfilePreviewView result{"file.conf", 2, 49};
        {
            ViewState view([] {});
            CatalogView state{};
            state.available = true;
            state.catalogRevision = 12;
            state.runtimeRevision = 2;
            state.profiles = {{1, "default.conf", 0, 12, true, true}};
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* config = button(window, "配置");
            auto* home = button(window, "首页");
            auto* add = window->findChild<QToolButton*>("titleAdd");
            QVERIFY(config && home && add);
            config->click();
            CatalogActions actions;
            actions.prepareProfileFile = [&](Reply reply) {
                ++picks;
                late = std::move(reply);
                QVERIFY(!add->isEnabled());
                add->click();
                QVERIFY(!QApplication::activePopupWidget());
            };
            actions.resolveProfile = [&](bool accepted) { accepted ? ++commits : ++cancels; };
            actions.prepareProfile = [](auto, auto, auto) { QFAIL("Unexpected editor"); };
            view.bindCatalog(actions);
            auto pick = [&] {
                const int before = picks;
                QVERIFY(add->isEnabled());
                add->click();
                auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                QVERIFY(menu);
                auto* local = menu->findChild<QAction*>("importProfileFile");
                QVERIFY(local);
                local->trigger();
                QCOMPARE(picks, before + 1);
            };
            pick();
            QVERIFY(late);
            late({}, true);
            QVERIFY(add->isEnabled() && !QApplication::activeModalWidget());
            pick();
            late({}, false);
            auto* error = QApplication::activeModalWidget();
            QVERIFY(error && error->objectName() == "profileFileError");
            QTest::keyClick(error, Qt::Key_Escape);
            QCOMPARE(commits + cancels, 0);
            pick();
            auto old = late;
            home->click();
            QCOMPARE(cancels, 1);
            config->click();
            pick();
            old(result, false);
            QVERIFY(!QApplication::activeModalWidget());
            state.busy = true;
            view.presentCatalog(state);
            state.busy = false;
            view.presentCatalog(state);
            late(result, false);
            QPointer<QDialog> preview = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(preview && preview->objectName() == "profilePreview");
            late({}, false);
            QCOMPARE(QApplication::activeModalWidget(), preview.data());
            ++state.catalogRevision;
            view.presentCatalog(state);
            if (preview)
                preview->accept();
            QCOMPARE(cancels, 2);
            QCOMPARE(commits, 0);
            pick();
            view.bindCatalog(actions);
            late(result, false);
            QVERIFY(!QApplication::activeModalWidget());
            QCOMPARE(cancels, 3);
            pick();
            late(result, false);
            preview = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(preview);
            preview->accept();
            if (preview)
                preview->accept();
            QCOMPARE(commits, 1);
            pick();
        }
        QCOMPARE(cancels, 4);
        late(result, false);
        QVERIFY(!QApplication::activeModalWidget());
        QCOMPARE(commits, 1);
    }

    void profileValidationRetainsTheEditorAndCommitsOnlyTheCurrentPreview() {
        using Reply = std::function<void(std::optional<ProfilePreviewView>)>;
        std::vector<Reply> replies;
        int commits{}, cancels{};
        ViewState view([] {});
        CatalogView state{};
        state.available = true;
        state.catalogRevision = 2;
        state.runtimeRevision = 3;
        state.profiles = {{1, "default.conf", 0, 11, true, true}};
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto* config = button(window, "配置");
        auto* add = window->findChild<QToolButton*>("titleAdd");
        QVERIFY(config && add);
        config->click();
        QVERIFY(!add->isEnabled());
        CatalogActions actions;
        actions.prepareProfile = [&](std::string name, std::string rules, Reply reply) {
            QCOMPARE(name, std::string("work"));
            QCOMPARE(rules, std::string("MATCH,PROXY"));
            replies.push_back(std::move(reply));
            state.busy = true;
            view.presentCatalog(state);
        };
        actions.resolveProfile = [&](bool confirm) {
            if (confirm)
                ++commits;
            else
                ++cancels;
            state.busy = false;
            view.presentCatalog(state);
        };
        view.bindCatalog(actions);
        auto open = [&] {
            QVERIFY(add->isEnabled());
            QTest::mouseClick(add, Qt::LeftButton);
            auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(modal && modal->objectName() == "profileEditor");
            modal->findChild<QLineEdit*>("profileName")->setText("work");
            modal->accept();
            QVERIFY(modal->isVisible());
            modal->accept();
        };
        const ProfilePreviewView result{"work.conf", 1, 11};
        open();
        QCOMPARE(replies.size(), 1u);
        state.busy = false;
        view.presentCatalog(state);
        replies[0]({});
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(dialog && dialog->findChild<QLabel*>("profileError")->isVisible());
        dialog->accept();
        QCOMPARE(replies.size(), 2u);
        replies[0](result);
        QCOMPARE(dialog->objectName(), "profileEditor");
        QTest::keyClick(dialog, Qt::Key_Escape);
        QCOMPARE(cancels, 1);
        replies[1](result);
        QVERIFY(!QApplication::activeModalWidget());
        for (int pass = 0; pass < 4; ++pass) {
            open();
            state.busy = false;
            view.presentCatalog(state);
            replies.back()(result);
            QPointer<QDialog> preview = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(preview && preview->objectName() == "profilePreview");
            view.presentCatalog(state);
            QVERIFY(preview->isVisible());
            if (pass == 0) {
                ++state.runtimeRevision;
                view.presentCatalog(state);
            } else if (pass == 1) {
                view.bindCatalog(actions);
            } else if (pass == 2) {
                QTest::keyClick(preview, Qt::Key_Escape);
            } else {
                preview->accept();
            }
            if (preview)
                preview->accept();
            QVERIFY(!QApplication::activeModalWidget());
            QCOMPARE(commits, pass == 3 ? 1 : 0);
        }
        QCOMPARE(cancels, 4);
        auto list = [&] {
            return qobject_cast<QTreeView*>(window->findChild<QStackedWidget*>()->currentWidget());
        };
        QVERIFY(list());
        QCOMPARE(list()->model()->rowCount(), 4);
        ++state.catalogRevision;
        state.profiles.push_back({2, "work.conf", 1735689600, 11, false, false});
        view.presentCatalog(state);
        QCOMPARE(list()->model()->index(4, 0).data().toString(), "work.conf");
        QVERIFY(list()->model()->index(3, 0).data(Qt::AccessibleTextRole).toString().contains("已启用"));
        state.profiles.resize(65, state.profiles.back());
        view.presentCatalog(state);
        QVERIFY(!add->isEnabled());
    }

    void abandonedProfileQueryCannotReopenTheWindow() {
        int cancels{};
        std::function<void(std::optional<ProfilePreviewView>)> late;
        CatalogActions actions;
        actions.prepareProfile = [&](auto, auto, auto reply) { late = std::move(reply); };
        actions.resolveProfile = [&](bool confirm) {
            QVERIFY(!confirm);
            ++cancels;
        };
        {
            ViewState view([] {});
            CatalogView state{};
            state.available = true;
            state.profiles = {{1, "default.conf", 0, 11, true, true}};
            view.setDisconnectedConfirmed(true);
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            button(view.window(), "配置")->click();
            auto* add = view.window()->findChild<QToolButton*>("titleAdd");
            QVERIFY(add && add->isEnabled());
            add->click();
            auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(modal);
            modal->accept();
            QVERIFY(late);
        }
        QCOMPARE(cancels, 1);
        late(ProfilePreviewView{"late.conf", 1, 11});
        QVERIFY(!QApplication::activeModalWidget());
    }

    void exportRequiresTheSameRealCatalogAndOneConfirmedResult() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.catalogRevision = 5;
        state.runtimeRevision = 8;
        state.groups = {{1, "Local"}};
        state.demoListResult = DemoListCounts{2};
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto* stack = window->findChild<QStackedWidget*>();
        auto* data = button(window, "数据");
        auto* home = button(window, "首页");
        QVERIFY(stack && data && home);
        data->click();
        auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
        auto enabled = [&] {
            return list() && list()->model()->index(6, 0).flags().testFlag(Qt::ItemIsEnabled);
        };
        auto activate = [&] {
            QVERIFY(enabled());
            auto* current = list();
            current->setCurrentIndex(current->model()->index(6, 0));
            QTest::keyClick(current, Qt::Key_Return);
        };
        int picks = 0;
        CatalogActions actions;
        actions.exportNodeList = [&] {
            ++picks;
            activate(); // 目标选择器重入时，旧行不得再申请一次确认。
            QVERIFY(!QApplication::activeModalWidget());
        };
        actions.clear = [](auto) { QFAIL("Export cleared the catalog"); };
        view.bindCatalog(actions);
        QVERIFY(!enabled());
        state.demoListResult.reset();
        for (std::uint64_t id = 1; id <= 501; ++id)
            state.nodes.push_back({id, "private name", "HTTP", false, 1});
        view.presentCatalog(state);
        QVERIFY(!enabled());
        state.nodes.resize(500);
        view.presentCatalog(state);
        QVERIFY(enabled());
        state.nodes.resize(1);
        view.presentCatalog(state);
        activate();
        auto* modal = QApplication::activeModalWidget();
        QVERIFY(modal && modal->objectName() == "exportNodeList");
        QTest::keyClick(modal, Qt::Key_Escape);
        QCOMPARE(picks, 0);
        for (int change = 0; change < 5; ++change) {
            activate();
            QPointer<QDialog> stale = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(stale);
            if (change == 0)
                ++state.catalogRevision;
            if (change == 1)
                ++state.runtimeRevision;
            if (change == 2)
                ++state.nodes.front().id;
            if (change == 3)
                state.groups.front().name = "Renamed";
            if (change == 4)
                view.bindCatalog(actions);
            view.presentCatalog(state);
            QVERIFY(!QApplication::activeModalWidget());
            if (stale)
                stale->accept();
            QCOMPARE(picks, 0);
        }
        auto confirm = [&] {
            activate();
            QPointer<QDialog> dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            state.nodes.front().latency = "15 ms";
            view.presentCatalog(state);
            QCOMPARE(QApplication::activeModalWidget(), dialog.data());
            dialog->accept();
            if (dialog)
                dialog->accept();
        };
        confirm();
        QCOMPARE(picks, 1);
        state.busy = true;
        view.presentCatalog(state);
        QVERIFY(!enabled() && !QApplication::activeModalWidget());
        state.busy = false;
        state.exportedList = ExportedListView{1, 80};
        view.presentCatalog(state);
        auto* result = QApplication::activeModalWidget();
        QVERIFY(result && result->objectName() == "exportNodeListResult");
        QTest::keyClick(result, Qt::Key_Escape);
        view.presentCatalog(state);
        QVERIFY(!QApplication::activeModalWidget());
        state.exportedList.reset();
        confirm();
        state.error = "Export failed";
        view.presentCatalog(state);
        QVERIFY(!QApplication::activeModalWidget());
        state.error.clear();
        view.presentCatalog(state);
        confirm();
        home->click();
        state.exportedList = ExportedListView{1, 80};
        view.presentCatalog(state);
        data->click();
        QVERIFY(!QApplication::activeModalWidget());
        view.bindCatalog({});
        QVERIFY(!enabled());
        QCOMPARE(picks, 3);
    }

    void sampleReceptionSharesOnlyPolicyAndConfirmationWithFileImport() {
        std::vector<DemoListPolicy> policies;
        std::vector<bool> decisions;
        std::function<void(std::optional<DemoListCounts>)> reply;
        int cancelled = 0;
        CatalogActions actions;
        actions.receiveDemoList = [&](auto policy, auto done) {
            policies.push_back(policy);
            reply = std::move(done);
        };
        actions.resolveDemoList = [&](bool confirm) { decisions.push_back(confirm); };
        actions.cancelDemoList = [&] { ++cancelled; };
        actions.confirm = [] { QFAIL("Sample used the real catalog"); };
        actions.select = [](auto) { QFAIL("Sample selected a node"); };
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto* data = button(window, "数据");
        auto* home = button(window, "首页");
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(data && home && stack);
        auto list = [&] { return qobject_cast<QTreeView*>(stack->currentWidget()); };
        auto activate = [&](int row) {
            auto* current = list();
            QVERIFY(current);
            const auto item = current->model()->index(row, 0);
            QVERIFY(item.flags().testFlag(Qt::ItemIsEnabled));
            current->setCurrentIndex(item);
            QTest::keyClick(current, Qt::Key_Return);
        };
        QVERIFY(list() && !(list()->model()->index(3, 0).flags() & Qt::ItemIsEnabled));
        data->click();
        QVERIFY(list() && !(list()->model()->index(5, 0).flags() & Qt::ItemIsEnabled));
        activate(9);
        QVERIFY(policies.size() == 1 && policies.back() == DemoListPolicy::Skip);
        auto stale = reply;
        home->click();
        QCOMPARE(cancelled, 1);
        data->click();
        actions.prepareDemoList = [](auto, auto) { QFAIL("Sample opened a file"); };
        view.bindCatalog(actions);
        activate(4);
        activate(9);
        activate(5);
        QVERIFY(policies.size() == 2 && policies.back() == DemoListPolicy::Rename);
        stale(DemoListCounts{2});
        QVERIFY(!QApplication::activeModalWidget());
        reply(DemoListCounts{2});
        auto* preview = QApplication::activeModalWidget();
        QVERIFY(preview && preview->objectName() == "demoListPreview");
        QTest::keyClick(preview, Qt::Key_Escape);
        QVERIFY(decisions.size() == 1 && !decisions.back());
        for (const auto counts : {DemoListCounts{2}, DemoListCounts{2, 0, 0, 2}}) {
            activate(9);
            QVERIFY(policies.back() == DemoListPolicy::Rename);
            reply(counts);
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog && dialog->objectName() == "demoListPreview");
            dialog->accept();
            QVERIFY(decisions.back() && !QApplication::activeModalWidget());
            state.demoListResult = counts;
            view.presentCatalog(state);
            auto* result = QApplication::activeModalWidget();
            QVERIFY(result && result->objectName() == "demoListResult");
            const auto values = result->findChildren<QLabel*>("detailValue");
            QVERIFY(values.size() == 4 && values.last()->text() == QString::number(counts.renamed));
            QTest::keyClick(result, Qt::Key_Escape);
        }
        QCOMPARE(decisions.size(), 3u);
        QCOMPARE(policies.size(), 4u);
        actions.receiveDemoList = {};
        view.bindCatalog(actions);
        QVERIFY(list() && !(list()->model()->index(9, 0).flags() & Qt::ItemIsEnabled));
        QVERIFY(list()->model()->index(5, 0).flags() & Qt::ItemIsEnabled);
    }

    void demoImportPolicyInvalidatesCandidatesAndEachCommitOwnsItsReceipt() {
        using Policy = DemoListPolicy;
        const DemoListCounts counts{4, 0, 1, 2};
        std::vector<Policy> selected;
        std::vector<bool> decisions;
        std::function<void(std::optional<DemoListCounts>)> reply;
        int cancellations = 0;
        CatalogActions actions;
        actions.previewDemoList = [](auto) { QFAIL("Read-only path used with a commit action"); };
        actions.prepareDemoList = [&](auto policy, auto done) {
            selected.push_back(policy);
            reply = std::move(done);
        };
        actions.resolveDemoList = [&](bool yes) { decisions.push_back(yes); };
        actions.cancelDemoList = [&] { ++cancellations; };
        actions.confirm = [] { QFAIL("Demo import used manual commit"); };
        actions.discard = [] { QFAIL("Demo import used manual discard"); };
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.demoListResult = counts;
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        QVERIFY(!QApplication::activeModalWidget());
        state.demoListResult.reset();
        auto* window = view.window();
        auto* data = button(window, "数据");
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(data && stack);
        data->click();
        auto activate = [&](int row) {
            auto* list = qobject_cast<QTreeView*>(stack->currentWidget());
            QVERIFY(list);
            const auto item = list->model()->index(row, 0);
            QVERIFY(item.flags().testFlag(Qt::ItemIsEnabled));
            list->setCurrentIndex(item);
            QTest::keyClick(list, Qt::Key_Return);
        };
        activate(5);
        QVERIFY(selected.size() == 1 && selected.back() == Policy::Skip);
        auto expired = reply;
        activate(3);
        QCOMPARE(cancellations, 1);
        activate(5);
        QVERIFY(selected.back() == Policy::Overwrite);
        expired(counts);
        QVERIFY(!QApplication::activeModalWidget());
        reply(std::nullopt);
        QVERIFY(!QApplication::activeModalWidget());
        activate(4);
        activate(5);
        QVERIFY(selected.back() == Policy::Rename);
        reply(DemoListCounts{-1});
        auto* error = QApplication::activeModalWidget();
        QVERIFY(error && error->objectName() == "demoListError");
        QTest::keyClick(error, Qt::Key_Escape);
        QVERIFY(decisions.empty());
        activate(5);
        reply(counts);
        auto* cancel = QApplication::activeModalWidget();
        QVERIFY(cancel && cancel->objectName() == "demoListPreview");
        QTest::keyClick(cancel, Qt::Key_Escape);
        QVERIFY(decisions.size() == 1 && !decisions.back());
        activate(4);
        activate(5);
        QVERIFY(selected.back() == Policy::Skip);
        reply(counts);
        auto* invalidated = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(invalidated);
        ++state.catalogRevision;
        view.presentCatalog(state);
        invalidated->accept();
        QVERIFY(!QApplication::activeModalWidget());
        QCOMPARE(cancellations, 2);
        QCOMPARE(decisions.size(), 1u);

        for (int attempt = 1; attempt <= 2; ++attempt) {
            activate(5);
            reply(counts);
            reply(counts);
            auto* preview = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(preview);
            preview->accept();
            preview->accept();
            QCOMPARE(int(decisions.size()), 1 + attempt);
            QVERIFY(decisions.back() && !QApplication::activeModalWidget());
            state.busy = true;
            view.presentCatalog(state);
            QVERIFY(!QApplication::activeModalWidget());
            state.busy = false;
            state.demoListResult = counts;
            view.presentCatalog(state);
            auto* receipt = QApplication::activeModalWidget();
            QVERIFY(receipt && receipt->objectName() == "demoListResult");
            QTest::keyClick(receipt, Qt::Key_Escape);
            view.presentCatalog(state);
            QVERIFY(!QApplication::activeModalWidget());
            state.demoListResult.reset();
        }
    }

    void demoPreviewBelongsToOneSelectionOnTheOriginalPage() {
        std::vector<std::function<void(int)>> replies;
        int cancelled = 0;
        int closes = 0;
        CatalogActions actions;
        actions.previewDemoList = [&](auto reply) { replies.push_back(std::move(reply)); };
        actions.cancelDemoList = [&] {
            ++cancelled;
            replies.back()(7); // 取消期间同步返回，窗口应已撤销本次资格。
        };
        actions.confirm = [] { QFAIL("Demo list must not authorize a catalog commit"); };
        {
            ViewState view([&] { ++closes; });
            CatalogView state;
            state.available = true;
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* stack = window->findChild<QStackedWidget*>();
            QVERIFY(stack);
            auto* initial = qobject_cast<QTreeView*>(stack->currentWidget());
            QVERIFY(initial && !(initial->model()->index(3, 0).flags() & Qt::ItemIsEnabled));
            view.bindCatalog(actions);
            auto activate = [&](int row) {
                auto* list = qobject_cast<QTreeView*>(stack->currentWidget());
                QVERIFY(list);
                const auto item = list->model()->index(row, 0);
                QVERIFY(item.flags().testFlag(Qt::ItemIsEnabled));
                list->setCurrentIndex(item);
                QTest::keyClick(list, Qt::Key_Return);
            };
            activate(3);
            activate(3);
            QCOMPARE(replies.size(), 1u);
            replies.back()(0);
            QVERIFY(!QApplication::activeModalWidget());
            activate(3);
            QCOMPARE(replies.size(), 2u);
            auto* add = button(window, "添加节点");
            QVERIFY(add);
            add->click();
            QCOMPARE(cancelled, 1);
            auto* pick = button(window, "从文件导入");
            auto* type = stack->currentWidget()->findChild<QComboBox*>("nodeType");
            QVERIFY(pick && type);
            pick->click();
            QCOMPARE(replies.size(), 3u);
            replies[1](4);
            QVERIFY(!QApplication::activeModalWidget());
            type->setCurrentText("HTTP");
            QCOMPARE(cancelled, 2);
            QVERIFY(!pick->isVisible());
            type->setCurrentIndex(0);
            pick->click();
            QCOMPARE(replies.size(), 4u);
            auto* data = button(window, "数据");
            QVERIFY(data);
            data->click();
            QCOMPARE(cancelled, 3);
            activate(5);
            QCOMPARE(replies.size(), 5u);
            replies.back()(3);
            auto* preview = QApplication::activeModalWidget();
            QVERIFY(preview && preview->objectName() == "demoListPreview");
            QTest::keyClick(preview, Qt::Key_Escape);
            replies.back()(-1);
            QVERIFY(!QApplication::activeModalWidget());
            activate(5);
            view.bindCatalog({});
            QCOMPARE(cancelled, 4);
            view.bindCatalog(actions);
            activate(5);
            window->close();
            QCOMPARE(closes, 1);
            QCOMPARE(cancelled, 5);
            QVERIFY(!QApplication::activeModalWidget());
        }
        for (const auto& late : replies)
            late(-1);
        QVERIFY(!QApplication::activeModalWidget());
    }

    void sampleEntryNeverSubmitsOrSurvivesTheEditor() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        CatalogActions actions;
        actions.preview = [](ManualNodeInput) { QFAIL("local sample forwarded"); };
        actions.confirm = [] { QFAIL("sample committed"); };
        actions.discard = [] { QFAIL("sample created a token"); };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(stack);
        auto* entries = qobject_cast<QTreeView*>(stack->currentWidget());
        QVERIFY(entries);
        auto sample = entries->model()->index(2, 0);
        QVERIFY(sample.flags().testFlag(Qt::ItemIsEnabled));
        entries->setCurrentIndex(sample);
        QTest::keyClick(entries, Qt::Key_Return);
        auto* input = stack->currentWidget()->findChild<QLineEdit*>("subscriptionAddress");
        auto* save = button(window, "保存");
        auto* back = button(window, "返回");
        QVERIFY(input && input->text() == "https://scan.example.invalid/sample" && back && save &&
                !save->isEnabled());
        save->click();
        back->click();
        auto* add = button(window, "添加节点");
        QVERIFY(add);
        add->click();
        auto* fresh = stack->currentWidget()->findChild<QLineEdit*>("subscriptionAddress");
        QVERIFY(fresh && fresh->text().isEmpty());
    }

    void passwordEditingRequiresMatchingProtocolAndKeepsTheExistingNodeBinding_data() {
        QTest::addColumn<PasswordViewProtocol>("protocol");
        QTest::newRow("SOCKS5") << PasswordViewProtocol::Socks5;
        QTest::newRow("Shadowsocks") << PasswordViewProtocol::ShadowsocksAes128Gcm;
        QTest::newRow("Trojan") << PasswordViewProtocol::TrojanTls;
    }

    void passwordEditingRequiresMatchingProtocolAndKeepsTheExistingNodeBinding() {
        QFETCH(PasswordViewProtocol, protocol);
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.catalogRevision = 5;
        state.selected = 8;
        state.nodes = {{8, "A", "HTTP", false, 1}, {17, "B", QTest::currentDataTag(), false, 1}};
        CatalogActions actions;
        NodeEditorView fields{"office.invalid", 1080, true};
        fields.passwordTcpFastOpen = true;
        actions.requestDetails = [&](auto id, ShowNodeDetails show) {
            show({id, {}, {}, {}, fields});
        };
        std::optional<ManualNodeInput> submitted;
        actions.preview = [&](ManualNodeInput input) { submitted = std::move(input); };
        actions.confirm = [] { QFAIL("unexpected confirmation"); };
        actions.discard = [] {};
        actions.select = [](auto) { QFAIL("unexpected selection"); };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        // 未知协议禁止回退 HTTP，列表与详情不一致时只展示公开事实。
        tree->setCurrentIndex(tree->model()->index(0, 2, tree->model()->index(0, 0)));
        fields.passwordProtocol = static_cast<PasswordViewProtocol>(255);
        QTest::keyClick(tree, Qt::Key_Return);
        QVERIFY(QApplication::activeModalWidget() && !button(window, "保存"));
        QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
        fields.passwordProtocol = protocol == PasswordViewProtocol::TrojanTls
                                      ? PasswordViewProtocol::ShadowsocksAes128Gcm
                                      : PasswordViewProtocol::Http;
        tree->setCurrentIndex(tree->model()->index(1, 2, tree->model()->index(0, 0)));
        QTest::keyClick(tree, Qt::Key_Return);
        QVERIFY(QApplication::activeModalWidget() && !button(window, "保存"));
        QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
        fields.passwordProtocol = protocol;
        fields.vless.emplace();
        QTest::keyClick(tree, Qt::Key_Return);
        QVERIFY(QApplication::activeModalWidget() && !button(window, "保存"));
        QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
        fields.vless.reset();
        fields.certificateName = "service.invalid";
        if (protocol != PasswordViewProtocol::TrojanTls) {
            QTest::keyClick(tree, Qt::Key_Return);
            QVERIFY(QApplication::activeModalWidget() && !button(window, "保存"));
            QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
            fields.certificateName.clear();
        }
        QTest::keyClick(tree, Qt::Key_Return);
        auto* save = button(window, "保存");
        QVERIFY(save && save->isEnabled());
        auto* request = window->findChild<QAbstractButton*>("passwordFastOpen");
        QVERIFY(request && request->isVisible() && request->isChecked());
        if (protocol == PasswordViewProtocol::TrojanTls) {
            auto* name = window->findChild<QLineEdit*>("trojanCertificateName");
            QVERIFY(name && name->isVisible() && name->text() == "service.invalid");
        }
        window->findChild<QLineEdit*>("httpRemark")->setText("Office");
        save->click();
        QVERIFY(submitted && submitted->edit && submitted->edit->id == 17 &&
                submitted->edit->revision == 5 && submitted->remark == "Office" &&
                submitted->passwordProtocol == protocol &&
                submitted->passwordTcpFastOpen &&
                submitted->certificateName == fields.certificateName &&
                submitted->username.empty() && submitted->password.empty() && !submitted->vless);
    }

    void vlessCertificateNameRequiresLocalTlsAndNeverChangesTheAddress() {
        for (bool subscribed : {false, true}) {
            ViewState view([] {});
            CatalogView state;
            state.available = true;
            state.catalogRevision = 5;
            state.selected = 8;
            state.groups = {{1, "Local"}, {5, "Pacific", 42, "11:55"}};
            const auto group = subscribed ? 5u : 1u;
            state.nodes = {{8, "Office", "VLESS / TLS", false, group}};
            NodeEditorView editor{"192.0.2.8", 443, true};
            editor.vless.emplace();
            editor.certificateName = "service.invalid";
            CatalogActions actions;
            actions.requestDetails = [&](auto id, ShowNodeDetails show) {
                show({id, {}, {}, {}, editor});
            };
            std::optional<ManualNodeInput> submitted;
            actions.preview = [&](ManualNodeInput input) { submitted = std::move(input); };
            actions.confirm = [] { QFAIL("unexpected confirmation"); };
            actions.discard = [] {};
            actions.select = [](auto) { QFAIL("unexpected selection"); };
            view.bindCatalog(actions);
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            auto* tree = window->findChild<QTreeView*>("nodeList");
            QVERIFY(tree);
            const auto* model = tree->model();
            QModelIndex details;
            for (int row = 0; row < model->rowCount(); ++row) {
                const auto parent = model->index(row, 0);
                if (model->rowCount(parent))
                    details = model->index(0, 2, parent);
            }
            QVERIFY(details.isValid());
            tree->setCurrentIndex(details);
            editor.vless->tls = subscribed;
            QTest::keyClick(tree, Qt::Key_Return);
            QVERIFY(QApplication::activeModalWidget() && !button(window, "保存") && !submitted);
            QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
            if (subscribed)
                continue;
            editor.vless->tls = true;
            editor.passwordTcpFastOpen = true;
            QTest::keyClick(tree, Qt::Key_Return);
            QVERIFY(QApplication::activeModalWidget() && !button(window, "保存") && !submitted);
            QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
            editor.passwordTcpFastOpen = false;
            editor.vless->tcpFastOpen = true;
            QTest::keyClick(tree, Qt::Key_Return);
            auto* name = window->findChild<QLineEdit*>("vlessCertificateName");
            auto* save = button(window, "保存");
            QVERIFY(name && name->text() == "service.invalid" && save && save->isEnabled());
            name->setText("changed.invalid");
            save->click();
            QVERIFY(!submitted);
            window->findChild<QLineEdit*>("vlessUuid")->setText("e3ad4f94-d093-4f09-a89f-4a6ac2526ede");
            save->click();
            QVERIFY(submitted && submitted->edit && submitted->edit->id == 8 &&
                    submitted->edit->revision == 5 && submitted->vless && submitted->vless->tls &&
                    submitted->vless->tcpFastOpen && !submitted->passwordTcpFastOpen &&
                    submitted->host == "192.0.2.8" && submitted->certificateName == "changed.invalid");
        }
    }

    void changingHttpFastOpenAndFavoriteTogetherNeedsTheFullEdit() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.catalogRevision = 7;
        state.selected = 11;
        state.nodes = {{11, "Office", "HTTP", false, 1}};
        CatalogActions actions;
        actions.requestDetails = [](auto id, ShowNodeDetails show) {
            show({id, {}, {}, false, NodeEditorView{"office.invalid", 80, false}});
        };
        std::optional<ManualNodeInput> submitted;
        actions.preview = [&](ManualNodeInput value) { submitted = std::move(value); };
        actions.confirm = [] { QFAIL("unexpected confirmation"); };
        actions.discard = [] {};
        actions.favorite = [](auto, auto) { QFAIL("must include the transport change"); };
        actions.select = [](auto) { QFAIL("unexpected selection"); };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        tree->setCurrentIndex(tree->model()->index(0, 2, tree->model()->index(0, 0)));
        QTest::keyClick(tree, Qt::Key_Return);
        auto* request = window->findChild<QAbstractButton*>("passwordFastOpen");
        auto* favorite = window->findChild<QAbstractButton*>("nodeFavorite");
        auto* save = button(window, "保存");
        QVERIFY(request && favorite && save && !request->isChecked() && !favorite->isChecked());
        request->click();
        favorite->click();
        save->click();
        QVERIFY(submitted && submitted->edit && submitted->edit->favorite &&
                submitted->edit->id == 11 && submitted->edit->revision == 7 &&
                submitted->passwordTcpFastOpen && submitted->passwordProtocol == PasswordViewProtocol::Http &&
                !submitted->vless && submitted->password.empty());
    }

    void probeMethodSharesOneConfirmationButKeepsTheTwoOriginsSeparate() {
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        ViewState view([] {});
        CatalogActions actions{};
        int writes = 0;
        actions.changeProbeMethod = [&](ProbeChoice method) {
            QCOMPARE(method, ProbeChoice::Icmp);
            ++writes;
        };
        actions.cancelMeasurement = [] { QFAIL("A method change cannot cancel the active batch"); };
        actions.testAll = [] { QFAIL("A method change cannot start another batch"); };
        view.bindCatalog(actions);
        CatalogView state;
        state.available = true;
        state.selected = 7;
        state.nodes = {{7, "Tokyo", "HTTP", false, 1}};
        state.preferences = PreferenceView{1, LanguageChoice::English};
        state.preferences->probeMethod = ProbeChoice::Tcp;
        state.canChangePreferences = true;
        state.measurementPending = state.canCancelMeasurement = true;
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto list = [&](const char* name) -> QTreeView* {
            for (auto* tree : window->findChildren<QTreeView*>(name))
                if (tree->isVisible())
                    return tree;
            return nullptr;
        };
        auto choose = [&](const char* name, int row) {
            auto* tree = list(name);
            QVERIFY(tree);
            tree->setCurrentIndex(tree->model()->index(row, 0));
            QTest::keyClick(tree, Qt::Key_Return);
        };
        auto* method = button(window, "Test method");
        QVERIFY(method && method->isEnabled() && button(window, "Cancel test"));
        QCOMPARE(method->accessibleDescription(), "TCP");
        method->click();
        choose("probeMethodActions", 2);
        QCOMPARE(writes, 1);
        state.canChangePreferences = false;
        view.presentCatalog(state);
        auto* busy = list("probeMethodActions");
        QVERIFY(busy);
        QCOMPARE(busy->currentIndex().row(), 0);
        QVERIFY(!busy->model()->index(2, 0).flags().testFlag(Qt::ItemIsEnabled));
        state.canChangePreferences = true;
        state.preferenceSaveUnconfirmed = true;
        view.presentCatalog(state);
        auto* feedback = window->findChild<QLabel*>("catalogFeedback");
        QVERIFY(feedback && feedback->isVisible() && feedback->text().contains("test method"));
        QVERIFY(list("probeMethodActions"));
        QCOMPARE(list("probeMethodActions")->currentIndex().row(), 0);
        QVERIFY(button(window, "Back"));
        button(window, "Back")->click();
        method = button(window, "Test method");
        QVERIFY(method && !feedback->isVisible());
        QCOMPARE(window->focusWidget(), method);
        QCOMPARE(method->accessibleDescription(), "TCP");
        QVERIFY(button(window, "Settings"));
        button(window, "Settings")->click();
        choose("settingsActions", 1);
        QVERIFY(!feedback->isVisible());
        choose("probeMethodActions", 2);
        QCOMPARE(writes, 2);
        state.preferenceSaveUnconfirmed = false;
        ++state.preferences->revision;
        state.preferences->probeMethod = ProbeChoice::Icmp;
        view.presentCatalog(state);
        QVERIFY(list("probeMethodActions"));
        QCOMPARE(list("probeMethodActions")->currentIndex().row(), 2);
        QVERIFY(button(window, "Back"));
        button(window, "Back")->click();
        auto* settings = list("settingsActions");
        QVERIFY(settings);
        QCOMPARE(settings->currentIndex().row(), 1);
        QCOMPARE(settings->currentIndex().data(Qt::AccessibleDescriptionRole).toString(), "ICMP");
        QVERIFY(button(window, "Home"));
        button(window, "Home")->click();
        method = button(window, "Test method");
        QVERIFY(method && button(window, "Cancel test"));
        QCOMPARE(method->accessibleDescription(), "ICMP");
        QCOMPARE(writes, 2);
    }

    void logRetentionSurvivesCatalogRefreshAndDoesNotLeakFailuresToSettings() {
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        ViewState view([] {});
        CatalogActions actions{};
        int requests = 0;
        actions.changeLogRetention = [&](RetentionChoice choice) {
            QCOMPARE(choice, RetentionChoice::Days30);
            ++requests;
        };
        actions.changeLanguage = [](LanguageChoice) { QFAIL("Retention cannot change language"); };
        view.bindCatalog(actions);
        CatalogView state;
        state.preferences = PreferenceView{1, LanguageChoice::English};
        state.preferences->logRetention = RetentionChoice::Days7;
        state.canChangePreferences = true;
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto list = [&](const char* name) -> QTreeView* {
            for (auto* tree : window->findChildren<QTreeView*>(name))
                if (tree->isVisible())
                    return tree;
            return nullptr;
        };
        auto activate = [&](const char* name, int row) {
            auto* tree = list(name);
            QVERIFY(tree);
            tree->setCurrentIndex(tree->model()->index(row, 0));
            QTest::keyClick(tree, Qt::Key_Return);
        };
        QVERIFY(button(window, "Data"));
        button(window, "Data")->click();
        activate("dataActions", 0);
        activate("logRetentionActions", 3);
        QCOMPARE(requests, 1);
        state.busy = true;
        state.canChangePreferences = false;
        ++state.catalogRevision;
        view.presentCatalog(state);
        auto* busy = list("logRetentionActions");
        QVERIFY(busy);
        QCOMPARE(busy->currentIndex().row(), 2);
        QVERIFY(!busy->model()->index(3, 0).flags().testFlag(Qt::ItemIsEnabled));
        QTest::keyClick(busy, Qt::Key_Space);
        QCOMPARE(requests, 1);
        state.busy = false;
        state.canChangePreferences = true;
        state.preferenceSaveUnconfirmed = true;
        view.presentCatalog(state);
        auto* feedback = window->findChild<QLabel*>("catalogFeedback");
        QVERIFY(feedback && feedback->isVisible() && feedback->text().contains("auto-delete"));
        QVERIFY(list("logRetentionActions"));
        QCOMPARE(list("logRetentionActions")->currentIndex().row(), 2);
        activate("logRetentionActions", 3);
        QCOMPARE(requests, 2);
        state.preferenceSaveUnconfirmed = false;
        state.canChangePreferences = false;
        state.busy = true;
        view.presentCatalog(state);
        QVERIFY(button(window, "Settings"));
        button(window, "Settings")->click();
        activate("settingsActions", 0);
        state.canChangePreferences = true;
        state.busy = false;
        state.preferenceSaveUnconfirmed = true;
        view.presentCatalog(state);
        QVERIFY(list("languageActions"));
        QVERIFY(!feedback->isVisible());
        button(window, "Data")->click();
        activate("dataActions", 0);
        QVERIFY(feedback->isVisible());
        QCOMPARE(list("logRetentionActions")->currentIndex().row(), 2);
        activate("logRetentionActions", 3);
        QCOMPARE(requests, 3);
        state.preferenceSaveUnconfirmed = false;
        ++state.preferences->revision;
        state.preferences->logRetention = RetentionChoice::Days30;
        view.presentCatalog(state);
        QVERIFY(!feedback->isVisible());
        QVERIFY(list("logRetentionActions"));
        QCOMPARE(list("logRetentionActions")->currentIndex().row(), 3);
        QVERIFY(button(window, "Back"));
        button(window, "Back")->click();
        auto* data = list("dataActions");
        QVERIFY(data);
        QCOMPARE(data->currentIndex().row(), 0);
        QCOMPARE(data->currentIndex().data(Qt::AccessibleDescriptionRole).toString(), "30 days");
    }

    void preferenceSwitchRetainsTheConfirmedValueAndRestoresTheRowForRetry() {
        ViewState view([] {});
        int writes = 0;
        CatalogActions actions{};
        actions.changePreferenceSwitch = [&](PreferenceSwitch target, bool next) {
            QCOMPARE(target, PreferenceSwitch::GentlePolicy);
            QVERIFY(!next);
            ++writes;
        };
        view.bindCatalog(actions);
        CatalogView state;
        state.preferences = PreferenceView{5, LanguageChoice::SimplifiedChinese};
        state.canChangePreferences = true;
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto list = [&]() -> QTreeView* {
            for (auto* tree : window->findChildren<QTreeView*>("settingsActions"))
                if (tree->isVisible())
                    return tree;
            return nullptr;
        };
        QVERIFY(button(window, "设置"));
        button(window, "设置")->click();
        auto* first = list();
        QVERIFY(first);
        first->setCurrentIndex(first->model()->index(6, 0));
        QTest::keyClick(first, Qt::Key_Space);
        QCOMPARE(writes, 1);
        state.busy = true;
        state.canChangePreferences = false;
        view.presentCatalog(state);
        auto* busy = list();
        QVERIFY(busy);
        QCOMPARE(busy->currentIndex().row(), 6);
        for (int row = 5; row < 8; ++row)
            QVERIFY(!busy->model()->index(row, 0).flags().testFlag(Qt::ItemIsEnabled));
        QTest::keyClick(busy, Qt::Key_Space);
        QCOMPARE(writes, 1);
        state.busy = false;
        state.canChangePreferences = true;
        state.preferenceSaveUnconfirmed = true;
        view.presentCatalog(state);
        auto* feedback = window->findChild<QLabel*>("catalogFeedback");
        QVERIFY(feedback && feedback->isVisible() && feedback->text().contains("未确认"));
        auto* retry = list();
        QVERIFY(retry);
        QCOMPARE(retry->currentIndex().row(), 6);
        QCOMPARE(retry->currentIndex().data(Qt::AccessibleDescriptionRole).toString(), "开启");
        QTest::keyClick(retry, Qt::Key_Return);
        QCOMPARE(writes, 2);
        state.preferenceSaveUnconfirmed = false;
        ++state.preferences->revision;
        state.preferences->gentlePolicy = false;
        view.presentCatalog(state);
        QVERIFY(!feedback->isVisible());
        QVERIFY(list());
        QCOMPARE(list()->currentIndex().row(), 6);
        QCOMPARE(list()->currentIndex().data(Qt::AccessibleDescriptionRole).toString(), "关闭");
    }

    void failedLanguageChangeKeepsConfirmedLabels() {
        ViewState view([] {});
        CatalogActions actions{};
        int requests = 0;
        actions.changeLanguage = [&](LanguageChoice language) {
            QCOMPARE(language, LanguageChoice::English);
            ++requests;
        };
        view.bindCatalog(actions);
        CatalogView state;
        state.available = true;
        state.preferences = PreferenceView{5, LanguageChoice::SimplifiedChinese};
        state.canChangePreferences = true;
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        QVERIFY(button(window, "设置"));
        button(window, "设置")->click();
        auto activate = [&](const char* name, int row) {
            auto* tree = window->findChild<QTreeView*>(name);
            QVERIFY(tree);
            tree->setCurrentIndex(tree->model()->index(row, 0));
            QTest::keyClick(tree, Qt::Key_Return);
        };
        activate("settingsActions", 0);
        activate("languageActions", 2);
        QCOMPARE(requests, 1);
        state.busy = true;
        state.canChangePreferences = false;
        view.presentCatalog(state);
        QVERIFY(button(window, "返回") && !button(window, "Back"));
        state.busy = false;
        state.canChangePreferences = true;
        state.preferenceSaveUnconfirmed = true;
        view.presentCatalog(state);
        QVERIFY(button(window, "返回"));
        QCOMPARE(window->findChild<QLabel*>("catalogFeedback")->text(),
                 QString("语言设置未确认，请重试"));
        QCOMPARE(requests, 1);
    }

    void updateFrequencyFailureIsScopedToItsOriginalSetting() {
        const auto reset = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        ViewState view([] {});
        int writes = 0;
        CatalogActions actions{};
        actions.changeUpdateFrequency = [&](UpdateTarget target, UpdateFrequency frequency) {
            QCOMPARE(target, UpdateTarget::Subscriptions);
            QCOMPARE(frequency, UpdateFrequency::Weekly);
            ++writes;
        };
        view.bindCatalog(actions);
        CatalogView state;
        state.preferences = PreferenceView{5, LanguageChoice::English, UpdateFrequency::Manual,
                                           UpdateFrequency::Hours6, UpdateFrequency::Daily};
        state.canChangePreferences = true;
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto list = [&](const char* name) -> QTreeView* {
            for (auto* tree : window->findChildren<QTreeView*>(name))
                if (tree->isVisible())
                    return tree;
            return nullptr;
        };
        auto activate = [&](const char* name, int row) {
            auto* tree = list(name);
            QVERIFY(tree);
            tree->setCurrentIndex(tree->model()->index(row, 0));
            QTest::keyClick(tree, Qt::Key_Return);
        };
        QVERIFY(button(window, "Settings"));
        button(window, "Settings")->click();
        activate("settingsActions", 3);
        activate("updateFrequencyActions", 3);
        QCOMPARE(writes, 1);
        state.canChangePreferences = false;
        state.busy = true;
        view.presentCatalog(state);
        auto* busy = list("updateFrequencyActions");
        QVERIFY(busy);
        QCOMPARE(busy->model()->index(1, 0).data(Qt::AccessibleDescriptionRole).toString(),
                 "Selected");
        QVERIFY(!busy->model()->index(3, 0).flags().testFlag(Qt::ItemIsEnabled));
        state.busy = false;
        state.canChangePreferences = true;
        state.preferenceSaveUnconfirmed = true;
        view.presentCatalog(state);
        auto* feedback = window->findChild<QLabel*>("catalogFeedback");
        QVERIFY(feedback && feedback->isVisible() && feedback->text().contains("update frequency"));
        QVERIFY(list("updateFrequencyActions"));
        QCOMPARE(list("updateFrequencyActions")->currentIndex().row(), 1);
        QVERIFY(button(window, "Back"));
        button(window, "Back")->click();
        auto* settings = list("settingsActions");
        QVERIFY(settings);
        QCOMPARE(settings->currentIndex().row(), 3);
        QCOMPARE(settings->currentIndex().data(Qt::AccessibleDescriptionRole).toString(),
                 "Every 6 hours");
        activate("settingsActions", 4);
        view.presentCatalog(state);
        QVERIFY(!feedback->isVisible());
        QVERIFY(list("updateFrequencyActions"));
        QCOMPARE(list("updateFrequencyActions")->currentIndex().row(), 2);
        QCOMPARE(writes, 1);
    }

    void listEditingNeverChangesTheConnectionTarget() {
        CatalogView state;
        state.canRefreshSubscription = true;
        state.available = state.routingAvailable = true;
        state.routing.choices = {{"配置", true, true}, {"代理"}, {"直连"}, {"场景"}};
        state.routing.showLayout = true;
        state.routing.fallback = false;
        state.selected = 1;
        state.groups = {{7, "Pacific Network", 4, "2026-12-25 09:10:00"}};
        state.nodes = {
            {1, "日本 东京专线 01", "VLESS / XTLS-RPRX-VISION / UDP", false, 7, "29 ms", "JP"},
            {2, "香港 BGP 中转 01", "SHADOWSOCKS / HTTP", false, 7, "15 ms", "HK"},
            {3, "香港 BGP 中转 02", "VLESS / UDP", false, 7, "26 ms", "HK"},
            {4, "日本 大阪专线 02", "VLESS / XTLS-RPRX-VISION / UDP", false, 7, "37 ms", "JP"},
            {5, "新加坡 BGP 中转 01", "VLESS / UDP", false, 7, "61 ms", "SG"},
            {6, "新加坡 BGP 中转 02", "VLESS / UDP", false, 7, "56 ms", "SG"},
            {7, "美国 洛杉矶专线 01", "HTTP", false, 7, "145 ms", "US"},
            {8, "德国 法兰克福 01", "VLESS / UDP", false, 7, "168 ms", "DE"},
            {9, "英国 伦敦专线 01", "VLESS / UDP", false, 7, "203 ms", "UK"},
            {10, "法国 巴黎专线 01", "VLESS / UDP", false, 7, "218 ms", "FR"}};
        ViewState view([] {});
        int writes = 0;
        CatalogActions actions{};
        actions.select = [&](auto) { ++writes; };
        actions.refreshAll = [&] { ++writes; };
        actions.refreshSubscription = [&](auto) { ++writes; };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        window->activateWindow();
        QTRY_VERIFY(window->isActiveWindow() && window->focusWidget());
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        const auto group = model->index(0, 0);
        const auto first = model->index(0, 0, group);
        const auto second = model->index(1, 0, group);
        const auto click = [&](const QModelIndex& index) {
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                              tree->visualRect(index).center());
        };
        const auto directory = QApplication::platformName() == "windows"
                                   ? QStringLiteral("native-layout/")
                                   : QStringLiteral("offscreen-layout/%1-")
                                         .arg(qRound(window->devicePixelRatioF() * 100));
        auto capture = [&](const QString& file) {
            return nuclearboat::tests::recordScreenshot(
                directory + file + ".png",
                window->grab().toImage().convertToFormat(QImage::Format_ARGB32));
        };
        auto* edit = menuAction(window, "编辑节点列表");
        QVERIFY(edit && edit->isEnabled());
        edit->trigger();
        QVERIFY(button(window, "完成") && button(window, "退出编辑"));
        QVERIFY(!button(window, "添加节点"));
        QVERIFY(button(window, "删除") && !button(window, "删除")->isEnabled());
        QVERIFY(!button(window, "复制")->isEnabled());
        QVERIFY(!button(window, "全局路由")->isEnabled());
        QVERIFY(!first.data(Qt::CheckStateRole).toInt());
        QVERIFY(capture("editing"));
        click(second);
        click(model->index(3, 0, group));
        QVERIFY(second.data(Qt::CheckStateRole).toInt() == Qt::Checked);
        QVERIFY(group.data(Qt::CheckStateRole).toInt() == Qt::PartiallyChecked);
        QVERIFY(capture("marked"));
        click(group);
        QCOMPARE(group.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        button(window, "折叠")->click();
        QVERIFY(!tree->isExpanded(group));
        button(window, "展开")->click();
        QVERIFY(tree->isExpanded(group));
        QCOMPARE(first.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        button(window, "完成")->click();
        QVERIFY(!button(window, "退出编辑") && button(window, "添加节点"));
        QCOMPARE(first.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        QCOMPARE(second.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        edit->trigger();
        QCOMPARE(group.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        button(window, "退出编辑")->click();
        QVERIFY(!button(window, "完成"));
        edit->trigger();
        QTest::keyClick(tree, Qt::Key_Escape);
        QTRY_VERIFY(!button(window, "完成"));
        edit->trigger();
        click(second);
        ++state.catalogRevision;
        view.presentCatalog(state);
        QVERIFY(!button(window, "完成"));
        QCOMPARE(writes, 0);
        // 完成编辑后第一次单击只提交一次。目标未确认前橙点仍在首行。
        click(second);
        QCOMPARE(writes, 1);
        QCOMPARE(first.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        state.selected = 2;
        ++state.catalogRevision;
        view.presentCatalog(state);
        QCOMPARE(first.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        QCOMPARE(second.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        QVERIFY(button(window, "香港 BGP 中转 01"));
        click(second);
        QCOMPARE(writes, 1);
        const auto image = tree->viewport()->grab().toImage();
        const auto orange = [&](const QModelIndex& cell) {
            const auto y = tree->visualRect(cell).top() + 19;
            return image.pixelColor(qRound(5.8 * image.devicePixelRatio()),
                                    qRound(y * image.devicePixelRatio()));
        };
        QCOMPARE(orange(second), QColor("#f4a332"));
        QVERIFY(orange(first) != orange(second));
        QVERIFY(capture("selected"));
    }

    void routingShowsOnlyGrantedModesAndReturnsFocus() {
        ViewState view([] {});
        CatalogView state;
        state.available = state.routingAvailable = true;
        state.nodes = {{1, "东京 01", "HTTP"}};
        state.selected = 1;
        state.routing.choices = {
            {"配置", true, false}, {"代理", false, true}, {"直连", false, false}};
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        window->activateWindow();
        QTRY_VERIFY(window->isActiveWindow());
        auto* route = button(window, "全局路由");
        QVERIFY(route && route->isEnabled());
        route->click();
        auto list = [&]() -> QTreeView* {
            for (auto* tree : window->findChildren<QTreeView*>("routingActions"))
                if (tree->isVisible())
                    return tree;
            return nullptr;
        };
        QTRY_VERIFY(list() && list()->model()->rowCount() == 3);
        QCOMPARE(list()->model()->index(0, 0).data(Qt::AccessibleDescriptionRole).toString(),
                 "已选择");
        state.routing.choices[0].effective = true;
        state.routing.choices[1].effective = false;
        state.routing.fallback = false;
        state.routing.showLayout = true;
        state.routing.choices.push_back({"场景"});
        state.routing.groupsAvailable = true;
        view.presentCatalog(state);
        QTRY_VERIFY(list() && list()->model()->rowCount() == 7);
        QCOMPARE(list()->model()->index(1, 0).data(Qt::AccessibleDescriptionRole).toString(),
                 "已选择 · 生效中");
        QCOMPARE(list()->model()->index(0, 0).data(Qt::AccessibleDescriptionRole).toString(),
                 "关闭");
        const auto destination = QApplication::platformName() == "windows"
                                     ? QStringLiteral("native-routing/state.png")
                                     : QStringLiteral("offscreen-routing/state-%1.png")
                                           .arg(qRound(window->devicePixelRatioF() * 100));
        QVERIFY(nuclearboat::tests::recordScreenshot(
            destination, window->grab().toImage().convertToFormat(QImage::Format_ARGB32)));
        // Windows 可能已经激活窗口，但尚未向首个控件交付焦点。此时没有快捷键接收者。
        QTRY_VERIFY(QApplication::activeWindow() == window && window->focusWidget());
        QTest::keyClick(window->focusWidget(), Qt::Key_Escape);
        QTRY_VERIFY(button(window, "全局路由") && button(window, "全局路由")->hasFocus());
    }

    void locateClearsAnEmptyFilterAndOnlyOpensTheSelectedGroup() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.groups = {{7, "One"}, {8, "Two"}};
        state.nodes = {{1, "First", "HTTP", false, 7}};
        for (std::uint64_t i = 2; i < 87; ++i)
            state.nodes.push_back({i, "Node " + std::to_string(i), "HTTP", false, 8});
        state.selected = 85;
        CatalogActions actions;
        actions.select = [](auto) { QFAIL("locate changed selection"); };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        window->resize(660, 480);
        QTRY_VERIFY(window->isActiveWindow());
        auto* tree = window->findChild<QTreeView*>("nodeList");
        auto* search = window->findChild<QLineEdit*>("nodeSearch");
        auto* locate = menuAction(window, "定位当前节点");
        auto* folded = menuAction(window, "全部折叠");
        auto* favorites = menuAction(window, "只看收藏");
        QVERIFY(tree && search && locate && folded && favorites);
        auto* menu = qobject_cast<QMenu*>(locate->parent());
        QVERIFY(menu && menu->actions().size() == 4);
        folded->trigger();
        favorites->trigger();
        const auto group = [&](int row) { return tree->model()->index(row, 0); };
        QCOMPARE(tree->model()->rowCount(group(1)), 0);
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
        QTest::keyClicks(search, "missing");
        locate->trigger();
        QVERIFY(!favorites->isChecked() && search->isHidden() && search->text().isEmpty());
        QVERIFY(!tree->isExpanded(group(0)) && tree->isExpanded(group(1)));
        auto current = tree->currentIndex();
        QCOMPARE(current.data(Qt::UserRole).toULongLong(), 85u);
        QTRY_VERIFY(tree->viewport()->rect().contains(tree->visualRect(current)));
        QVERIFY(tree->hasFocus());
        state.selected.reset();
        view.presentCatalog(state);
        QVERIFY(!locate->isEnabled());
    }

    void collapseStateFollowsGroupIdentityAndDoesNotIssueCommands() {
        ViewState view([] {});
        CatalogView state;
        state.canRefreshSubscription = true;
        state.available = true;
        state.groups = {{8, "Pacific", 71, "今天"}, {9, "Local"}};
        state.nodes = {{2, "A", "HTTP", false, 8}, {3, "B", "HTTP", false, 9}};
        state.selected = 3;
        CatalogActions actions;
        actions.select = [](auto) { QFAIL("unexpected selection"); };
        actions.testLatency = [](auto) { QFAIL("unexpected probe"); };
        actions.refreshSubscription = [](auto) { QFAIL("unexpected update"); };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        QTRY_VERIFY(window->isActiveWindow());
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto header = [&](int row) { return tree->model()->index(row, 0); };
        tree->setCurrentIndex(header(0));
        QTest::keyClick(tree, Qt::Key_Return);
        QVERIFY(!tree->isExpanded(header(0)) && tree->isExpanded(header(1)));
        std::swap(state.groups[0], state.groups[1]);
        view.presentCatalog(state);
        QVERIFY(tree->isExpanded(header(0)) && !tree->isExpanded(header(1)));
        auto* fold = menuAction(window, "全部折叠");
        QVERIFY(fold);
        fold->trigger();
        QVERIFY(!tree->isExpanded(header(0)) && !tree->isExpanded(header(1)));
        QCOMPARE(tree->visualRect(header(1)).top(), tree->visualRect(header(0)).bottom() + 1);
        tree->setCurrentIndex(header(1));
        QTest::keyClick(tree, Qt::Key_Space);
        QVERIFY(!tree->isExpanded(header(0)) && tree->isExpanded(header(1)));
        fold->trigger();
        QCOMPARE(fold->text(), "全部展开");
        fold->trigger();
        QVERIFY(tree->isExpanded(header(0)) && tree->isExpanded(header(1)));
        QCOMPARE(tree->currentIndex(), header(1));
    }

    void stableOrderAndRegionSearchNeverSelect() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.groups = {{7, "Pacific", 91, "2026-12-25 12:34:56"}};
        state.nodes = {{1, "Zulu", "HTTP", false, 7, "超时", "DE"},
                       {2, "Beta", "HTTP", true, 7, "100 ms", "US", 100},
                       {3, "Echo", "VLESS", false, 7, "9 ms", "JP", 9},
                       {4, "Alpha", "HTTP", false, 7, "9 ms", "UK", 9},
                       {5, "Gamma", "HTTP", false, 7, "", "NL"}};
        state.selected = 1;
        CatalogActions actions;
        actions.select = [](auto) { QFAIL("sort selected a node"); };
        actions.testLatency = [](auto) { QFAIL("sort started a probe"); };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto names = [&] {
            QStringList values;
            auto* model = tree->model();
            auto parent = model->index(0, 0);
            for (int row = 0; row < model->rowCount(parent); ++row)
                values << model->index(row, 0, parent).data().toString();
            return values;
        };
        const auto source = names();
        auto* delay = menuAction(window, "延迟升序");
        QVERIFY(delay && delay->isEnabled());
        delay->trigger();
        QCOMPARE(names(), (QStringList{"Echo", "Alpha", "Beta", "Zulu", "Gamma"}));
        auto* original = menuAction(window, "订阅顺序");
        QVERIFY(original);
        original->trigger();
        QCOMPARE(names(), source);
        menuAction(window, "名称排序")->trigger();
        QCOMPARE(names().front(), "Alpha");
        auto* search = window->findChild<QLineEdit*>("nodeSearch");
        QVERIFY(search);
        // QShortcut 只有窗口真正激活后才可接收。直接向隐藏输入框发键不能证明 Ctrl+F 生效。
        QTRY_VERIFY(window->isActiveWindow());
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
        QVERIFY(search->isVisible() && search->hasFocus());
        QTest::keyClicks(search, "jp");
        QCOMPARE(names(), QStringList{"Echo"});
        search->selectAll();
        QTest::keyClicks(search, "pacific");
        QCOMPARE(names().size(), 5);
        search->selectAll();
        QTest::keyClicks(search, "no-match");
        QVERIFY(names().isEmpty());
        QTest::keyClick(search, Qt::Key_Escape);
        QTRY_COMPARE(names().size(), 5);
    }

    void leaveEditWithoutApplyingOrReusingItsDraft() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.catalogRevision = 5;
        state.nodes = {{7, "A", "HTTP", false}, {8, "B", "HTTP", true}};
        state.selected = 8;
        CatalogActions actions;
        actions.preview = [](auto) { QFAIL("unexpected preview"); };
        actions.confirm = [] { QFAIL("unexpected write"); };
        actions.discard = [] {};
        actions.requestDetails = [](auto id, ShowNodeDetails show) {
            show({id, "", {}, {}, NodeEditorView{"demo.example", 80, true}});
        };
        actions.select = [](auto) { QFAIL("unexpected selection"); };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        for (int attempt = 0; attempt < 3; ++attempt) {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            auto* tree = window->findChild<QTreeView*>("nodeList");
            QVERIFY(tree);
            auto* model = tree->model();
            tree->setCurrentIndex(model->index(0, 2, model->index(0, 0)));
            QTest::keyClick(tree, Qt::Key_Return);
            auto* editor = window->findChild<QWidget*>("editLocalNode");
            QVERIFY(editor && editor->isVisible() && !QApplication::activeModalWidget());
            auto* note = editor->findChild<QLineEdit*>("httpRemark");
            QVERIFY(note && note->text() == "A");
            note->setText("discard");
            if (attempt == 0) {
                auto* back = button(window, "返回");
                QVERIFY(back);
                back->click();
            } else if (attempt == 1) {
                ++state.catalogRevision;
                view.presentCatalog(state);
            } else {
                auto* data = button(window, "数据");
                QVERIFY(data);
                data->click();
                button(window, "首页")->click();
            }
            QVERIFY(!button(window, "保存"));
        }
    }

    void delayedDetailsCannotReopenAfterNavigationOrDestruction() {
        ShowNodeDetails callback;
        int cancellations = 0;
        {
            ViewState view([] {});
            CatalogView state;
            state.available = true;
            state.nodes = {{8, "A", "HTTP", false}, {17, "B", "HTTP", false}};
            state.selected = 17;
            CatalogActions actions;
            actions.requestDetails = [&](auto id, ShowNodeDetails show) {
                QCOMPARE(id, 8u);
                callback = std::move(show);
            };
            actions.cancelDetails = [&] { ++cancellations; };
            view.bindCatalog(actions);
            view.setDisconnectedConfirmed(true);
            view.presentCatalog(state);
            view.show();
            auto* tree = view.window()->findChild<QTreeView*>("nodeList");
            QVERIFY(tree);
            tree->setCurrentIndex(tree->model()->index(0, 2, tree->model()->index(0, 0)));
            QTest::keyClick(tree, Qt::Key_Return);
            QVERIFY(callback && !QApplication::activeModalWidget());
            auto* config = button(view.window(), "配置");
            QVERIFY(config);
            config->click();
            QCOMPARE(cancellations, 1);
            callback({8, "42 ms", true, false});
            QVERIFY(!QApplication::activeModalWidget());
        }
        callback({8, "42 ms", true, false});
        QVERIFY(!QApplication::activeModalWidget());
    }

    void U11_1_connectionAndTestRequireIndependentPermissionAndConfirmedState() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.nodes = {{8, "Office", "HTTP", false}};
        state.selected = 8;
        int toggles = 0, tests = 0;
        CatalogActions actions;
        actions.toggleConnection = [&] { ++toggles; };
        actions.testAll = [&] { ++tests; };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        QTRY_VERIFY(window->isActiveWindow());
        QAbstractButton* power = nullptr;
        for (auto* action : window->findChildren<QAbstractButton*>()) {
            if (action->accessibleName() == "连接") {
                power = action;
            }
        }
        auto* measure = button(window, "连通性测试");
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(power && measure && tree);
        const auto group = tree->model()->index(0, 0);
        tree->setCurrentIndex(tree->model()->index(0, 2, group));
        tree->setFocus();
        auto verify = [&](bool canToggle, bool canTest) {
            QCOMPARE(power->isEnabled(), canToggle);
            QCOMPARE(measure->isEnabled(), canTest);
            const auto previousToggles = toggles;
            const auto previousTests = tests;
            QTest::keyClick(tree, Qt::Key_Return, Qt::ControlModifier);
            QTest::keyClick(tree, Qt::Key_T, Qt::AltModifier);
            QCOMPARE(toggles, previousToggles + int(canToggle));
            QCOMPARE(tests, previousTests + int(canTest));
            QVERIFY(!QApplication::activeModalWidget());
            QCOMPARE(power->isChecked(), state.connection.has_value());
        };
        verify(false, false);
        state.canToggleConnection = true;
        view.presentCatalog(state);
        verify(true, false);
        state.canTestAll = true;
        state.selected = 77;
        view.presentCatalog(state);
        verify(false, true);
        state.selected = 8;
        view.presentCatalog(state);
        verify(true, true);
        state.busy = true;
        view.presentCatalog(state);
        verify(false, false);
        state.busy = false;
        state.available = false;
        view.presentCatalog(state);
        verify(false, false);
        state.available = true;
        view.presentCatalog(state);
        view.bindCatalog({});
        verify(false, false);
        view.bindCatalog(actions);
        verify(true, true);
        view.setDisconnectedConfirmed(false);
        verify(false, false);
        state.connection = ActiveConnectionDetailsView{"Exit", "配置", "00:12"};
        view.presentCatalog(state);
        verify(true, false);
    }

    void U11_2_failureStaysOnHomeAndDoesNotChangeConfirmedState() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.nodes = {{8, "Office", "HTTP", false}};
        state.selected = 8;
        state.canToggleConnection = true;
        CatalogActions actions;
        int attempts = 0;
        actions.toggleConnection = [&] {
            ++attempts;
            state.busy = true;
            view.presentCatalog(state);
        };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        QTRY_VERIFY(window->isActiveWindow());
        auto* feedback = window->findChild<QLabel*>("catalogFeedback");
        QVERIFY(feedback);
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Enter, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_3, Qt::AltModifier);
        state.busy = false;
        state.error = "连接失败";
        view.presentCatalog(state);
        QVERIFY(!feedback->isVisible());
        QTest::keyClick(window, Qt::Key_1, Qt::AltModifier);
        QVERIFY(feedback->isVisible());
        QCOMPARE(feedback->text(), "连接失败");
        auto* target = button(window, "Office");
        QVERIFY(target && !target->isEnabled());
        state.error.clear();
        view.presentCatalog(state);
        QVERIFY(!feedback->isVisible());
        QCOMPARE(attempts, 1);
    }

    void catalogGroups_routeRefreshToSourceAndMeasurementsToNode() {
        CatalogView state;
        state.canRefreshSubscription = true;
        state.canTestSingle = true;
        state.available = true;
        state.groups = {{8, "Pacific", 71, "2026-10-17 21:33:10"}, {9, "本地节点"}};
        state.nodes = {{12, "B", "HTTP", false, 8, "12 ms"},
                       {37, "A", "VLESS", false, 8, "40 ms"},
                       {10, "A", "HTTP", false, 9, {}}};
        state.selected = 37;
        std::vector<std::uint64_t> refreshed, measured, selected;
        int batches = 0;
        CatalogActions actions;
        actions.refreshSubscription = [&](auto id) { refreshed.push_back(id); };
        actions.testLatency = [&](auto id) { measured.push_back(id); };
        actions.select = [&](auto id) { selected.push_back(id); };
        actions.refreshAll = [&] { ++batches; };
        ViewState view([] {});
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* tree = view.window()->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        auto* model = tree->model();
        QCOMPARE(model->rowCount(), 2);
        const auto group = model->index(0, 0);
        const auto local = model->index(1, 0);
        QVERIFY(
            group.data(Qt::AccessibleDescriptionRole).toString().contains("2026-10-17 21:33:10"));
        QVERIFY(!local.siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled));
        auto invoke = [tree](const QModelIndex& item) {
            tree->setCurrentIndex(item);
            QTest::keyClick(tree, Qt::Key_Return);
        };
        invoke(group.siblingAtColumn(1));
        QCOMPARE(refreshed, std::vector<std::uint64_t>{71});
        auto* refreshAll = view.window()->findChild<QToolButton*>("refreshAll");
        QVERIFY(refreshAll && refreshAll->isEnabled());
        refreshAll->click();
        QCOMPARE(batches, 1);
        QCOMPARE(refreshed.size(), 1u);
        invoke(model->index(0, 1, group));
        auto* sort = menuAction(view.window(), "名称排序");
        QVERIFY(sort);
        sort->trigger();
        QCOMPARE(tree->currentIndex().row(), 1);
        QCOMPARE(tree->currentIndex().column(), 1);
        QTest::keyClick(tree, Qt::Key_Space);
        QVERIFY((measured == std::vector<std::uint64_t>{12, 12}));
        invoke(model->index(0, 0, local));
        QCOMPARE(selected, std::vector<std::uint64_t>{10});
        invoke(group);
        QVERIFY(!tree->isExpanded(group) && tree->isExpanded(local));
        state.nodes[1].latency = "19 ms";
        view.presentCatalog(state);
        QVERIFY(!tree->isExpanded(group) && tree->isExpanded(local));
        invoke(group);
        QVERIFY(tree->isExpanded(group));
        QCOMPARE(model->index(0, 1, group).data().toString(), QStringLiteral("19 ms"));
        auto verifyAccess = [&](bool enabled) {
            QCOMPARE(refreshAll->isEnabled(), enabled);
            QCOMPARE(group.siblingAtColumn(1).flags().testFlag(Qt::ItemIsEnabled), enabled);
            for (int column = 0; column < 3; ++column) {
                QCOMPARE(model->index(0, column, group).flags().testFlag(Qt::ItemIsEnabled),
                         enabled || column == 2);
            }
        };
        state.busy = true;
        view.presentCatalog(state);
        verifyAccess(false);
        state.busy = false;
        view.presentCatalog(state);
        verifyAccess(true);
        view.setDisconnectedConfirmed(false);
        verifyAccess(false);
        view.setDisconnectedConfirmed(true);
        view.bindCatalog({});
        verifyAccess(false);
        view.bindCatalog(actions);
        verifyAccess(true);
        refreshAll->click();
        QCOMPARE(batches, 2);
    }

    void details_onlyToggleTheBoundFavoriteAndExpireOnCatalogChange() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.nodes = {{8, "A", "HTTP", false}, {17, "A", "HTTP", true}};
        state.selected = 8;
        CatalogActions actions;
        actions.select = [](auto) { QFAIL("unexpected selection"); };
        int writes = 0;
        actions.favorite = [&](auto id, bool target) {
            QCOMPARE(id, 17u);
            QCOMPARE(target, writes != 0);
            ++writes;
        };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* tree = view.window()->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        const auto group = tree->model()->index(0, 0);
        const auto details = tree->model()->index(1, 2, group);
        tree->setCurrentIndex(details);
        for (int attempt = 0; attempt < 3; ++attempt) {
            QTest::keyClick(tree, Qt::Key_Return);
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto* favorite = button(dialog, attempt < 2 ? "取消收藏" : "收藏");
            QVERIFY(favorite);
            if (attempt == 0) {
                ++state.catalogRevision;
                view.presentCatalog(state);
                QVERIFY(!QApplication::activeModalWidget());
                favorite->click();
                QCOMPARE(writes, 0);
            } else {
                favorite->click();
                QCOMPARE(writes, attempt);
                state.nodes[1].favorite = !state.nodes[1].favorite;
                ++state.catalogRevision;
                view.presentCatalog(state);
            }
            QCOMPARE(tree->currentIndex(), details);
            QCOMPARE(tree->model()->index(0, 0, group).data(Qt::CheckStateRole).toInt(),
                     int(Qt::Checked));
        }
    }

    void preview_cancelFailureAndCommit_useOneDraftAndOneConfirmation() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        int previews = 0, confirmations = 0, discards = 0;
        CatalogActions actions;
        actions.preview = [&](ManualNodeInput input) {
            ++previews;
            QCOMPARE(input.host, "proxy.example");
            QCOMPARE(input.port, 65535);
            QCOMPARE(input.remark, "demo");
            state.busy = true;
            state.error.clear();
            view.presentCatalog(state);
        };
        actions.confirm = [&] {
            ++confirmations;
            state.previewName.reset();
            state.busy = true;
            view.presentCatalog(state);
        };
        actions.discard = [&] {
            ++discards;
            state.previewName.reset();
            state.busy = false;
            view.presentCatalog(state);
        };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto* add = button(window, "添加节点");
        QVERIFY(add);
        add->click();
        auto* save = button(window, "保存");
        auto* type = window->findChild<QComboBox*>("nodeType");
        auto* host = window->findChild<QLineEdit*>("httpServer");
        auto* port = window->findChild<QLineEdit*>("httpPort");
        auto* remark = window->findChild<QLineEdit*>("httpRemark");
        QVERIFY(type && save && host && port && remark);
        QVERIFY(!save->isEnabled());
        type->setCurrentText("HTTP");
        QVERIFY(save->isEnabled());
        host->setText("proxy.example");
        port->setText("65535");
        remark->setText("demo");
        for (int attempt = 1; attempt <= 3; ++attempt) {
            QCOMPARE(remark->text(), "demo");
            save->click();
            save->click();
            QCOMPARE(previews, attempt);
            QVERIFY(!save->isEnabled());
            state.busy = false;
            state.previewName = "demo";
            view.presentCatalog(state);
            auto* preview = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(preview);
            view.presentCatalog(state);
            QCOMPARE(QApplication::activeModalWidget(), preview);
            if (attempt == 1) {
                QTest::keyClick(preview, Qt::Key_Escape);
                QCOMPARE(discards, 1);
                QCOMPARE(confirmations, 0);
            } else {
                preview->accept();
                QCOMPARE(confirmations, attempt - 1);
                QVERIFY(!save->isEnabled());
                QVERIFY(!window->findChild<QTreeView*>("nodeList"));
                state.busy = false;
                if (attempt == 2) {
                    state.error = "保存失败";
                    view.presentCatalog(state);
                    QVERIFY(save->isEnabled());
                    auto* feedback = window->findChild<QLabel*>("catalogFeedback");
                    QVERIFY(feedback && feedback->isVisible());
                } else {
                    state.catalogRevision = 1;
                    state.nodes = {{91, "demo", "HTTP", false}};
                    state.selected = 91;
                    view.presentCatalog(state);
                }
            }
        }
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree && tree->isVisible());
        QCOMPARE(tree->model()->index(0, 0, tree->model()->index(0, 0)).data().toString(), "demo");
        QVERIFY(!save->isVisible());
    }

    void leaveDuringPreview_discardsQueryAndIgnoresLateCandidate() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        int discarded = 0;
        CatalogActions actions;
        actions.preview = [&](auto) {
            state.busy = true;
            view.presentCatalog(state);
        };
        actions.confirm = [] { QFAIL("unexpected commit"); };
        actions.discard = [&] { ++discarded; };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(stack);
        auto* list = qobject_cast<QTreeView*>(stack->currentWidget());
        QVERIFY(list);
        list->setCurrentIndex(list->model()->index(1, 0));
        QTest::keyClick(list, Qt::Key_Return);
        auto* save = button(window, "保存");
        auto* host = window->findChild<QLineEdit*>("httpServer");
        auto* port = window->findChild<QLineEdit*>("httpPort");
        QVERIFY(save && save->isEnabled() && host && port);
        host->setText("a.example");
        port->setText("80");
        save->click();
        auto* back = button(window, "返回");
        QVERIFY(back);
        back->click();
        QCOMPARE(discarded, 1);
        state.busy = false;
        state.previewName = "late";
        view.presentCatalog(state);
        QVERIFY(!QApplication::activeModalWidget());
        QVERIFY(!save->isVisible());
    }

    void filterSortLocateAndClear_useConfirmedProjection() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.nodes = {{17, "Zulu", "HTTP", false}, {81, "Alpha", "HTTP", true}};
        state.selected = 17;
        CatalogActions actions;
        int clear = 0, select = 0;
        actions.select = [&](std::uint64_t id) {
            QCOMPARE(id, 81u);
            ++select;
        };
        actions.clear = [&](ClearNodesScope scope) {
            QCOMPARE(scope, *state.clearScope);
            ++clear;
        };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        QTRY_VERIFY(window->isActiveWindow());
        auto* tree = window->findChild<QTreeView*>("nodeList");
        auto* sort = menuAction(window, "名称排序");
        auto* locate = menuAction(window, "定位当前节点");
        auto* favorites = menuAction(window, "只看收藏");
        auto* search = window->findChild<QLineEdit*>("nodeSearch");
        QVERIFY(tree && sort && locate && favorites && search);
        const auto group = tree->model()->index(0, 0);
        sort->trigger();
        const auto first = tree->model()->index(0, 0, group);
        QCOMPARE(first.data().toString(), "Alpha");
        tree->setCurrentIndex(first);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(select, 1);
        state.busy = true;
        view.presentCatalog(state);
        QCOMPARE(first.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
        state.busy = false;
        state.selected = 81;
        view.presentCatalog(state);
        QCOMPARE(first.data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        favorites->trigger();
        QCOMPARE(tree->model()->rowCount(group), 1);
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
        QVERIFY(search->isVisible());
        QTest::keyClicks(search, "no-match");
        QCOMPARE(tree->model()->rowCount(group), 0);
        locate->trigger();
        QCOMPARE(tree->model()->rowCount(group), 2);
        QVERIFY(tree->isExpanded(group));
        QCOMPARE(tree->currentIndex(), tree->model()->index(0, 0, group));
        QCOMPARE(select, 1);
        state.catalogRevision = 2;
        state.runtimeRevision = 3;
        state.clearScope = ClearNodesScope{42, 2, 3, {}, state.selected, {}, 2};
        view.presentCatalog(state);
        auto* data = button(window, "数据");
        QVERIFY(data);
        data->click();
        auto* dataList = window->findChild<QTreeView*>("dataActions");
        QVERIFY(dataList);
        const auto matches =
            dataList->model()->match(dataList->model()->index(0, 0), Qt::DisplayRole,
                                     QString("删除所有节点"), 1, Qt::MatchExactly);
        QCOMPARE(matches.size(), 1);
        dataList->setCurrentIndex(matches.front());
        for (int i = 0; i < 3; ++i) {
            QTest::keyClick(dataList, Qt::Key_Return);
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            QCOMPARE(clear, 0);
            if (i == 0) {
                dialog->reject();
            } else if (i == 1) {
                ++state.catalogRevision;
                ++state.clearScope->catalogRevision;
                view.presentCatalog(state);
                QVERIFY(!QApplication::activeModalWidget());
                dialog->accept();
            } else {
                view.presentCatalog(state);
                dialog->accept();
            }
        }
        QCOMPARE(clear, 1);
    }

    void escapeOnlyDismissesTopLayerAndSubmittedWriteKeepsItsFeedbackTarget() {
        CatalogView state;
        state.available = true;
        state.routingAvailable = true;
        state.groups = {{7, "Pacific"}};
        state.nodes = {{12, "Office", "HTTP", false, 7}};
        state.selected = 12;
        int previews = 0, releases = 0, commits = 0;
        CatalogActions actions;
        ViewState view([] {});
        actions.preview = [&](auto) {
            ++previews;
            state.previewName = "New";
            view.presentCatalog(state);
        };
        actions.confirm = [&] {
            ++commits;
            state.previewName.reset();
            state.busy = true;
            view.presentCatalog(state);
        };
        actions.discard = [&] {
            ++releases;
            state.previewName.reset();
            view.presentCatalog(state);
        };
        view.bindCatalog(actions);
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        QTRY_VERIFY(window->isActiveWindow());
        auto* stack = window->findChild<QStackedWidget*>();
        auto* title = window->findChild<QLabel*>("pageTitle");
        auto* search = window->findChild<QLineEdit*>("nodeSearch");
        QVERIFY(stack && title && search);
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
        QTest::keyClicks(search, "Office");
        for (int i = 0; i < 2; ++i) {
            QTest::keyClick(window, Qt::Key_N, Qt::AltModifier);
            auto* body = stack->currentWidget();
            auto* host = body->findChild<QLineEdit*>("httpServer");
            auto* port = body->findChild<QLineEdit*>("httpPort");
            auto* type = body->findChild<QComboBox*>("nodeType");
            auto* save = button(window, "保存");
            QVERIFY(type && host && port && save);
            type->setCurrentText("HTTP");
            host->setText("host.example");
            port->setText("80");
            save->setFocus();
            QTest::keyClick(save, Qt::Key_Return);
            QCOMPARE(previews, i + 1);
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            if (!i) {
                QTest::keyClick(dialog, Qt::Key_Escape);
                QCOMPARE(releases, 1);
                QCOMPARE(title->accessibleName(), "添加节点");
                QTRY_VERIFY(window->isActiveWindow());
                QCOMPARE(QApplication::focusWidget(), save);
                QTest::keyClick(window, Qt::Key_Escape);
                QCOMPARE(title->accessibleName(), "nuclearboat");
                search = stack->currentWidget()->findChild<QLineEdit*>("nodeSearch");
                QVERIFY(search && search->isVisible());
                QCOMPARE(search->text(), "Office");
                QTest::keyClick(window, Qt::Key_Escape);
                QVERIFY(search->isHidden() && search->text().isEmpty());
            } else {
                dialog->accept();
                QCOMPARE(commits, 1);
                QTRY_VERIFY(window->isActiveWindow());
                QCOMPARE(QApplication::focusWidget(), button(window, "返回"));
                QTest::keyClick(window, Qt::Key_3, Qt::AltModifier);
                QCOMPARE(title->accessibleName(), "数据");
                state.busy = false;
                state.error = "保存失败";
                view.presentCatalog(state);
                auto* feedback = window->findChild<QLabel*>("catalogFeedback");
                QVERIFY(feedback && !feedback->isVisible());
                QCOMPARE(title->accessibleName(), "数据");
                QTest::keyClick(window, Qt::Key_1, Qt::AltModifier);
                QCOMPARE(feedback->text(), "保存失败");
                QVERIFY(feedback->isVisible());
                QCOMPARE(releases, 1);
                QCOMPARE(commits, 1);
            }
        }
    }

    void connectingPowerAndShortcutCancelOnlyAfterReceipt() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ViewState view([] {});
            CatalogView state;
            state.nodes = {{3, "Selected", "HTTP", false}};
            state.selected = 3;
            state.available = true;
            state.busy = true;
            state.connectionStart = ConnectionStart::Submitting;
            int cancellations = 0;
            CatalogActions actions;
            actions.toggleConnection = [] { QFAIL("Cannot replay connection"); };
            actions.cancelConnectionStart = [&] {
                ++cancellations;
                state.connectionStart = ConnectionStart::Cancelling;
                view.presentCatalog(state);
            };
            view.setDisconnectedConfirmed(true);
            view.bindCatalog(actions);
            view.presentCatalog(state);
            view.show();
            auto* window = view.window();
            QTRY_VERIFY(window->isActiveWindow());
            QAbstractButton* power = nullptr;
            for (auto* item : window->findChildren<QAbstractButton*>())
                if (item->accessibleName() == (english ? "Connect" : "连接"))
                    power = item;
            QVERIFY(power && !power->isEnabled() && !power->isChecked());
            QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
            QCOMPARE(cancellations, 0);
            for (int attempt = 1; attempt <= 2; ++attempt) {
                state.connectionStart = ConnectionStart::Cancellable;
                view.presentCatalog(state);
                QVERIFY(power->isEnabled() && !power->isChecked());
                QCOMPARE(power->accessibleDescription(),
                         english ? "Cancel connection" : "取消连接");
                QVERIFY(button(window, english ? "Connecting" : "正在连接"));
                if (attempt == 1)
                    QTest::mouseClick(power, Qt::LeftButton);
                else
                    QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
                QCOMPARE(cancellations, attempt);
                QVERIFY(button(window, english ? "Cancelling" : "正在取消"));
                QVERIFY(!power->isChecked() && !power->isEnabled() &&
                        power->accessibleDescription().isEmpty());
                power->click();
                QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
                QCOMPARE(cancellations, attempt);
            }
        }
    }

    void connectionDetailsBelongToTheCurrentPageAndRuntimeGeneration() {
        std::function<void(ActiveConnectionDetailsView)> reply;
        int cancellations = 0;
        CatalogActions actions;
        actions.requestConnectionDetails = [&](auto display) { reply = std::move(display); };
        actions.cancelDetails = [&] { ++cancellations; };
        ViewState view([] {});
        view.bindCatalog(actions);
        CatalogView state;
        state.nodes = {{3, "Selected", "HTTP", false}, {4, "Exit", "HTTP", false}};
        state.selected = 3;
        state.connection = ActiveConnectionDetailsView{"Exit", "配置", {}};
        state.connectionGeneration = 4;
        view.presentCatalog(state);
        view.show();
        auto* window = view.window();
        QTRY_VERIFY(window->isActiveWindow());
        auto* target = button(window, "Selected");
        QVERIFY(target && target->isEnabled());
        target->click();
        QVERIFY(reply && !QApplication::activeModalWidget());
        ++state.connectionGeneration;
        view.presentCatalog(state);
        QCOMPARE(cancellations, 1);
        const ActiveConnectionDetailsView facts{"Exit", "配置", "00:13:20"};
        reply(facts);
        QVERIFY(!QApplication::activeModalWidget());
        target->click();
        QTest::keyClick(window, Qt::Key_2, Qt::AltModifier);
        QCOMPARE(cancellations, 2);
        reply(facts);
        QVERIFY(!QApplication::activeModalWidget());
        QTest::keyClick(window, Qt::Key_1, Qt::AltModifier);
        target = button(window, "Selected");
        QVERIFY(target && target->isEnabled());
        target->click();
        reply(facts);
        auto* modal = QApplication::activeModalWidget();
        QVERIFY(modal && modal->objectName() == "connectionDetails");
        QVERIFY(std::ranges::any_of(modal->findChildren<QLabel*>(), [](const auto* label) {
            return label->text().contains("00:13:20") && label->text().contains("Selected") &&
                   label->text().contains("Exit");
        }));
        view.presentCatalog(state);
        QCOMPARE(QApplication::activeModalWidget(), modal);
        state.connection.reset();
        state.connectionGeneration = 0;
        view.presentCatalog(state);
        QVERIFY(!QApplication::activeModalWidget());
        reply(facts);
        QVERIFY(!QApplication::activeModalWidget());
    }

    void connectionObservationIsReleasedOnCloseRevocationAndWindowDestruction() {
        int opens = 0, releases = 0;
        ShowConnectionRates last;
        {
            ViewState view([] {});
            CatalogActions actions;
            actions.observeRates = [&](ShowConnectionRates show) {
                ++opens;
                last = std::move(show);
                return [&] { ++releases; };
            };
            view.bindCatalog(actions);
            CatalogView state;
            state.available = true;
            state.nodes = {{3, "Selected", "HTTP", false}};
            state.selected = 3;
            view.show();
            for (int i = 0; i < 3; ++i) {
                state.connection = ActiveConnectionDetailsView{"Exit", "配置", "00:12"};
                view.presentCatalog(state);
                auto* target = button(view.window(), "Selected");
                QVERIFY(target && target->isEnabled());
                if (!i) {
                    auto* list = view.window()->findChild<QTreeView*>("nodeList");
                    QVERIFY(list);
                    auto* model = list->model();
                    list->setCurrentIndex(model->index(0, 2, model->index(0, 0)));
                    QTest::keyClick(list, Qt::Key_Return);
                    auto* other = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    QVERIFY(other && other->windowTitle() == "节点详情");
                    target->click();
                    QCOMPARE(opens, 0);
                    other->reject();
                }
                const auto stale = last;
                target->click();
                QCOMPARE(opens, i + 1);
                auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(modal && modal->windowTitle() == "当前连接");
                auto* rates = modal->findChild<QLabel*>("connectionRates");
                QVERIFY(rates && last && rates->isHidden() && rates->text().isEmpty());
                last(TrafficRatesView{128000, 2480000});
                if (stale)
                    stale({});
                QCOMPARE(rates->text(), "下载 2.48 MB/s · 上传 128 KB/s");
                QVERIFY(rates->isVisible());
                last({});
                QVERIFY(rates->isHidden() && rates->text().isEmpty());
                QCOMPARE(releases, i);
                if (i == 0) {
                    modal->reject();
                    QCOMPARE(releases, 1);
                } else if (i == 1) {
                    state.connection.reset();
                    view.presentCatalog(state);
                    QCOMPARE(releases, 2);
                }
            }
        }
        last(TrafficRatesView{1, 2});
        QCOMPARE(releases, 3);
    }

    void routingIsRevokedWhenAuthorityDisappears() {
        ViewState view([] {});
        CatalogView state;
        state.available = true;
        state.nodes = {{3, "A", "HTTP", false}};
        view.presentCatalog(state);
        view.show();
        auto* title = view.window()->findChild<QLabel*>("pageTitle");
        auto* route = button(view.window(), "全局路由");
        QVERIFY(title && route && !route->isEnabled());
        state.routingAvailable = true;
        view.presentCatalog(state);
        route = button(view.window(), "全局路由");
        QVERIFY(route && route->isEnabled());
        route->click();
        QCOMPARE(title->accessibleName(), "全局路由");
        state.routingAvailable = false;
        view.presentCatalog(state);
        QCOMPARE(title->accessibleName(), "nuclearboat");
        route = button(view.window(), "全局路由");
        QVERIFY(route && !route->isEnabled());
    }

    void snapshot_doesNotResetNavigation() {
        ViewState view([] {});
        view.show();
        auto* title = view.window()->findChild<QLabel*>("pageTitle");
        QVERIFY(title);
        QTRY_VERIFY(view.window()->isActiveWindow());
        QTest::keyClick(view.window(), Qt::Key_4, Qt::AltModifier);
        QCOMPARE(title->accessibleName(), "设置");
        view.setDisconnectedConfirmed(true);
        QCOMPARE(title->accessibleName(), "设置");
    }
};

QTEST_MAIN(ViewStateTests)
#include "view-state.unit-tests.moc"
