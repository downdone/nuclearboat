// B02-1、B02-2 · B02-ui-pages-to-ui-containers　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 B02-ui-pages-to-ui-containers.integration-tests.cpp 对应目标。
#include "data.hpp"
#include "home.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QToolButton>
#include <QTreeView>
#include <QtTest/QTest>

#include <cstdint>

using namespace nuclearboat::ui::pages;

namespace {
QAbstractButton* buttonByName(QWidget* window, const QString& name) {
    for (auto* button : window->findChildren<QAbstractButton*>()) {
        if (button->accessibleName() == name) {
            return button;
        }
    }
    return nullptr;
}

QDialog* currentDialog() {
    return qobject_cast<QDialog*>(QApplication::activeModalWidget());
}
} // namespace

class PagesContainersTests final : public QObject {
    Q_OBJECT

private slots:
    void sampleRowReusesTheDemoDialogAndEndsEachPreviewOnce() {
        DesktopPages pages({}, [] {});
        DataActions actions;
        int previews = 0;
        int completed = 0;
        int imports = 0;
        actions.importDemoList = [] { QFAIL("Sample activated the file picker"); };
        actions.receiveDemoList = [&] {
            ++previews;
            QVERIFY(pages.showDemoListSummary({2, 0, 0, 0}, [&](bool accepted) {
                ++completed;
                imports += accepted;
            }));
        };
        pages.present(DataPage::build(actions));
        auto* window = pages.window();
        window->show();
        auto* list = window->findChild<QTreeView*>("dataActions");
        QVERIFY(list);
        const auto sample = list->model()->index(9, 0);
        QCOMPARE(sample.data(Qt::AccessibleTextRole).toString(), "模拟接收清单");
        list->setCurrentIndex(sample);
        list->setFocus();
        QTRY_VERIFY(list->hasFocus());
        QTest::keyClick(list, Qt::Key_Return);
        auto* dialog = currentDialog();
        QVERIFY(dialog && dialog->objectName() == "demoListPreview");
        QCOMPARE(dialog->findChildren<QLabel*>("detailValue").size(), 4);
        QTest::keyClick(dialog, Qt::Key_Escape);
        QVERIFY(!currentDialog() && completed == 1 && imports == 0);
        QCOMPARE(window->focusWidget(), list);
        QCOMPARE(list->currentIndex(), sample);
        const auto rect = list->visualRect(sample);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(rect.center().x(), rect.bottom() - 18));
        QPointer<QDialog> second = currentDialog();
        QVERIFY(second && previews == 2);
        auto* accept = second->findChild<QToolButton*>("confirmAction");
        QVERIFY(accept && accept->isEnabled());
        QTest::mouseClick(accept, Qt::LeftButton);
        if (second)
            second->accept();
        QVERIFY(!currentDialog() && completed == 2 && imports == 1);
    }

    void localSampleHasNoSavePathAndClearsOnChangingType() {
        DesktopPages pages({}, [] {});
        auto* window = pages.window();
        window->show();
        pages.editNode(NodeEditorStart::ScanSample, [] {}, [](auto) { QFAIL("sample submitted"); });
        auto* address = window->findChild<QLineEdit*>("subscriptionAddress");
        auto* type = window->findChild<QComboBox*>("nodeType");
        auto* save = buttonByName(window, "保存");
        auto* scan = window->findChild<QToolButton*>("scanSampleAction");
        QVERIFY(address && type && save && scan);
        QCOMPARE(address->text(), "https://scan.example.invalid/sample");
        QVERIFY(scan->isVisible() && !save->isEnabled());
        for (const auto* protocol : {"SOCKS5", "HTTP", "VLESS"}) {
            type->setCurrentText(protocol);
            QVERIFY(address->text().isEmpty() && !scan->isVisible());
            type->setCurrentText("Subscribe");
            QVERIFY(address->text().isEmpty() && !save->isEnabled());
            scan->click();
            QVERIFY(!address->text().isEmpty() && !save->isEnabled());
        }
    }

    void editor_reachesTitleByTabAndUnbindsOldFields() {
        DesktopPages pages({}, [] {});
        int saves = 0;
        int backs = 0;
        auto* window = pages.window();
        window->show();
        auto edit = [&](bool manual) {
            pages.editNode(
                manual ? NodeEditorStart::Manual : NodeEditorStart::Subscription, [&] { ++backs; },
                [&](auto input) {
                    QCOMPARE(input.server, "example.invalid");
                    QCOMPARE(input.port, 8080);
                    QCOMPARE(input.remark, "A");
                    ++saves;
                });
        };
        edit(true);
        auto* stack = window->findChild<QStackedWidget*>();
        QVERIFY(stack);
        auto* previous = stack->currentWidget();
        auto* host = previous->findChild<QLineEdit*>("httpServer");
        auto* port = previous->findChild<QLineEdit*>("httpPort");
        auto* type = previous->findChild<QComboBox*>("nodeType");
        auto* save = buttonByName(window, "保存");
        auto* back = buttonByName(window, "返回");
        QVERIFY(host && port && type && save && back);
        QVERIFY(save->isVisible() && save->isEnabled() && back->isVisible());
        QVERIFY(!window->findChild<QDialog*>() && !currentDialog());
        host->setText("example.invalid");
        port->setText("8080");
        pages.setEditorRemark("A");
        host->setFocus();
        QTRY_VERIFY(host->hasFocus());
        for (int tabs = 0; tabs < 24 && !save->hasFocus(); ++tabs) {
            auto* focused = window->focusWidget();
            QVERIFY(focused);
            QTest::keyClick(focused, Qt::Key_Tab);
        }
        QVERIFY(save->hasFocus());
        QTest::keyClick(save, Qt::Key_Return);
        QCOMPARE(saves, 1);
        QCOMPARE(backs, 0);
        edit(false);
        QVERIFY(!previous->isEnabled() && !save->isEnabled());
        type->setCurrentText("Subscribe");
        type->setCurrentText("HTTP");
        QVERIFY(!save->isEnabled());
        back->click();
        QCOMPARE(backs, 1);
        QCOMPARE(saves, 1);
    }

    void connectionAndNodeDetails_bindDifferentTargetsAndDropPrevious() {
        DesktopPages pages({}, [] {});
        HomeCatalog catalog;
        catalog.target = "所选 A";
        catalog.connected = true;
        catalog.total = 2;
        catalog.canWrite = true;
        catalog.groups = {
            {11, "工作", {{41, "A", "HTTP", false, true}, {42, "B", "HTTP", false, false}}, 2}};
        int toggles = 0;
        int selections = 0;
        int closed = 0;
        CatalogPageActions actions{};
        actions.toggleConnection = [&] { ++toggles; };
        actions.select = [&](std::uint64_t id) {
            QCOMPARE(id, 42u);
            ++selections;
        };
        actions.showConnection = [&] {
            pages.showConnectionDetails({"A", "实际 B", "配置", "00:02", 42}, actions.select,
                                        [&] { ++closed; });
        };
        actions.details = [&](std::uint64_t id) {
            QCOMPARE(id, 42u);
            pages.showDetails(catalog.groups.front().rows.back(), {});
        };
        pages.presentNodes(catalog, actions);
        auto* window = pages.window();
        window->show();
        auto* name = buttonByName(window, catalog.target);
        auto* toggle = buttonByName(window, "连接");
        QVERIFY(name && toggle && toggle->isChecked());
        QTest::mouseClick(toggle, Qt::LeftButton);
        QCOMPARE(toggles, 1);
        QVERIFY(!currentDialog());
        QTest::mouseClick(name, Qt::LeftButton);
        auto* connection = currentDialog();
        QVERIFY(connection);
        QCOMPARE(connection->windowTitle(), "当前连接");
        auto* text = connection->findChild<QLabel*>();
        auto* switchBack = connection->findChild<QToolButton*>("confirmAction");
        QVERIFY(text && switchBack && switchBack->isEnabled());
        QVERIFY(text->text().contains("实际 B") && text->text().contains("00:02"));
        pages.revokeConnectionSwitch();
        QVERIFY(!switchBack->isEnabled());
        connection->accept();
        QCOMPARE(currentDialog(), connection);
        QCOMPARE(selections, 0);
        pages.dismissConfirmation();
        QCOMPARE(closed, 1);
        name->click();
        QVERIFY(currentDialog());
        currentDialog()->accept();
        QCOMPARE(closed, 2);
        QCOMPARE(selections, 1);
        auto* tree = window->findChild<QTreeView*>("nodeList");
        QVERIFY(tree);
        const auto group = tree->model()->index(0, 0);
        tree->setCurrentIndex(tree->model()->index(1, 2, group));
        tree->setFocus();
        QTest::keyClick(tree, Qt::Key_Return);
        auto* node = currentDialog();
        QVERIFY(node);
        QCOMPARE(node->windowTitle(), "节点详情");
        const auto values = node->findChildren<QLabel*>("detailValue");
        QCOMPARE(values.size(), 5);
        QCOMPARE(values[1]->text(), "HTTP");
        QVERIFY(values[3]->accessibleName().startsWith("UDP "));
        QCOMPARE(toggles, 1);
        QCOMPARE(selections, 1);
        catalog.groups.front().rows.pop_back();
        catalog.groups.front().total = catalog.total = 1;
        pages.presentNodes(catalog, actions);
        QTest::keyClick(node, Qt::Key_Escape);
        QCOMPARE(window->focusWidget(), tree);
        QCOMPARE(pages.position().groupId, 11u);
        QVERIFY(pages.position().nodeId != 42u);
        QCOMPARE(toggles, 1);
        QCOMPARE(selections, 1);
    }

    void subscription_isAsynchronousAndEndsOnceWithoutClearingEditor() {
        DesktopPages pages({}, [] {});
        auto* window = pages.window();
        window->show();
        pages.editNode(NodeEditorStart::Manual, [] {}, [](auto) { QFAIL("unexpected save"); });
        pages.setEditorRemark("保留");
        auto* stack = window->findChild<QStackedWidget*>();
        auto* trigger = window->findChild<QLineEdit*>("httpRemark");
        QVERIFY(stack && trigger);
        trigger->setFocus();
        QTRY_VERIFY(trigger->hasFocus());
        int completed = 0;
        int accepted = 0;
        for (int action = 0; action < 3; ++action) {
            pages.openSubscription([&](bool confirm) {
                ++completed;
                accepted += confirm;
            });
            QPointer<QDialog> modal = currentDialog();
            QVERIFY(modal);
            QCOMPARE(modal->windowModality(), Qt::WindowModal);
            QCOMPARE(modal->windowTitle(), "添加订阅");
            QCOMPARE(completed, action);
            QSignalSpy results(modal.data(), &QDialog::finished);
            auto* confirm = modal->findChild<QToolButton*>("confirmAction");
            const auto inputs = modal->findChildren<QLineEdit*>();
            QCOMPARE(inputs.size(), 2);
            QVERIFY(confirm && !confirm->isEnabled());
            QPointer<QLineEdit> source = inputs.front();
            QCOMPARE(source->echoMode(), QLineEdit::Password);
            QVERIFY(source->text().isEmpty());
            source->setText("http://source.example.invalid/list");
            QVERIFY(!confirm->isEnabled());
            modal->accept();
            QVERIFY(modal->isVisible() && results.isEmpty());
            source->setText("https://source.example.invalid/list");
            QVERIFY(confirm->isEnabled());
            if (action == 0) {
                confirm->setFocus();
                QTest::keyClick(confirm, Qt::Key_Return);
            } else if (action == 1) {
                QTest::keyClick(modal.data(), Qt::Key_Escape);
            } else {
                QVERIFY(modal->close());
            }
            if (modal) {
                modal->accept();
                modal->reject();
            }
            QCOMPARE(results.size(), 1);
            QCOMPARE(completed, action + 1);
            QCOMPARE(accepted, 1);
            QVERIFY(!source || (source->text().isEmpty() && !source->isUndoAvailable()));
            QVERIFY(!currentDialog());
            QCOMPARE(window->focusWidget(), trigger);
            QCOMPARE(pages.editorRemark(), "保留");
        }
        QCOMPARE(stack->count(), 1);
    }

    void confirmation_rejectsOldLogOrImportWhenTargetChanges() {
        DesktopPages pages({}, [] {});
        pages.present(DataPage::build());
        pages.window()->show();
        int clears = 0;
        int imports = 0;
        auto clear = [&](LogCategory category, std::uint64_t through) {
            QCOMPARE(category, LogCategory::Dns);
            QCOMPARE(through, 72u);
            ++clears;
        };
        pages.confirmClearLogs(LogCategory::Proxy, 41, clear);
        auto* stale = currentDialog();
        QVERIFY(stale);
        auto* caption = stale->findChild<QLabel*>();
        QVERIFY(caption && caption->text().contains("代理"));
        pages.dismissConfirmation();
        pages.confirmClearLogs(LogCategory::Dns, 72, clear);
        stale->accept();
        QCOMPARE(clears, 0);
        QVERIFY(currentDialog());
        caption = currentDialog()->findChild<QLabel*>();
        QVERIFY(caption && caption->text().contains("DNS"));
        currentDialog()->accept();
        QCOMPARE(clears, 1);
        pages.previewDemoList(7, [&](bool accepted) { imports += accepted; });
        stale = currentDialog();
        QVERIFY(stale);
        caption = stale->findChild<QLabel*>();
        QVERIFY(caption && caption->text().contains("演示清单"));
        pages.dismissConfirmation();
        int deletions = 0;
        pages.confirmClear(9, false, [&] { ++deletions; });
        stale->accept();
        QVERIFY(currentDialog());
        caption = currentDialog()->findChild<QLabel*>();
        QVERIFY(caption && caption->text().contains("9 个节点和所有分组"));
        QCOMPARE(imports, 0);
        QCOMPARE(deletions, 0);
        currentDialog()->accept();
        QCOMPARE(deletions, 1);
        pages.confirmClear(9, true, [&] { ++deletions; });
        stale = currentDialog();
        QVERIFY(stale);
        caption = stale->findChild<QLabel*>();
        QVERIFY(caption && caption->text().contains("先断开连接"));
        pages.dismissNodeClear();
        if (stale)
            stale->accept();
        QCOMPARE(deletions, 1);
        QCOMPARE(clears, 1);
    }
};

QTEST_MAIN(PagesContainersTests)
#include "B02-ui-pages-to-ui-containers.integration-tests.moc"
