// U08-1–3 · form-dialog　观察模态、焦点与唯一结束结果，不触发真实业务。
// 验证　CTest 运行 form-dialog.unit-tests.cpp 对应目标。
#include "form-dialog.hpp"

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtTest/QTest>

#include <memory>
#include <utility>

using namespace nuclearboat::ui::containers;

class FormDialogTests final : public QObject {
    Q_OBJECT

private slots:
    void clearingLogsRequiresAnExplicitChoiceAfterCancelGetsFocus() {
        QWidget owner;
        owner.show();
        for (bool english : {false, true}) {
            const QString clear = english ? "Clear" : "清空";
            FormDialog dialog(
                owner, english ? "Clear logs" : "清空日志",
                std::make_unique<QLabel>(english ? "Clear all DNS logs?" : "清空 DNS 日志？"));
            dialog.setConfirmText(clear);
            dialog.setCanConfirm(true);
            dialog.open();
            dialog.focusCancel();
            auto* cancel = dialog.findChild<QToolButton*>("cancelAction");
            auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
            QVERIFY(cancel && confirm && cancel == dialog.focusWidget());
            QCOMPARE(confirm->accessibleName(), clear);
            QSignalSpy finished(&dialog, &QDialog::finished);
            QTest::keyClick(cancel, Qt::Key_Return);
            confirm->click();
            QCOMPARE(finished.size(), 1);
            QCOMPARE(finished.front().front().toInt(), int(QDialog::Rejected));
        }
    }

    void destructiveConfirmationStartsOnCancelAndRevocationIsFinal() {
        QWidget owner;
        owner.show();
        FormDialog dialog(owner, "Delete all nodes", std::make_unique<QLabel>("Disconnect first?"));
        dialog.setCanConfirm(true);
        dialog.open();
        dialog.focusCancel();
        auto* cancel = dialog.findChild<QToolButton*>("cancelAction");
        auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
        QVERIFY(cancel && confirm && dialog.focusWidget() == cancel);
        QSignalSpy finished(&dialog, &QDialog::finished);
        dialog.revokeConfirmation();
        dialog.setCanConfirm(true);
        confirm->click();
        dialog.accept();
        QVERIFY(finished.isEmpty() && dialog.isVisible());
        QTest::keyClick(cancel, Qt::Key_Return);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.front().front().toInt(), int(QDialog::Rejected));
        FormDialog group(owner, "Delete subscription", std::make_unique<QLabel>("Pacific"));
        group.setConfirmText("Delete");
        group.setCanConfirm(true);
        group.open();
        group.focusCancel();
        QSignalSpy resolved(&group, &QDialog::finished);
        dialog.accept();
        QCOMPARE(finished.size(), 1);
        QVERIFY(resolved.isEmpty() &&
                group.focusWidget() == group.findChild<QToolButton*>("cancelAction"));
        group.findChild<QToolButton*>("confirmAction")->click();
        group.accept();
        QCOMPARE(resolved.size(), 1);
        QCOMPARE(resolved.front().front().toInt(), int(QDialog::Accepted));
    }

    void predictionWithoutAnActionCanOnlyClose() {
        QWidget owner;
        owner.resize(660, 360);
        owner.show();
        FormDialog dialog(owner, "Test rules", std::make_unique<QLineEdit>());
        dialog.setPreviewAction([] {});
        dialog.setCanConfirm(true);
        dialog.open();
        QSignalSpy finished(&dialog, &QDialog::finished);
        dialog.accept();
        dialog.showPreview("Prediction", std::make_unique<QLabel>("Undetermined"), {});
        auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
        auto* close = dialog.findChild<QToolButton*>("cancelAction");
        QVERIFY(confirm && confirm->isHidden() && !confirm->isEnabled());
        QVERIFY(close && close->isVisible() && close->isEnabled());
        dialog.setCanConfirm(true);
        dialog.accept();
        QVERIFY(dialog.isVisible() && finished.isEmpty());
        QTest::keyClick(&dialog, Qt::Key_Escape);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.front().front().toInt(), QDialog::Rejected);
    }

    void secondaryActionAndConfirmationCannotBothRun() {
        QWidget owner;
        owner.resize(660, 360);
        owner.show();
        for (bool revoked : {false, true}) {
            FormDialog dialog(owner, "Details", std::make_unique<QLabel>("Studio"));
            dialog.setCanConfirm(true);
            int changes{};
            dialog.setSecondaryAction("default", "Set as default", [&] {
                ++changes;
                dialog.reject();
            });
            dialog.open();
            QSignalSpy accepted(&dialog, &QDialog::accepted);
            auto* button = dialog.findChild<QToolButton*>("default");
            QVERIFY(button);
            button->setFocus();
            QTest::keyClick(button, Qt::Key_Tab);
            QCOMPARE(dialog.focusWidget(), dialog.findChild<QToolButton*>("cancelAction"));
            QTest::keyClick(dialog.focusWidget(), Qt::Key_Tab);
            QCOMPARE(dialog.focusWidget(), dialog.findChild<QToolButton*>("confirmAction"));
            if (revoked)
                dialog.revokeConfirmation();
            QCOMPARE(button->isEnabled(), !revoked);
            QTest::keyClick(button, Qt::Key_Return);
            dialog.accept();
            button->click();
            QCOMPARE(changes, revoked ? 0 : 1);
            QVERIFY(accepted.isEmpty());
            dialog.reject();
        }
    }

    void acceptedWorkKeepsTheSummaryOpenAfterOneCancelRequest() {
        QWidget owner;
        owner.resize(660, 360);
        owner.show();
        FormDialog dialog(owner, "Summary", std::make_unique<QLabel>("Studio"));
        QVERIFY(dialog.windowFlags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(dialog.findChild<QWidget*>("dialogHeading"));
        dialog.open();
        dialog.revokeConfirmation();
        dialog.setCanCancel(false);
        QSignalSpy finished(&dialog, &QDialog::finished);
        int requests = 0;
        QTest::keyClick(&dialog, Qt::Key_Escape);
        QCOMPARE(requests, 0);
        dialog.setPendingCancel([&] { ++requests; });
        auto* cancel = dialog.findChild<QToolButton*>("cancelAction");
        QVERIFY(cancel && cancel->isEnabled());
        QTest::keyClick(&dialog, Qt::Key_Escape);
        cancel->click();
        dialog.reject();
        QCOMPARE(requests, 1);
        QVERIFY(dialog.isVisible() && !cancel->isEnabled() && finished.isEmpty());
        dialog.setPendingCancel({});
        dialog.setCanCancel(true);
        dialog.reject();
        QCOMPARE(requests, 1);
        QCOMPARE(finished.size(), 1);
    }

    void subscriptionPreviewWaitsForTheSaveResult() {
        QWidget owner;
        owner.resize(660, 360);
        owner.show();
        FormDialog dialog(owner, "读取中", std::make_unique<QLineEdit>());
        dialog.setCanConfirm(true);
        dialog.open();
        QSignalSpy finished(&dialog, &QDialog::finished);
        int saves{};
        dialog.showPreview("订阅预览", FormDialog::detailRows("订阅预览", {{"节点数", "3"}}),
                           "保存", [&] {
                               ++saves;
                               dialog.setPreviewPending("保存中…");
                               dialog.revokeConfirmation();
                               dialog.setCanCancel(false);
                           });
        auto* scroll = dialog.findChild<QScrollArea*>();
        QVERIFY(scroll);
        QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        QTRY_COMPARE(scroll->verticalScrollBar()->maximum(), 0);
        auto* cancel = dialog.findChild<QToolButton*>("cancelAction");
        auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
        QVERIFY(cancel && confirm && confirm->isVisible() && confirm->isEnabled());
        QCOMPARE(cancel->accessibleName(), "取消");
        QCOMPARE(dialog.focusWidget(), cancel);
        QTest::keyClick(confirm, Qt::Key_Return);
        QCOMPARE(saves, 1);
        QCOMPARE(confirm->accessibleName(), "保存中…");
        dialog.setCanConfirm(true);
        dialog.accept();
        QTest::keyClick(cancel, Qt::Key_Space);
        QTest::keyClick(&dialog, Qt::Key_Escape);
        QVERIFY(dialog.isVisible() && finished.isEmpty() && !confirm->isEnabled());
        QCOMPARE(saves, 1);
        dialog.setCanCancel(true);
        dialog.reject();
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.front().front().toInt(), QDialog::Rejected);
    }

    void pendingUrlPreviewKeepsCancellationAndRejectsLateCompletion() {
        QWidget owner;
        owner.resize(660, 480);
        owner.show();
        FormDialog dialog(owner, "从网址导入", std::make_unique<QLineEdit>());
        auto* cancel = dialog.findChild<QToolButton*>("cancelAction");
        auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
        QVERIFY(cancel && confirm);
        int requests{};
        dialog.setPreviewAction([&] {
            ++requests;
            dialog.setPreviewPending("读取中…");
        });
        dialog.setCanConfirm(true);
        QSignalSpy finished(&dialog, &QDialog::finished);
        dialog.open();
        QTest::keyClick(confirm, Qt::Key_Return);
        dialog.accept();
        QCOMPARE(requests, 1);
        QCOMPARE(confirm->accessibleName(), "读取中…");
        QVERIFY(!confirm->isEnabled() && cancel->isEnabled());
        QCOMPARE(dialog.focusWidget(), cancel);
        QTest::keyClick(cancel, Qt::Key_Space);
        dialog.showPreview("预览", FormDialog::detailRows("late.conf", {}), "保存");
        QVERIFY(!dialog.isVisible());
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.front().front().toInt(), QDialog::Rejected);
    }

    void fileProfileSummaryIsPlainTextAndRevocationIsFinal() {
        QWidget window;
        window.resize(660, 480);
        window.show();
        FormDialog dialog(window, "配置预览", FormDialog::detailRows(
            "A&B.conf", {{"规则数", "12"}, {"字节数", "345"}}));
        QSignalSpy results(&dialog, &QDialog::finished);
        dialog.setCanConfirm(true);
        dialog.open();
        const auto* name = dialog.findChild<QLabel*>("detailName");
        QVERIFY(name && name->textFormat() == Qt::PlainText);
        QCOMPARE(name->text(), "A&B.conf");
        const auto values = dialog.findChildren<QLabel*>("detailValue");
        QCOMPARE(values.size(), 2);
        QCOMPARE(values[0]->accessibleName(), "规则数 12");
        QCOMPARE(values[1]->accessibleName(), "字节数 345");
        dialog.revokeConfirmation();
        dialog.accept();
        QVERIFY(results.isEmpty());
        QTest::keyClick(&dialog, Qt::Key_Escape);
        QCOMPARE(results.size(), 1);
        QCOMPARE(results.front().front().toInt(), QDialog::Rejected);
    }

    void previewNeedsASecondConfirmationAndCannotReviveAfterCancel() {
        QWidget owner;
        owner.resize(660, 480);
        owner.show();
        for (bool cancel : {false, true}) {
            FormDialog dialog(owner, "编辑", std::make_unique<QLineEdit>());
            int queries{};
            dialog.setPreviewAction([&] { ++queries; });
            dialog.setCanConfirm(true);
            QSignalSpy results(&dialog, &QDialog::finished);
            dialog.open();
            dialog.accept();
            dialog.accept();
            QCOMPARE(queries, 1);
            QVERIFY(results.empty() && dialog.isVisible());
            if (cancel)
                dialog.reject();
            dialog.showPreview("预览", FormDialog::detailRows("work.conf", {{"规则数", "1"}}),
                               "保存");
            if (!cancel) {
                QVERIFY(!dialog.findChild<QLineEdit*>());
                QCOMPARE(dialog.windowTitle(), "预览");
            }
            dialog.accept();
            dialog.accept();
            QCOMPARE(queries, 1);
            QCOMPARE(results.size(), 1);
            QCOMPARE(results.first().first().toInt(), cancel ? QDialog::Rejected : QDialog::Accepted);
        }
    }

    void revokedExportCannotAdvanceToAFilePicker() {
        QWidget owner;
        owner.resize(660, 360);
        owner.show();
        auto body = FormDialog::detailRows("导出节点", {{"节点数", "500"},
                                                      {"仅含", "名称、协议和分组"}});
        FormDialog dialog(owner, "导出节点", std::move(body));
        dialog.setConfirmText("导出");
        dialog.setCanConfirm(true);
        QSignalSpy results(&dialog, &QDialog::finished);
        dialog.open();
        auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
        QVERIFY(confirm && confirm->isEnabled());
        const auto fields = dialog.findChildren<QLabel*>("detailValue");
        QVERIFY(fields.size() == 2 && fields.back()->accessibleName() == "仅含 名称、协议和分组");
        QVERIFY(QMetaObject::invokeMethod(&dialog, &QDialog::accept, Qt::QueuedConnection));
        dialog.revokeConfirmation();
        dialog.setCanConfirm(true);
        QCoreApplication::sendPostedEvents(&dialog, QEvent::MetaCall);
        QVERIFY(dialog.isVisible() && !confirm->isEnabled() && results.isEmpty());
        QTest::keyClick(&dialog, Qt::Key_Escape);
        QCOMPARE(results.size(), 1);
        QCOMPARE(dialog.result(), int(QDialog::Rejected));
    }

    void completedResultClosesOnceWithoutAnotherConfirmation() {
        QWidget owner;
        owner.resize(660, 360);
        owner.show();
        FormDialog dialog(owner, "结果", std::make_unique<QLabel>("3"));
        dialog.setCanConfirm(true);
        dialog.setCanCancel(false);
        dialog.setCloseOnly();
        dialog.setCanConfirm(true);
        QSignalSpy finished(&dialog, &QDialog::finished);
        dialog.open();
        auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
        auto* close = dialog.findChild<QToolButton*>("cancelAction");
        QVERIFY(close && close->isVisible() && close->isEnabled());
        QCOMPARE(close->text(), "关闭");
        QCOMPARE(close->accessibleName(), close->text());
        QVERIFY(confirm && !confirm->isVisible() && !confirm->isEnabled());
        dialog.accept();
        QVERIFY(dialog.isVisible() && finished.isEmpty());
        QTest::keyClick(close, Qt::Key_Return);
        dialog.reject();
        QCOMPARE(finished.size(), 1);
        QCOMPARE(dialog.result(), int(QDialog::Rejected));
    }

    void detailValuesAlignWithoutInterpretingMarkup() {
        QWidget owner;
        owner.resize(660, 480);
        owner.show();
        auto body = FormDialog::detailRows(
            "<b>东京 01</b>", {{"协议", "HTTP"}, {"UDP", "关闭"}, {"TCP 快速打开", "不可用"}});
        FormDialog dialog(owner, "节点详情", std::move(body));
        dialog.open();
        QTRY_VERIFY(dialog.isActiveWindow());
        auto* heading = dialog.findChild<QLabel*>("detailName");
        QVERIFY(heading && heading->textFormat() == Qt::PlainText &&
                heading->text() == "<b>东京 01</b>");
        const auto fields = dialog.findChildren<QLabel*>("detailValue");
        QCOMPARE(fields.size(), 3);
        for (auto* value : fields) {
            QCOMPARE(value->x(), fields.front()->x());
            QVERIFY(value->width() > 120);
            QVERIFY(value->isVisible());
        }
        QCOMPARE(dialog.findChild<QScrollArea*>()->horizontalScrollBar()->maximum(), 0);
    }
    void open_blocksOnlyOwnerUntilDismissal() {
        QWidget owner;
        QToolButton trigger(&owner);
        QToolButton peer;
        QSignalSpy blocked(&trigger, &QToolButton::clicked);
        QSignalSpy unrelated(&peer, &QToolButton::clicked);
        owner.show();
        peer.show();
        FormDialog dialog(owner, "确认", std::make_unique<QLabel>("当前范围"));
        dialog.open();
        QTRY_VERIFY(dialog.isActiveWindow());
        // 经窗口投递，验证模态限制实际生效。直接调用按钮 click 会绕过事件分发。
        QTest::mouseClick(owner.windowHandle(), Qt::LeftButton, {}, trigger.geometry().center());
        QTest::mouseClick(peer.windowHandle(), Qt::LeftButton);
        QCOMPARE(blocked.size(), 0);
        QCOMPARE(unrelated.size(), 1);
        dialog.reject();
        QTest::mouseClick(owner.windowHandle(), Qt::LeftButton, {}, trigger.geometry().center());
        QCOMPARE(blocked.size(), 1);
    }

    void open_longBodyKeepsFooterAndCyclesFocusWithinOwnerModal() {
        QWidget owner;
        owner.resize(660, 480);
        owner.show();
        auto body = std::make_unique<QWidget>();
        auto* fields = new QVBoxLayout(body.get());
        auto* first = new QLineEdit(body.get());
        auto* last = new QLineEdit(body.get());
        fields->addWidget(first);
        fields->addSpacing(800);
        fields->addWidget(last);
        FormDialog dialog(owner, "订阅", std::move(body));
        dialog.setCanConfirm(true);
        QSignalSpy closed(&dialog, &QDialog::finished);
        dialog.open();
        QVERIFY(dialog.isVisible());
        QCOMPARE(dialog.windowModality(), Qt::WindowModal);
        QCOMPARE(dialog.parentWidget(), &owner);
        QCOMPARE(QApplication::activeModalWidget(), &dialog);
        QCOMPARE(closed.size(), 0);
        auto* scroll = dialog.findChild<QScrollArea*>();
        auto* cancel = dialog.findChild<QToolButton*>("cancelAction");
        auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
        QVERIFY(scroll && cancel && confirm);
        QCOMPARE(dialog.width(), 396);
        QVERIFY(dialog.height() <= owner.height() * 9 / 10);
        QCOMPARE(scroll->x(), 20);
        QCOMPARE(confirm->x() - cancel->geometry().right() - 1, 10);
        QTRY_VERIFY(scroll->verticalScrollBar()->isVisible());
        const QRect footer = confirm->geometry();
        QVERIFY(dialog.rect().contains(footer));
        QVERIFY(footer.top() > scroll->geometry().bottom());
        first->setFocus();
        QTRY_VERIFY(first->hasFocus());
        QTest::keyClick(first, Qt::Key_Tab);
        QTRY_VERIFY(last->hasFocus());
        QVERIFY(scroll->verticalScrollBar()->value() > 0);
        QCOMPARE(confirm->geometry(), footer);
        QTest::keyClick(last, Qt::Key_Tab);
        QVERIFY(cancel->hasFocus());
        QTest::keyClick(cancel, Qt::Key_Tab);
        QVERIFY(confirm->hasFocus());
        QTest::keyClick(confirm, Qt::Key_Tab);
        QVERIFY(first->hasFocus());
        QTest::keyClick(first, Qt::Key_Tab, Qt::ShiftModifier);
        QVERIFY(confirm->hasFocus());
        QTest::keyClick(confirm, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(closed.size(), 0);
        QTest::keyClick(confirm, Qt::Key_Return);
        QCOMPARE(closed.size(), 1);
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        dialog.reject();
        QCOMPARE(closed.size(), 1);
    }

    void staticDetails_allowKeyboardScrollingWithoutHiddenConfirmation() {
        QWidget owner;
        owner.resize(660, 480);
        auto body = std::make_unique<QLabel>("详情");
        body->setMinimumHeight(900);
        FormDialog dialog(owner, "详情", std::move(body));
        dialog.setCanConfirm(true);
        dialog.setConfirmText({});
        dialog.open();
        auto* scroll = dialog.findChild<QScrollArea*>();
        auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
        QVERIFY(scroll && confirm && !confirm->isVisible() && !confirm->isEnabled());
        dialog.setCanConfirm(true);
        dialog.accept();
        QVERIFY(dialog.isVisible());
        QTRY_VERIFY(scroll->verticalScrollBar()->isVisible());
        QVERIFY(scroll->focusPolicy() & Qt::TabFocus);
        scroll->setFocus();
        QTRY_VERIFY(scroll->hasFocus());
        QTest::keyClick(scroll, Qt::Key_PageDown);
        QTRY_VERIFY(scroll->verticalScrollBar()->value() > 0);
        dialog.setConfirmText("收藏");
        QVERIFY(confirm->isVisible() && !confirm->isEnabled());
        dialog.setCanConfirm(true);
        confirm->click();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
    }

    void escape_restoresTriggerOrRequestsSameRegionOnce() {
        for (bool removeTrigger : {false, true}) {
            QWidget owner;
            QLineEdit fallback(&owner);
            auto trigger = std::make_unique<QLineEdit>(&owner);
            owner.show();
            trigger->setFocus();
            QTRY_VERIFY(trigger->hasFocus());
            FormDialog dialog(owner, "订阅", std::make_unique<QLineEdit>());
            int requests = 0;
            dialog.setFocusFallback([&] {
                ++requests;
                fallback.setFocus();
            });
            QSignalSpy closed(&dialog, &QDialog::finished);
            dialog.open();
            QTRY_VERIFY(dialog.isActiveWindow());
            if (removeTrigger) {
                trigger.reset();
            }
            QTest::keyClick(&dialog, Qt::Key_Escape);
            dialog.reject();
            QCOMPARE(closed.size(), 1);
            QCOMPARE(dialog.result(), int(QDialog::Rejected));
            QCOMPARE(requests, removeTrigger ? 1 : 0);
            QCOMPARE(owner.focusWidget(), removeTrigger ? &fallback : trigger.get());
        }
    }

    void restoreAnchor_resolvesCurrentRowBeforeFallback() {
        QWidget owner;
        QLineEdit first(&owner), second(&owner);
        owner.show();
        first.setFocus();
        QTRY_VERIFY(first.hasFocus());
        FormDialog dialog(owner, "详情", std::make_unique<QLabel>("节点"));
        int firstId = 41;
        int secondId = 42;
        int misses = 0;
        dialog.setFocusAnchor([&, id = firstId] {
            if (firstId != id && secondId != id) {
                return false;
            }
            (firstId == id ? first : second).setFocus();
            return true;
        });
        dialog.setFocusFallback([&] { ++misses; });
        dialog.open();
        std::swap(firstId, secondId);
        QVERIFY(dialog.close());
        QCOMPARE(owner.focusWidget(), &second);
        QCOMPARE(misses, 0);
    }

    void finishOpeningAnotherDialog_cannotStealNewFocus() {
        QWidget owner;
        owner.show();
        FormDialog previous(owner, "范围一", std::make_unique<QLabel>("原范围"));
        FormDialog next(owner, "范围二", std::make_unique<QLineEdit>());
        int restores = 0;
        previous.setFocusAnchor([&] {
            ++restores;
            return false;
        });
        previous.setFocusFallback([&] { ++restores; });
        connect(&previous, &QDialog::finished, &next, &QDialog::open);
        previous.open();
        previous.reject();
        QCOMPARE(QApplication::activeModalWidget(), &next);
        QCOMPARE(restores, 0);
        next.reject();
    }

    void waiting_disallowsBothActionsUntilCancelPermitted() {
        QWidget owner;
        FormDialog dialog(owner, "确认", std::make_unique<QLabel>("当前范围"));
        QSignalSpy closed(&dialog, &QDialog::finished);
        dialog.setCanCancel(false);
        dialog.open();
        auto* cancel = dialog.findChild<QToolButton*>("cancelAction");
        auto* confirm = dialog.findChild<QToolButton*>("confirmAction");
        QVERIFY(cancel && confirm && !cancel->isEnabled() && !confirm->isEnabled());
        confirm->click();
        cancel->click();
        dialog.accept();
        dialog.reject();
        QTest::keyClick(&dialog, Qt::Key_Return);
        QTest::keyClick(&dialog, Qt::Key_Escape);
        QVERIFY(!dialog.close());
        QVERIFY(dialog.isVisible());
        QCOMPARE(closed.size(), 0);
        dialog.setCanCancel(true);
        QVERIFY(dialog.close());
        QTest::keyClick(&dialog, Qt::Key_Escape);
        QCOMPARE(closed.size(), 1);
        QCOMPARE(dialog.result(), int(QDialog::Rejected));
    }

    void revokeConfirmation_dropsQueuedAcceptAndLateAuthorization() {
        QWidget owner;
        FormDialog old(owner, "确认", std::make_unique<QLabel>("原范围"));
        old.setCanConfirm(true);
        old.open();
        QSignalSpy closed(&old, &QDialog::finished);
        QVERIFY(QMetaObject::invokeMethod(&old, &QDialog::accept, Qt::QueuedConnection));
        old.revokeConfirmation();
        old.setCanConfirm(true);
        QCoreApplication::sendPostedEvents(&old, QEvent::MetaCall);
        QCOMPARE(closed.size(), 0);
        auto* cancel = old.findChild<QToolButton*>("cancelAction");
        auto* confirm = old.findChild<QToolButton*>("confirmAction");
        QVERIFY(cancel && confirm && !confirm->isEnabled());
        cancel->click();
        QCOMPARE(closed.size(), 1);
        FormDialog next(owner, "确认", std::make_unique<QLabel>("新范围"));
        next.setCanConfirm(true);
        next.open();
        old.accept();
        QCOMPARE(closed.size(), 1);
        QVERIFY(next.isVisible());
        auto* current = next.findChild<QToolButton*>("confirmAction");
        QVERIFY(current);
        current->setFocus();
        QTRY_VERIFY(current->hasFocus());
        QTest::keyClick(current, Qt::Key_Enter);
        QCOMPARE(next.result(), int(QDialog::Accepted));
    }
};

QTEST_MAIN(FormDialogTests)
#include "form-dialog.unit-tests.moc"
