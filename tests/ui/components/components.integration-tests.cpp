// I4-1–3 · components　固定行按窗口坐标、键盘与辅助技术分别激活，核对焦点与回调。
// 验证　CTest 运行 components.integration-tests.cpp 对应目标。
#include "input-controls.hpp"
#include "list-row.hpp"

#include <QAccessible>
#include <QDebug>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QWindow>
#include <QtTest/QTest>

#include <array>

using namespace nuclearboat::ui::components;

class ComponentIntegrationTests final : public QObject {
    Q_OBJECT

private slots:
    void activateRow_keepsThreeIndependentActions_data() {
        QTest::addColumn<int>("width");
        // 标题下方的正文扣除侧栏、左右内距和 7 像素滚动条。
        QTest::newRow("default") << 996 - 246 - 14 - 9 - 7;
        QTest::newRow("minimum") << 660 - 174 - 14 - 9 - 7;
    }

    void activateRow_keepsThreeIndependentActions() {
        QFETCH(int, width);
        QStringList intents;
        const auto longName = QStringLiteral("東京 · Montréal <A&B> ").repeated(20);
        const auto protocol = QStringLiteral("VLESS · WebSocket · TLS ").repeated(20);
        QString title = longName;
        QString subtitle = protocol;
        const auto row = ListRowLayout::measure(width, 62 + 38, true);
        QWidget host;
        host.setFixedSize(width, ListRowLayout::height);
        auto* name = InputControls::button(
            &host, longName, [&] { intents << "选择"; },
            [&](QPainter& painter, const QToolButton& button) {
                row.drawText(painter, title, subtitle, button.isEnabled());
            });
        auto* latency = InputControls::button(&host, "42 ms", [&] { intents << "测速"; });
        auto* details = InputControls::button(&host, "详情", [&] { intents << "查看"; });
        name->setText({});
        name->setGeometry(row.leadingArea());
        latency->setGeometry(row.trailing.adjusted(0, 0, -38, 0));
        details->setGeometry(row.trailing.adjusted(62, 0, 0, 0));
        details->setIcon(InputControls::icon("M12 11v5M12 8v.3", "#9ba4b1"));
        host.show();
        name->setFocus();
        QTRY_VERIFY(name->hasFocus());
        QCOMPARE(host.height(), 38);
        QCOMPARE(latency->width(), 62);
        QCOMPARE(details->width(), 38);
        QCOMPARE(details->geometry().right(), host.rect().right());
        QVERIFY(name->rect().contains(row.title));
        QVERIFY(name->rect().contains(row.subtitle));
        auto elide = [&](QString& value, int pixels, const QRect& box) {
            auto font = name->font();
            font.setPixelSize(pixels);
            const QFontMetrics metrics(font, name);
            QVERIFY(metrics.horizontalAdvance(value) > box.width());
            value = metrics.elidedText(value, Qt::ElideRight, box.width());
        };
        const auto painted = name->grab().toImage();
        elide(title, 14, row.title);
        elide(subtitle, 11, row.subtitle);
        QCOMPARE(name->grab().toImage(), painted);
        subtitle.clear();
        const auto titleOnly = name->grab().toImage();
        QVERIFY(titleOnly != painted);
        title.clear();
        QVERIFY(name->grab().toImage() != titleOnly);
        title = longName;
        subtitle = protocol;
        name->update();

        const std::array buttons{name, latency, details};
        const QStringList expected{"选择", "测速", "查看"};
        for (int i = 0; i < expected.size(); ++i) {
            auto* button = buttons.at(i);
            const auto rect = button->geometry();
            QVERIFY(button->isVisible());
            QCOMPARE(host.childAt(rect.left(), rect.center().y()), button);
            QCOMPARE(host.childAt(rect.right(), rect.center().y()), button);
            QCOMPARE(host.focusWidget(), button);
            QTest::keyClick(host.windowHandle(), Qt::Key_Space);
            QCOMPARE(intents, QStringList{expected.at(i)});
            intents.clear();
            QTest::mouseClick(host.windowHandle(), Qt::LeftButton, Qt::NoModifier, rect.center());
            QCOMPARE(intents, QStringList{expected.at(i)});
            intents.clear();
            qInfo() << "I4-1/2 DPR" << host.devicePixelRatioF() << rect << expected.at(i)
                    << "space=1 click=1";
            QTest::keyClick(host.windowHandle(), Qt::Key_Tab);
        }

        // I4-3 只撤销中间的测速项。两端的可访问对象、文字与按键顺序保持独立。
        using Action = QAccessibleActionInterface;
        const QStringList labels{longName, "42 ms", "详情"};
        latency->setEnabled(false);
        for (int i = 0; i < labels.size(); ++i) {
            auto* button = buttons.at(i);
            auto* item = QAccessible::queryAccessibleInterface(button);
            QVERIFY(item && item->actionInterface());
            QCOMPARE(item->text(QAccessible::Name), labels.at(i));
            QCOMPARE(item->role(), QAccessible::Button);
            QCOMPARE(bool(item->state().disabled), button == latency);
            QCOMPARE(item->rect(), QRect(button->mapToGlobal(QPoint{}), button->size()));
            auto* action = item->actionInterface();
            if (button != latency) {
                QVERIFY(action->actionNames().contains(Action::pressAction()));
            }
            action->doAction(Action::pressAction());
            if (button == latency) {
                QVERIFY(intents.isEmpty());
            } else {
                QTRY_COMPARE(intents, QStringList{expected.at(i)});
                intents.clear();
            }
        }

        name->setFocus();
        QTRY_VERIFY(name->hasFocus());
        const auto body = row.title.united(row.subtitle);
        QVERIFY(name->geometry().adjusted(2, 2, -2, -2).contains(body));
        const auto textWithFocus = host.grab(body).toImage();
        QTest::keyClick(host.windowHandle(), Qt::Key_Tab);
        QVERIFY(details->hasFocus());
        QVERIFY(QAccessible::queryAccessibleInterface(details)->state().focused);
        QCOMPARE(host.grab(body).toImage(), textWithFocus);
        QTest::keyClick(host.windowHandle(), Qt::Key_Backtab, Qt::ShiftModifier);
        QVERIFY(name->hasFocus());
        QVERIFY(QAccessible::queryAccessibleInterface(name)->state().focused);
        latency->setEnabled(true);
        QTest::keyClick(host.windowHandle(), Qt::Key_Tab);
        QVERIFY(latency->hasFocus());
        QVERIFY(intents.isEmpty());
        QTest::keyClick(host.windowHandle(), Qt::Key_Return);
        QCOMPARE(intents, QStringList{"测速"});
        qInfo() << "I4-3 DPR" << host.devicePixelRatioF() << "body" << body
                << "Tab=name->details Shift+Tab=details->name Press=1/0/1 restoredEnter=1";
    }
};

QTEST_MAIN(ComponentIntegrationTests)
#include "components.integration-tests.moc"
