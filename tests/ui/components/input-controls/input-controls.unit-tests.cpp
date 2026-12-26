// U10-1–3 · input-controls　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 input-controls.unit-tests.cpp 对应目标。
#include "input-controls.hpp"

#include <QAccessible>
#include <QApplication>
#include <QDialog>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QtTest/QTest>

using namespace nuclearboat::ui::components;

namespace {
// 禁用控件会拒收事件。直接发送按下和释放，避免 Qt Test 将拒收报告为警告。
void sendDisabledInputs(QAbstractButton& control) {
    control.click();
    const QPoint local = control.rect().center();
    const QPoint global = control.mapToGlobal(local);
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    QApplication::sendEvent(&control, &press);
    QApplication::sendEvent(&control, &release);
    for (auto key : {Qt::Key_Return, Qt::Key_Enter, Qt::Key_Space}) {
        QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier);
        QKeyEvent up(QEvent::KeyRelease, key, Qt::NoModifier);
        QApplication::sendEvent(&control, &down);
        QApplication::sendEvent(&control, &up);
    }
}
} // namespace

class InputControlTests final : public QObject {
    Q_OBJECT

private slots:
    void choice_allowsOnlyDeclaredValues() {
        QWidget parent;
        auto* choice = InputControls::choice(&parent, "类型", {"Subscribe", "HTTP"});
        QCOMPARE(choice->accessibleName(), "类型");
        choice->setCurrentText("SOCKS5");
        QCOMPARE(choice->currentText(), "Subscribe");
        choice->setCurrentText("HTTP");
        QCOMPARE(choice->currentText(), "HTTP");
    }

    void switch_keepsConfirmedValue_untilApplicationConfirms() {
        // 按实际 Qt 可访问事件区分操作与回填，避免只检查最终显示值漏掉中途误报。
        static const QObject* observed = nullptr;
        static int checkEvents = 0;
        const bool wasActive = QAccessible::isActive();
        QAccessible::setActive(true);
        const auto previous = QAccessible::installUpdateHandler([](QAccessibleEvent* event) {
            if (observed && event->type() == QAccessible::StateChanged &&
                event->object() == observed &&
                static_cast<QAccessibleStateChangeEvent*>(event)->changedStates().checked) {
                ++checkEvents;
            }
        });
        const auto restore = qScopeGuard([&] {
            QAccessible::installUpdateHandler(previous);
            QAccessible::setActive(wasActive);
            observed = nullptr;
            checkEvents = 0;
        });
        ControlledSwitch control(nullptr, "连接");
        control.show();
        control.setFocus();
        QTRY_VERIFY(control.hasFocus());
        auto* accessible = QAccessible::queryAccessibleInterface(&control);
        QVERIFY(accessible && accessible->actionInterface());
        QCOMPARE(accessible->role(), QAccessible::CheckBox);
        QCOMPARE(accessible->text(QAccessible::Name), "连接");
        QVERIFY(accessible->state().checkable);
        QVERIFY(!accessible->state().checked);
        QSignalSpy clicks(&control, &QAbstractButton::clicked);
        QSignalSpy changes(&control, &QAbstractButton::toggled);
        observed = &control;
        QTest::keyClick(&control, Qt::Key_Space);
        QCOMPARE(clicks.size(), 1);
        QCOMPARE(checkEvents, 0);
        QVERIFY(!control.isChecked());
        QVERIFY(!accessible->state().checked);
        control.setConfirmed(true);
        QCOMPARE(checkEvents, 1);
        QVERIFY(control.isChecked());
        QVERIFY(accessible->state().checked);
        QCOMPARE(clicks.size(), 1);
        auto* action = accessible->actionInterface();
        const auto toggle = QAccessibleActionInterface::toggleAction();
        QVERIFY(action->actionNames().contains(toggle));
        action->doAction(toggle);
        qInfo() << "U10-1 Toggle" << control.isChecked() << "changes" << changes.size() << "clicks"
                << clicks.size();
        QVERIFY(control.isChecked() && accessible->state().checked);
        QCOMPARE(clicks.size(), 2);
        QCOMPARE(checkEvents, 1);
        control.setConfirmed(false);
        QCOMPARE(checkEvents, 2);
        QVERIFY(!control.isChecked() && !accessible->state().checked);
        QCOMPARE(clicks.size(), 2);
        QCOMPARE(changes.size(), 0);
    }

    void modal_blocksPreviouslyAvailableActions_untilDismissed() {
        QAccessible::Id switchId = 0;
        int calls = 0;
        {
            QWidget host;
            auto* button = InputControls::button(&host, "查看连接", [&] { ++calls; });
            ControlledSwitch control(&host, "连接");
            QHBoxLayout layout(&host);
            layout.addWidget(button);
            layout.addWidget(&control);
            host.show();
            QTRY_VERIFY(host.isActiveWindow());
            auto* power = QAccessible::queryAccessibleInterface(&control);
            auto* details = QAccessible::queryAccessibleInterface(button);
            QVERIFY(power && power->actionInterface() && details && details->actionInterface());
            switchId = QAccessible::uniqueId(power);
            QSignalSpy clicks(&control, &QAbstractButton::clicked);
            const auto press = QAccessibleActionInterface::pressAction();
            QVERIFY(power->actionInterface()->actionNames().contains(press));
            QWidget independent;
            independent.show();
            QDialog modal(&host);
            modal.open();
            QTRY_COMPARE(QApplication::activeModalWidget(), &modal);
            QVERIFY(InputControls::acceptsInput(&modal));
            QVERIFY(InputControls::acceptsInput(&independent));
            QVERIFY(!InputControls::acceptsInput(&host));
            QDialog other(&independent);
            other.open();
            QTRY_COMPARE(QApplication::activeModalWidget(), &other);
            QVERIFY(InputControls::acceptsInput(&modal));
            QVERIFY(!InputControls::acceptsInput(&host));
            QVERIFY(!InputControls::acceptsInput(&independent));
            other.reject();
            QVERIFY(power->actionInterface()->actionNames().isEmpty());
            QVERIFY(details->actionInterface()->actionNames().isEmpty());
            power->actionInterface()->doAction(press);
            power->actionInterface()->doAction(QAccessibleActionInterface::toggleAction());
            details->actionInterface()->doAction(press);
            QCOMPARE(clicks.size(), 0);
            QCOMPARE(calls, 0);
            modal.reject();
            QTRY_VERIFY(!QApplication::activeModalWidget());
            power->actionInterface()->doAction(press);
            QCOMPARE(clicks.size(), 1);
            QVERIFY(!power->state().checked);
            details->actionInterface()->doAction(press);
            QTRY_COMPARE(calls, 1);
            modal.setWindowModality(Qt::ApplicationModal);
            modal.show();
            QTRY_COMPARE(QApplication::activeModalWidget(), &modal);
            QVERIFY(!InputControls::acceptsInput(&independent));
            QVERIFY(InputControls::acceptsInput(&modal));
            modal.reject();
        }
        QVERIFY(!QAccessible::accessibleInterface(switchId));
    }

    void switch_plainEnterActivatesOnce_withoutHandlingWindowShortcuts() {
        ControlledSwitch control(nullptr, "连接");
        QSignalSpy clicks(&control, &QAbstractButton::clicked);
        QTest::keyClick(&control, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyClick(&control, Qt::Key_Enter, Qt::ControlModifier | Qt::KeypadModifier);
        QTest::keyClick(&control, Qt::Key_Return, Qt::AltModifier);
        QTest::keyClick(&control, Qt::Key_Space, Qt::ControlModifier);
        QKeyEvent repeated(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, {}, true);
        QApplication::sendEvent(&control, &repeated);
        QCOMPARE(clicks.size(), 0);
        QTest::keyClick(&control, Qt::Key_Return);
        QCOMPARE(clicks.size(), 1);
        QTest::keyClick(&control, Qt::Key_Enter, Qt::KeypadModifier);
        QCOMPARE(clicks.size(), 2);
        QVERIFY(!control.isChecked());
    }

    void focusIcon_exposesReadableNameAndTwoPixelOutline() {
        QWidget host;
        QHBoxLayout layout(&host);
        layout.setContentsMargins(0, 0, 0, 0);
        layout.setSpacing(0);
        auto* search = InputControls::editor(&host, "搜索节点", false);
        auto* details = InputControls::button(&host, "节点详情", [] {});
        details->setIcon(InputControls::icon("M12 11v5M12 8v.3", "#9ba4b1"));
        details->setToolButtonStyle(Qt::ToolButtonIconOnly);
        details->setText({});
        details->setFixedSize(28, 28);
        layout.addWidget(search);
        layout.addWidget(details);
        host.show();
        search->setFocus();
        QTRY_VERIFY(search->hasFocus());
        QVERIFY(!details->icon().isNull());
        auto* accessible = QAccessible::queryAccessibleInterface(details);
        QVERIFY(accessible);
        QCOMPARE(accessible->text(QAccessible::Name), "节点详情");
        const auto before = details->grab().toImage();
        QTest::keyClick(search, Qt::Key_Tab);
        QTRY_VERIFY(details->hasFocus());
        const auto image = details->grab().toImage();
        const auto accent = QColor("#72b1fc");
        const int center = image.width() / 2;
        QVERIFY(before.pixelColor(center, 0) != accent);
        // 检查圆角之外的直线段，分数缩放下允许边缘的一个物理像素混色。
        int edge = 0;
        while (edge < image.height() && image.pixelColor(center, edge) == accent) {
            ++edge;
        }
        const qreal thickness = 2 * image.devicePixelRatio();
        QVERIFY(edge >= qFloor(thickness) && edge <= qCeil(thickness));
    }

    void describeFieldError_exposesOnlySafeDescriptionOnAffectedEditor() {
        QWidget host;
        auto* source = InputControls::editor(&host, "订阅地址", true);
        auto* remark = InputControls::editor(&host, "备注", false);
        const QString secret = QStringLiteral("private-token-for-test");
        source->setText(secret);
        source->setAccessibleDescription("请输入有效的订阅地址");
        auto* field = QAccessible::queryAccessibleInterface(source);
        auto* neighbor = QAccessible::queryAccessibleInterface(remark);
        QVERIFY(field && neighbor);
        QCOMPARE(field->text(QAccessible::Name), "订阅地址");
        QCOMPARE(field->text(QAccessible::Description), "请输入有效的订阅地址");
        QVERIFY(!field->text(QAccessible::Value).contains(secret));
        QVERIFY(neighbor->text(QAccessible::Description).isEmpty());
        source->setAccessibleDescription({});
        QVERIFY(field->text(QAccessible::Description).isEmpty());
    }

    void onlyPlainEnterActivatesFocusedAction() {
        QWidget parent;
        int presses = 0;
        auto* confirm = InputControls::button(&parent, "确认", [&] { ++presses; });
        QTest::keyClick(confirm, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyClick(confirm, Qt::Key_Enter, Qt::ControlModifier | Qt::KeypadModifier);
        QTest::keyClick(confirm, Qt::Key_Return, Qt::AltModifier);
        QTest::keyClick(confirm, Qt::Key_Space, Qt::ControlModifier);
        QCOMPARE(presses, 0);
        QTest::keyClick(confirm, Qt::Key_Enter, Qt::KeypadModifier);
        QCOMPARE(presses, 1);
    }

    void activate_ignoresDisabledInput_andResumesOnce() {
        int actions = 0;
        QWidget parent;
        auto* button = InputControls::button(&parent, "添加", [&] { ++actions; });
        ControlledSwitch control(&parent, "连接");
        QSignalSpy toggles(&control, &QAbstractButton::clicked);
        QHBoxLayout layout(&parent);
        layout.addWidget(button);
        layout.addWidget(&control);
        auto* add = QAccessible::queryAccessibleInterface(button);
        auto* power = QAccessible::queryAccessibleInterface(&control);
        QVERIFY(add && add->state().invisible && add->actionInterface());
        QVERIFY(power && power->state().invisible && power->actionInterface());
        QVERIFY(add->actionInterface()->actionNames().isEmpty());
        QVERIFY(power->actionInterface()->actionNames().isEmpty());
        parent.show();
        QTRY_VERIFY(parent.isActiveWindow());
        QVERIFY(!add->state().disabled && !power->state().disabled);
        button->setDisabled(true);
        control.setDisabled(true);
        QVERIFY(add->state().disabled && power->state().disabled);
        add->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        power->actionInterface()->doAction(QAccessibleActionInterface::toggleAction());
        power->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        QVERIFY(!control.isChecked() && !power->state().checked);
        sendDisabledInputs(*button);
        sendDisabledInputs(control);
        QCOMPARE(actions, 0);
        QCOMPARE(toggles.size(), 0);

        button->setEnabled(true);
        control.setEnabled(true);
        QVERIFY(!add->state().disabled && !power->state().disabled);
        // 让早先排队的回调先交付，再检验本次激活是否只产生一个动作。
        QApplication::sendPostedEvents();
        QCOMPARE(actions, 0);
        QCOMPARE(toggles.size(), 0);
        QTest::keyClick(button, Qt::Key_Return);
        QTest::keyClick(&control, Qt::Key_Space);
        QCOMPARE(actions, 1);
        QCOMPARE(toggles.size(), 1);
        QVERIFY(!control.isChecked());
    }
};

QTEST_MAIN(InputControlTests)
#include "input-controls.unit-tests.moc"
