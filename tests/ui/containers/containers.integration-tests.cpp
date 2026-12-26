// I3-1、I3-2 · containers　使用固定输入装配容器，不引入页面或 SDK。
// 验证　CTest 运行 containers.integration-tests.cpp 对应目标。
#include "connection-controls.hpp"
#include "desktop-shell.hpp"
#include "form-dialog.hpp"
#include "form-fields.hpp"
#include "node-list.hpp"

#include <QApplication>
#include <QDebug>
#include <QImage>
#include <QLineEdit>
#include <QScrollBar>
#include <QSignalSpy>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <QtTest/QTest>

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

using namespace nuclearboat::ui::containers;

class ContainerIntegrationTests final : public QObject {
    Q_OBJECT

private slots:
    void toggleToolbar_returnsAllFreedHeightToOnlyListViewport() {
        DesktopShell shell({}, [] {});
        auto body = std::make_unique<QWidget>();
        auto* layout = new QVBoxLayout(body.get());
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        auto* controls = new ConnectionControls({}, body.get());
        controls->present("节点 A", false, false);
        auto* list = new NodeList({}, body.get());
        layout->addWidget(controls);
        layout->addWidget(list, 1);
        shell.mount(DesktopShell::Section::Home, "nuclearboat", std::move(body), {}, true);
        NodeListView view{};
        view.total = 20;
        for (std::uint64_t id = 1; id <= 20; ++id) {
            view.rows.push_back({id, QString("节点 %1").arg(id), "HTTP", false, id == 1});
        }
        list->present(view);
        shell.show();
        auto* toolbar = list->findChild<QWidget*>("nodeToolbar");
        auto* tree = list->findChild<QTreeView*>("nodeList");
        QVERIFY(toolbar && tree);
        auto clientRect = [&](QWidget* widget) {
            return QRect(widget->mapTo(&shell, QPoint{}), widget->size());
        };
        QCOMPARE(clientRect(controls), QRect(260, 70, 727, 114));
        const QStringList names{"节点 A", "全局路由", "连通性测试"};
        for (int i = 0; i < names.size(); ++i) {
            int matches = 0;
            for (auto* button : controls->findChildren<QToolButton*>()) {
                if (button->accessibleName() == names.at(i)) {
                    ++matches;
                    QVERIFY(QRect(0, 38 * i, controls->width(), 38).contains(button->geometry()));
                }
            }
            QCOMPARE(matches, 1);
        }
        // 变换首行的文字，图标和左边距不能随名称变化。正文应从分隔线处开始。
        const auto original = controls->grab().toImage();
        controls->present("WWWW", false, false);
        const auto changed = controls->grab().toImage();
        const auto scale = controls->devicePixelRatioF();
        const QRect leading(0, 0, qFloor(41 * scale), qFloor(38 * scale));
        QCOMPARE(changed.copy(leading), original.copy(leading));
        const QRect firstGlyph(leading.width(), 0, qCeil(5 * scale), leading.height());
        QVERIFY(changed.copy(firstGlyph) != original.copy(firstGlyph));
        for (bool visible : {true, false, true}) {
            view.showToolbar = visible;
            list->present(view);
            const int listTop = visible ? 224 : 184;
            QTRY_COMPARE(clientRect(tree->viewport()).top(), listTop);
            QCOMPARE(toolbar->isVisible(), visible);
            if (visible) {
                QCOMPARE(clientRect(toolbar), QRect(260, 184, 727, 40));
            }
            QCOMPARE(clientRect(tree->viewport()).bottom(), shell.rect().bottom());
            QTRY_VERIFY(tree->verticalScrollBar()->isVisible());
            QVERIFY(tree->verticalScrollBar()->maximum() > 0);
            int visibleScrollBars = 0;
            for (auto* bar : shell.findChildren<QScrollBar*>()) {
                visibleScrollBars += bar->isVisible();
            }
            QCOMPARE(visibleScrollBars, 1);
            qInfo() << "I3-1 DPR" << shell.devicePixelRatioF() << "toolbar" << visible << "viewport"
                    << clientRect(tree->viewport());
        }
    }

    void mountSameFields_onlyModalContainsFocusAndConsumesEscape() {
        int connections = 0;
        int back = 0;
        DesktopShell shell({}, [] {});
        const std::vector<Field> model{{"备注"}, {"订阅地址", true}};
        auto body = std::make_unique<QWidget>();
        auto* layout = new QVBoxLayout(body.get());
        auto* inlineForm = new FormFields(model, FormFields::Layout::Rows, body.get());
        auto* trigger = new QToolButton(body.get());
        trigger->setFocusPolicy(Qt::StrongFocus);
        layout->addWidget(inlineForm);
        layout->addWidget(trigger);
        PageActions actions{};
        actions.connect = [&] { ++connections; };
        actions.back = [&] { ++back; };
        shell.mount(DesktopShell::Section::Home, "添加节点", std::move(body), std::move(actions));
        shell.show();
        const auto pageEdits = inlineForm->findChildren<QLineEdit*>();
        QCOMPARE(pageEdits.size(), 2);
        pageEdits.front()->setText("正文备注");
        pageEdits.back()->setFocus();
        QTRY_VERIFY(pageEdits.back()->hasFocus());
        QTest::keyClick(pageEdits.back(), Qt::Key_Tab);
        QVERIFY(trigger->hasFocus());
        QTest::keyClick(trigger, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(connections, 1);

        auto form = std::make_unique<FormFields>(model, FormFields::Layout::Vertical);
        const auto modalEdits = form->findChildren<QLineEdit*>();
        QCOMPARE(modalEdits.size(), 2);
        FormDialog dialog(shell, "订阅", std::move(form));
        QSignalSpy closed(&dialog, &QDialog::finished);
        int fallbacks = 0;
        dialog.setFocusFallback([&] {
            ++fallbacks;
            pageEdits.front()->setFocus();
        });
        dialog.setCanConfirm(true);
        dialog.open();
        QCOMPARE(closed.size(), 0);
        auto* cancel = dialog.findChild<QToolButton*>("cancelAction");
        auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
        QVERIFY(cancel && confirm);
        modalEdits.front()->setFocus();
        QTRY_VERIFY(modalEdits.front()->hasFocus());
        QTest::keyClick(modalEdits.front(), Qt::Key_Tab, Qt::ShiftModifier);
        QVERIFY(confirm->hasFocus());
        QTest::keyClick(confirm, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(connections, 1);
        QCOMPARE(closed.size(), 0);
        QTest::keyClick(confirm, Qt::Key_Tab);
        QVERIFY(modalEdits.front()->hasFocus());
        dialog.revokeConfirmation();
        confirm->click();
        QTest::keyClick(modalEdits.front(), Qt::Key_Return);
        QCOMPARE(closed.size(), 0);
        modalEdits.back()->insert("sample");
        modalEdits.back()->setFocus();
        QTest::keyClick(modalEdits.back(), Qt::Key_Tab);
        QVERIFY(cancel->hasFocus());
        trigger->deleteLater();
        QCoreApplication::sendPostedEvents(trigger, QEvent::DeferredDelete);
        QTest::keyClick(cancel, Qt::Key_Escape);
        dialog.reject();
        QCOMPARE(closed.size(), 1);
        QCOMPARE(dialog.result(), int(QDialog::Rejected));
        QCOMPARE(back, 0);
        QCOMPARE(fallbacks, 1);
        QCOMPARE(shell.focusWidget(), pageEdits.front());
        QCOMPARE(pageEdits.front()->text(), "正文备注");
        QVERIFY(!modalEdits.back()->isUndoAvailable());
        modalEdits.back()->undo();
        QVERIFY(modalEdits.back()->text().isEmpty());
        QCOMPARE(connections, 1);
    }
};

QTEST_MAIN(ContainerIntegrationTests)
#include "containers.integration-tests.moc"
