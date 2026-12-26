// U06-1、2、4 · connection-controls　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 connection-controls.unit-tests.cpp 对应目标。
#include "connection-controls.hpp"
#include "desktop-text.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QScopeGuard>
#include <QToolButton>
#include <QWindow>
#include <QtTest/QTest>
#include <algorithm>

using namespace nuclearboat::ui::containers;

class ConnectionControlsTests final : public QObject {
    Q_OBJECT

private slots:
    void cancellationDescriptionFollowsOnlyTheLiveNetworkWait() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        ConnectionControls area({});
        area.resize(360, 114);
        area.show();
        auto* power = area.findChild<QAbstractButton*>("connectionSwitch");
        QVERIFY(power);
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            ConnectionActions actions{};
            actions.waitingNetwork = true;
            actions.toggle = [] {};
            area.setActions(actions);
            area.present(english ? "Waiting for network · A" : "等待联网 · A", true, true);
            QCOMPARE(power->accessibleDescription(),
                     english ? "Cancel automatic reconnect" : "取消自动重连");
            QCOMPARE(power->toolTip(), power->accessibleDescription());
            actions.waitingNetwork = false;
            area.setActions(actions);
            area.present("A", true, true);
            QVERIFY(power->toolTip().isEmpty() && power->accessibleDescription().isEmpty());
            QVERIFY(power->isChecked() && power->isEnabled());
        }
    }

    void offlineLabelDoesNotTurnOffTheConfirmedConnection() {
        int stops = 0;
        ConnectionActions actions{};
        actions.toggle = [&] { ++stops; };
        ConnectionControls area(actions);
        area.resize(360, 114);
        area.show();
        area.present("Network unknown · A", true, true);
        auto* target = area.findChild<QToolButton*>("connectionTarget");
        auto* power = area.findChild<QAbstractButton*>("connectionSwitch");
        QVERIFY(target && power && power->isChecked());
        const auto before = target->geometry();
        area.present("Offline · A", true, true);
        QCOMPARE(target->geometry(), before);
        QCOMPARE(target->accessibleName(), "Offline · A");
        QCOMPARE(target->text(), target->accessibleName());
        QVERIFY(power->isEnabled() && power->isChecked());
        power->click();
        QCOMPARE(stops, 1);
        area.present("Offline · A", false, false);
        QVERIFY(!power->isEnabled() && !power->isChecked());
        power->click();
        QCOMPARE(stops, 1);
    }

    void pauseTimeAndSwitchExposeSeparateResumeAndCancellationActions() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        int resumes = 0, cancellations = 0;
        ConnectionActions actions{};
        actions.toggle = [&] { ++cancellations; };
        actions.showDetails = [&] { ++resumes; };
        ConnectionControls area(actions);
        area.resize(360, 114);
        area.show();
        area.present("First", true, true);
        auto* target = area.findChild<QToolButton*>("connectionTarget");
        auto* power = area.findChild<QAbstractButton*>("connectionSwitch");
        QVERIFY(target && power);
        const auto before = target->geometry();
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            const auto* name = english ? "Paused until 09:05" : "暂停至 09:05";
            actions.paused = true;
            area.setActions(actions);
            area.present(name, true, true);
            QVERIFY(target->isEnabled() && power->isChecked() && power->isEnabled());
            QCOMPARE(target->accessibleDescription(), english ? "Resume now" : "提前恢复");
            QCOMPARE(power->accessibleDescription(), english ? "Cancel pause" : "取消暂停");
            QTest::keyClick(target, Qt::Key_Space);
            power->click();
            area.setActions({});
            area.present(name, true, false);
            QCOMPARE(target->geometry(), before);
            QCOMPARE(target->accessibleName(), name);
            QVERIFY(!target->isEnabled() && power->isChecked() && !power->isEnabled());
            target->click();
            power->click();
        }
        QCOMPARE(resumes, 2);
        QCOMPARE(cancellations, 2);
        actions.paused = false;
        area.setActions(actions);
        area.present("First", true, true);
        QVERIFY(target->isEnabled() && power->isEnabled() && power->isChecked());
        QVERIFY(target->accessibleDescription().isEmpty() && power->accessibleDescription().isEmpty());
    }

    void fallbackExitKeepsTheSwitchOnAndTheDetailsActionSeparate() {
        int details = 0;
        ConnectionActions actions{};
        actions.toggle = [] { QFAIL("A fallback label cannot disconnect"); };
        actions.showDetails = [&] { ++details; };
        ConnectionControls area(actions);
        area.resize(360, 114);
        area.show();
        auto* target = area.findChild<QToolButton*>("connectionTarget");
        auto* power = area.findChild<QAbstractButton*>("connectionSwitch");
        QVERIFY(target && power);
        area.present("Alpha", true, true);
        const auto before = target->geometry();
        for (const auto* value : {"回退 · Beta", "Fallback · Beta", "Alpha"}) {
            area.present(value, true, true);
            QCOMPARE(target->geometry(), before);
            QCOMPARE(target->accessibleName(), value);
            QVERIFY(power->isChecked() && power->isEnabled());
            QTest::keyClick(target, Qt::Key_Return);
        }
        QCOMPARE(details, 3);
    }

    void reopeningGlobalRoutingPreservesTheActiveModeAndConnection() {
        int opens = 0;
        ConnectionActions actions{};
        actions.showRouting = [&] { ++opens; };
        actions.routeName = "Home Wi-Fi · Proxy";
        actions.toggle = [] { QFAIL("Opening fallback settings must not reconnect"); };
        actions.testAll = [] { QFAIL("Opening fallback settings must not probe nodes"); };
        ConnectionControls area(actions);
        area.present("First", true, true);
        auto* route = area.findChild<QToolButton*>("globalRouting");
        auto* power = area.findChild<QAbstractButton*>("connectionSwitch");
        QVERIFY(route && power && power->isChecked());
        QTest::keyClick(route, Qt::Key_Return);
        auto suspended = actions;
        suspended.showRouting = {};
        area.setActions(suspended);
        route->click();
        QCOMPARE(opens, 1);
        area.setActions(actions);
        route->click();
        QCOMPARE(opens, 2);
        QCOMPARE(route->accessibleDescription(), actions.routeName);
        QVERIFY(power->isChecked());
    }

    void interruptionKeepsTheOriginalRowAndTwoSeparateActions() {
        ConnectionActions actions{};
        int opens = 0, retries = 0;
        actions.showDetails = [&] { ++opens; };
        actions.toggle = [&] { ++retries; };
        ConnectionControls area(actions);
        area.resize(456, 114);
        area.show();
        auto* target = area.findChild<QToolButton*>("connectionTarget");
        auto* power = area.findChild<QAbstractButton*>("connectionSwitch");
        QVERIFY(target && power);
        area.present("Alpha", true, true);
        const auto before = target->geometry();
        const auto toggle = power->geometry();
        area.present("连接已中断 · Alpha", false, true);
        QCOMPARE(target->geometry(), before);
        QCOMPARE(power->geometry(), toggle);
        QCOMPARE(target->accessibleName(), "连接已中断 · Alpha");
        QVERIFY(target->isEnabled() && power->isEnabled() && !power->isChecked());
        QTest::keyClick(target, Qt::Key_Return);
        QCOMPARE(opens, 1);
        QCOMPARE(retries, 0);
        power->click();
        QCOMPARE(retries, 1);
        QVERIFY(!power->isChecked());
        area.setActions({});
        area.present("正在核查", false, false);
        QVERIFY(!target->isEnabled() && !power->isEnabled());
        target->click();
        power->click();
        QCOMPARE(opens, 1);
        QCOMPARE(retries, 1);
    }

    void sceneNameAndMappedRouteShareOneAccessibleValue() {
        int opens = 0;
        ConnectionActions actions{};
        actions.toggle = [] { QFAIL("Routing must not toggle the connection"); };
        actions.showRouting = [&] { ++opens; };
        ConnectionControls area(actions);
        auto* route = area.findChild<QToolButton*>("globalRouting");
        QVERIFY(route);
        for (const auto* value : {"办公网络 · 直连", "Office network · Profile", "代理"}) {
            actions.routeName = value;
            area.setActions(actions);
            QCOMPARE(route->accessibleDescription(), value);
            QCOMPARE(route->toolTip(), value);
            route->click();
        }
        QCOMPARE(opens, 3);
        area.setActions({});
        QVERIFY(!route->isEnabled() && route->accessibleDescription().isEmpty() &&
                route->toolTip().isEmpty());
    }

    void directSelectionKeepsTheSwitchOnAndTheRoutingValueSeparate() {
        ConnectionActions actions{};
        actions.toggle = [] { QFAIL("Changing the selection must not toggle the connection"); };
        actions.routeName = "直连";
        actions.showRouting = [] {};
        actions.showDetails = [] {};
        ConnectionControls area(actions);
        auto* route = area.findChild<QToolButton*>("globalRouting");
        QAbstractButton* power = nullptr;
        for (auto* item : area.findChildren<QAbstractButton*>())
            if (item->accessibleName() == "连接")
                power = item;
        QVERIFY(route && power);
        for (const auto* name : {"First", "Second"}) {
            area.present(name, true, true);
            QVERIFY(power->isEnabled() && power->isChecked());
            QCOMPARE(route->accessibleDescription(), "直连");
            QCOMPARE(route->toolTip(), "直连");
            const auto buttons = area.findChildren<QToolButton*>();
            QVERIFY(std::ranges::any_of(buttons, [name](const auto* button) {
                return button->isEnabled() && button->accessibleName() == name;
            }));
        }
    }

    void cancelStartDescriptionBelongsOnlyToTheLiveAction() {
        ConnectionActions actions{};
        int cancelled = 0;
        actions.toggle = [&] { ++cancelled; };
        actions.canCancelConnection = true;
        ConnectionControls area(actions);
        area.present("正在连接", false, true);
        QAbstractButton* power = nullptr;
        for (auto* item : area.findChildren<QAbstractButton*>())
            if (item->accessibleName() == "连接")
                power = item;
        QVERIFY(power && power->isEnabled() && !power->isChecked());
        QCOMPARE(power->accessibleDescription(), "取消连接");
        QCOMPARE(power->toolTip(), "取消连接");
        power->click();
        QCOMPARE(cancelled, 1);
        QVERIFY(!power->isChecked());
        area.setActions({});
        QVERIFY(!power->isEnabled() && power->accessibleDescription().isEmpty() &&
                power->toolTip().isEmpty());
        power->click();
        QCOMPARE(cancelled, 1);
    }

    void methodNameTracksTheConfirmedValueWithoutTriggeringMeasurement() {
        ConnectionActions actions{};
        actions.methodName = "TCP";
        actions.testAll = [] { QFAIL("Opening method cannot run or cancel a test"); };
        int opened = 0;
        actions.chooseMethod = [&] { ++opened; };
        ConnectionControls area(actions);
        area.resize(456, 114);
        area.show();
        QTRY_VERIFY(area.isActiveWindow());
        area.focusProbeMethod();
        auto* method = qobject_cast<QToolButton*>(area.focusWidget());
        QVERIFY(method);
        QCOMPARE(method->accessibleName(), "测试方法");
        QCOMPARE(method->accessibleDescription(), "TCP");
        QVERIFY(method->toolTip().contains("TCP"));
        QVERIFY(method->text().isEmpty());
        actions.methodName = "HTTP";
        actions.measuring = true;
        area.setActions(actions);
        QCOMPARE(method->accessibleDescription(), "HTTP");
        QVERIFY(method->toolTip().contains("HTTP"));
        method->click();
        QCOMPARE(opened, 1);
        area.setActions({});
        QVERIFY(!method->isEnabled());
        QVERIFY(method->accessibleDescription().isEmpty() && method->toolTip().isEmpty());
    }

    void measurementReusesTheSameRowAndRevokesStaleAction() {
        int started = 0, cancelled = 0;
        ConnectionActions actions{};
        actions.testAll = [&] { ++started; };
        ConnectionControls area(actions);
        QToolButton* row = nullptr;
        for (auto* item : area.findChildren<QToolButton*>())
            if (item->accessibleName() == "连通性测试")
                row = item;
        QVERIFY(row);
        row->click();
        QCOMPARE(started, 1);
        actions.measuring = true;
        actions.testAll = [&] { ++cancelled; };
        area.setActions(actions);
        QCOMPARE(row->accessibleName(), "取消测试");
        row->click();
        QCOMPARE(cancelled, 1);
        actions.testAll = {};
        area.setActions(actions);
        QVERIFY(!row->isEnabled());
        row->click();
        QCOMPARE(cancelled, 1);
        QCOMPARE(started, 1);
    }

    void tabOrder_matchesRowsAndSeparatesMethodFromTest() {
        QStringList intents;
        ConnectionActions actions{};
        actions.showDetails = [&] { intents << "详情"; };
        actions.toggle = [&] { intents << "开关"; };
        actions.showRouting = [&] { intents << "路由"; };
        actions.testAll = [&] { intents << "全测"; };
        actions.chooseMethod = [&] { intents << "方法"; };
        ConnectionControls area(actions);
        area.present("A", false, true);
        area.resize(456, 114);
        area.show();
        QTRY_VERIFY(area.isActiveWindow());
        const QStringList order{"A", "连接", "全局路由", "连通性测试", "测试方法"};
        const QStringList expected{"详情", "开关", "路由", "全测", "方法"};
        for (int index = 0; index < order.size(); ++index) {
            QVERIFY(area.focusWidget());
            QCOMPARE(area.focusWidget()->accessibleName(), order.at(index));
            QTest::keyClick(area.windowHandle(), Qt::Key_Space);
            QCOMPARE(intents, QStringList{expected.at(index)});
            intents.clear();
            QTest::keyClick(area.windowHandle(), Qt::Key_Tab);
        }
        QVERIFY(intents.isEmpty());
    }

    void withdrawFocusedAction_returnsFocusToSameRowWithoutActivation() {
        int calls = 0;
        const auto record = [&] { ++calls; };
        ConnectionActions actions{record, record, record, record, record};
        ConnectionControls area(actions);
        area.present("A", false, true);
        area.resize(456, 114);
        area.show();
        QTRY_VERIFY(area.isActiveWindow());
        QTest::keyClick(area.windowHandle(), Qt::Key_Tab);
        QVERIFY(area.focusWidget());
        QCOMPARE(area.focusWidget()->accessibleName(), "连接");
        area.present("正在核查", false, false);
        QVERIFY(area.focusWidget());
        QCOMPARE(area.focusWidget()->accessibleName(), "正在核查");
        area.present("A", false, true);
        QCOMPARE(area.focusWidget()->accessibleName(), "A");
        actions.showDetails = {};
        area.setActions(actions);
        QCOMPARE(area.focusWidget()->accessibleName(), "连接");
        QTest::keyClick(area.windowHandle(), Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(area.focusWidget()->accessibleName(), "测试方法");
        actions.chooseMethod = {};
        area.setActions(actions);
        QCOMPARE(area.focusWidget()->accessibleName(), "连通性测试");
        actions.testAll = {};
        actions.chooseMethod = record;
        area.setActions(actions);
        QCOMPARE(area.focusWidget()->accessibleName(), "测试方法");
        QCOMPARE(calls, 0);
    }

    void rebind_replacesRoutingWithoutRecreatingButtons() {
        int first = 0;
        int second = 0;
        ConnectionActions actions{};
        actions.showRouting = [&] { ++first; };
        actions.routeName = "配置";
        ConnectionControls area(actions);
        QToolButton* routing = nullptr;
        for (auto* button : area.findChildren<QToolButton*>()) {
            if (button->accessibleName() == "全局路由") {
                routing = button;
            }
        }
        QVERIFY(routing);
        QCOMPARE(routing->objectName(), "globalRouting");
        QCOMPARE(routing->accessibleDescription(), "配置");
        QCOMPARE(routing->toolTip(), "配置");
        routing->click();
        QCOMPARE(first, 1);
        area.setActions({});
        QVERIFY(!routing->isEnabled());
        QVERIFY(routing->accessibleDescription().isEmpty() && routing->toolTip().isEmpty());
        routing->click();
        actions.routeName = "代理";
        actions.showRouting = [&] {
            ++second;
            area.setActions({});
        };
        area.setActions(actions);
        area.setActions(actions);
        QVERIFY(routing->isEnabled());
        QCOMPARE(routing->accessibleDescription(), "代理");
        QCOMPARE(routing->toolTip(), "代理");
        routing->click();
        QVERIFY(!routing->isEnabled());
        QCOMPARE(first, 1);
        QCOMPARE(second, 1);
    }

    void methodIcon_keepsAccessibleNameAndDisabledState() {
        ConnectionControls area({});
        for (auto* button : area.findChildren<QToolButton*>()) {
            if (button->accessibleName() == "测试方法") {
                QCOMPARE(button->toolButtonStyle(), Qt::ToolButtonIconOnly);
                QVERIFY(!button->icon().isNull());
                QVERIFY(button->text().isEmpty());
                QVERIFY(!button->isEnabled());
                return;
            }
        }
        QFAIL("missing method action");
    }

    void showDetails_doesNotToggleConnection() {
        int details = 0;
        int toggles = 0;
        ConnectionActions actions{};
        actions.showDetails = [&] { ++details; };
        actions.toggle = [&] { ++toggles; };
        ConnectionControls area(actions);
        area.present("A", false, true);
        QCOMPARE(area.height(), 114);
        for (auto* button : area.findChildren<QAbstractButton*>()) {
            if (button->accessibleName() == "A") {
                button->click();
            }
        }
        QCOMPARE(details, 1);
        QCOMPARE(toggles, 0);
    }
};

QTEST_MAIN(ConnectionControlsTests)
#include "connection-controls.unit-tests.moc"
