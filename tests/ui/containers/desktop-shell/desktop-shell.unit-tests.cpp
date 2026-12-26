// U05-1 至 U05-3 · desktop-shell　只观察窗口或控件结果，不触发真实业务。
// 验证　CTest 运行 desktop-shell.unit-tests.cpp 对应目标。
#include "desktop-shell.hpp"
#include "desktop-text.hpp"
#include "reference-reader.hpp"

#include <QApplication>
#include <QColor>
#include <QDebug>
#include <QDialog>
#include <QGuiApplication>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStringList>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtTest/QTest>

#include <memory>
#include <utility>

using namespace nuclearboat::ui::containers;

class DesktopShellTests final : public QObject {
    Q_OBJECT

private slots:
    void framelessButtonsKeepCloseUnderHostControl() {
        int stops = 0;
        DesktopShell shell({}, [&] { ++stops; });
        shell.mount(DesktopShell::Section::Home, "nuclearboat", std::make_unique<QWidget>());
        shell.resize(660, 480);
        shell.show();
        QVERIFY(shell.windowFlags().testFlag(Qt::FramelessWindowHint));
        auto* bar = shell.findChild<QWidget*>("titleBar");
        auto* minimize = shell.findChild<QPushButton*>("windowMinimize");
        auto* maximize = shell.findChild<QPushButton*>("windowMaximize");
        auto* close = shell.findChild<QPushButton*>("windowClose");
        auto* edge = shell.findChild<QWidget*>("windowEdge0");
        QVERIFY(bar && minimize && maximize && close && edge);
        QTRY_VERIFY(edge->isVisible());
        QCOMPARE(edge->cursor().shape(), Qt::SizeHorCursor);
        QTest::mouseClick(maximize, Qt::LeftButton);
        QTRY_VERIFY(shell.isMaximized() && !edge->isVisible());
        QTest::mouseDClick(bar, Qt::LeftButton, Qt::NoModifier, QPoint(70, 25));
        QTRY_VERIFY(!shell.isMaximized() && edge->isVisible());
        QTest::mouseClick(minimize, Qt::LeftButton);
        QTRY_VERIFY(shell.isMinimized());
        shell.showNormal();
        QTRY_VERIFY(!shell.isMinimized());
        QCOMPARE(stops, 0);
        QTest::mouseClick(close, Qt::LeftButton);
        QCOMPARE(stops, 1);
        QVERIFY(shell.isVisible());
        shell.allowClose();
        QTRY_VERIFY(!shell.isVisible());
    }

    void statisticsBodyRestoresTheSelectedRangeAndEscReturnsOnlyOnce() {
        DesktopShell shell([](DesktopShell::Section) {}, [] {});
        shell.resize(660, 360);
        shell.show();
        QTRY_VERIFY(shell.isActiveWindow());
        int backs{};
        auto* stack = shell.findChild<QStackedWidget*>();
        QVERIFY(stack);
        for (bool week : {false, true}) {
            auto body = std::make_unique<QWidget>();
            auto* first = new QToolButton(body.get());
            auto* second = new QToolButton(body.get());
            auto* target = week ? second : first;
            body->setFocusProxy(target);
            body->setFocusPolicy(Qt::StrongFocus);
            PageActions actions{};
            actions.back = [&] { ++backs; };
            auto* previous = stack->currentWidget();
            shell.mount(DesktopShell::Section::Data, "Statistics", std::move(body), actions);
            shell.focusBody();
            QCOMPARE(shell.focusWidget(), target);
            QVERIFY(!previous || (!previous->isVisible() && !previous->isEnabled()));
        }
        QTest::keyClick(shell.focusWidget(), Qt::Key_Escape);
        QCOMPARE(backs, 1);
    }

    void pendingFeedbackDoesNotUseTheFailureColor() {
        DesktopShell shell([](DesktopShell::Section) {}, [] {});
        auto* label = shell.findChild<QLabel*>("catalogFeedback");
        QVERIFY(label);
        shell.setFeedback("Adding node", DesktopShell::FeedbackTone::Progress);
        const auto progress = label->palette().color(QPalette::WindowText);
        shell.setFeedback("Failed");
        const auto error = label->palette().color(QPalette::WindowText);
        QVERIFY(progress != error && error.red() > error.blue());
        shell.setFeedback({});
        QVERIFY(label->isHidden());
    }

    void retranslatePreservesNavigationAndEditing() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        int navigationCalls = 0;
        DesktopShell shell([&](DesktopShell::Section) { ++navigationCalls; }, [] {});
        shell.resize(660, 360);
        PageActions actions{};
        actions.add = [] {};
        shell.mount(DesktopShell::Section::Config, "配置", std::make_unique<QWidget>(), actions);
        shell.show();
        auto* add = shell.findChild<QToolButton*>("titleAdd");
        QVERIFY(add);
        QCOMPARE(add->accessibleName(), "添加配置");
        nuclearboat::ui::setEnglish(true);
        shell.retranslate();
        QCOMPARE(add->accessibleName(), "Add profile");
        QStringList labels;
        for (auto* button : shell.findChildren<QToolButton*>()) {
            QCOMPARE(button->text(), button->accessibleName());
            labels << button->text();
            if (button->text() == "Profiles")
                QVERIFY(button->isChecked());
        }
        for (const auto* name : {"Home", "Profiles", "Data", "Settings", "Save", "Back"})
            QVERIFY(labels.contains(name));
        shell.mount(DesktopShell::Section::Home, "nuclearboat", std::make_unique<QWidget>(),
                    actions);
        QCOMPARE(add->accessibleName(), "Add node");
        shell.setListEditing([] {}, [] {}, false);
        auto* bar = shell.findChild<QWidget*>("listEditBar");
        QVERIFY(bar && bar->isVisible());
        QStringList tools;
        for (auto* button : bar->findChildren<QToolButton*>()) {
            tools << button->accessibleName();
            const int inset = button->icon().isNull() ? 16 : button->iconSize().width() + 24;
            QVERIFY(button->fontMetrics().horizontalAdvance(button->text()) <=
                    button->width() - inset);
        }
        QCOMPARE(tools, (QStringList{"Delete", "Copy", "Expand", "Done"}));
        nuclearboat::ui::setEnglish(false);
        shell.retranslate();
        QVERIFY(bar->isVisible());
        QCOMPARE(add->accessibleName(), "添加节点");
        QCOMPARE(navigationCalls, 0);
    }

    void editTitleReplacesActionsUntilEscape() {
        DesktopShell shell({}, [] {});
        int commands = 0, finishes = 0;
        PageActions actions{};
        actions.search = actions.add = actions.connect = actions.testAll =
            actions.escape = [&] { ++commands; };
        shell.mount(DesktopShell::Section::Home, "nuclearboat", std::make_unique<QWidget>(),
                    actions, true);
        shell.show();
        QTRY_VERIFY(shell.isActiveWindow());
        auto* title = shell.findChild<QLabel*>("pageTitle");
        auto* add = shell.findChild<QToolButton*>("titleAdd");
        QVERIFY(title && add);
        shell.setListEditing(
            [&] {
                ++finishes;
                shell.setListEditing({});
            },
            [] {});
        shell.setCanAdd(false);
        QVERIFY(!title->isVisible() && !add->isVisible());
        QTest::keyClick(&shell, Qt::Key_F, Qt::ControlModifier);
        QTest::keyClick(&shell, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyClick(&shell, Qt::Key_N, Qt::AltModifier);
        QTest::keyClick(&shell, Qt::Key_T, Qt::AltModifier);
        QTest::keyClick(&shell, Qt::Key_Escape);
        QCOMPARE(finishes, 1);
        QCOMPARE(commands, 0);
        QVERIFY(title->isVisible() && add->isVisible());
        QTest::keyClick(&shell, Qt::Key_Escape);
        QCOMPARE(commands, 1);
    }

    void localArticleIsReadOnlyAndCannotNavigate() {
        ReferenceReader page(
            "资料", "# heading\n\n[plain](https://example.invalid)\n\n![image](file:///invalid)");
        QVERIFY(page.isReadOnly() && !page.acceptDrops());
        QCOMPARE(page.accessibleName(), "资料");
        QVERIFY(!page.textInteractionFlags().testFlag(Qt::LinksAccessibleByMouse));
        QVERIFY(!page.toPlainText().contains("invalid"));
        QVERIFY(page.toPlainText().contains("plain"));
        const auto before = page.toPlainText();
        QTest::keyClicks(&page, "edit");
        QCOMPARE(page.toPlainText(), before);
    }

    void asymmetricActions_centerTitleInContent_data() {
        QTest::addColumn<int>("width");
        QTest::addColumn<int>("sidebarWidth");
        QTest::newRow("default") << 996 << 246;
        QTest::newRow("proportional") << 820 << 203;
        QTest::newRow("minimum") << 660 << 174;
    }

    void asymmetricActions_centerTitleInContent() {
        QFETCH(int, width);
        QFETCH(int, sidebarWidth);
        DesktopShell shell({}, [] {});
        QCOMPARE(shell.windowTitle(), "nuclearboat");
        QCOMPARE(shell.size(), QSize(996, 662));
        shell.resize(width, 662);
        PageActions actions{};
        actions.back = [] {};
        actions.save = [] {};
        shell.mount(DesktopShell::Section::Home, "添加节点", std::make_unique<QWidget>(),
                    std::move(actions));
        shell.show();
        if (qEnvironmentVariable("QT_SCALE_FACTOR") == "1.5" &&
            QGuiApplication::platformName() == "offscreen") {
            QCOMPARE(shell.devicePixelRatioF(), 1.5);
        }
        auto* rail = shell.findChild<QWidget*>("sidebar");
        auto* bar = shell.findChild<QWidget*>("titleBar");
        auto* title = shell.findChild<QLabel*>("pageTitle");
        auto* stack = shell.findChild<QStackedWidget*>();
        QVERIFY(rail && bar && title && stack);
        QCOMPARE(rail->width(), sidebarWidth);
        QCOMPARE(bar->geometry(), QRect(sidebarWidth, 0, width - sidebarWidth, 56));
        QCOMPARE(stack->geometry().left(), sidebarWidth);
        QCOMPARE(stack->geometry().top(), 56);
        QToolButton* back = nullptr;
        QToolButton* save = nullptr;
        for (auto* button : bar->findChildren<QToolButton*>()) {
            if (!button->isVisible()) {
                continue;
            }
            if (button->accessibleName() == "返回") {
                back = button;
            } else if (button->accessibleName() == "保存") {
                save = button;
            } else {
                QFAIL("unexpected title action");
            }
        }
        QVERIFY(back && save && back->width() != save->width());
        QCOMPARE(back->geometry().left(), 13);
        QCOMPARE(bar->rect().right() - save->geometry().right(), 7 + 3 * 32 + 8);
        QCOMPARE(title->text(), "添加节点");
        QVERIFY(title->alignment().testFlag(Qt::AlignCenter));
        const int center = title->mapTo(&shell, title->rect().center()).x();
        QCOMPARE(center, stack->mapTo(&shell, stack->rect().center()).x());
        qInfo() << "U05-1" << shell.devicePixelRatioF() << "DPR" << width << "px, center" << center;
    }

    void firstOpen_usesDarkCanvasAndFixedNavigation() {
        DesktopShell shell({}, [] {});
        shell.mount(DesktopShell::Section::Home, "nuclearboat", std::make_unique<QWidget>());
        shell.show();
        auto* rail = shell.findChild<QWidget*>("sidebar");
        QVERIFY(rail);
        const auto buttons = rail->findChildren<QToolButton*>();
        const QStringList expected{"首页", "配置", "数据", "设置"};
        QCOMPARE(buttons.size(), expected.size());
        for (int row = 0; row < buttons.size(); ++row) {
            auto* button = buttons.at(row);
            QCOMPARE(button->accessibleName(), expected.at(row));
            QCOMPARE(button->height(), 32);
            QCOMPARE(button->y(), 12 + row * 34);
            QCOMPARE(button->isChecked(), row == 0);
        }
        const auto image = shell.grab().toImage();
        const auto colorAt = [&](int x, int y) {
            return image.pixelColor(qRound(x * image.devicePixelRatio()),
                                    qRound(y * image.devicePixelRatio()));
        };
        QCOMPARE(colorAt(20, 200), QColor("#1c1e22"));
        QCOMPARE(colorAt(300, 20), QColor("#1a1c20"));
        QCOMPARE(colorAt(300, 200), QColor("#101113"));
    }

    void U05_2_remountRestoresBodyAnchorAndSkipsMissingTrigger() {
        using Section = DesktopShell::Section;
        std::function<void()> showHome;
        DesktopShell shell(
            [&](Section section) {
                if (section == Section::Home) {
                    showHome();
                }
            },
            [] {});
        PageActions original{};
        original.capturePosition = [] { return BodyPosition{3, 7, 2, 94}; };
        original.restorePosition = [](BodyPosition) { QFAIL("old body was detached"); };
        shell.mount(Section::Home, "首页", std::make_unique<QWidget>(), original);
        shell.show();
        QTRY_VERIFY(shell.isActiveWindow());
        const auto anchor = shell.position();
        shell.mount(Section::Home, "全局路由", std::make_unique<QWidget>());

        auto body = std::make_unique<QWidget>();
        auto* rows = new QVBoxLayout(body.get());
        auto* disabled = new QLineEdit;
        disabled->setEnabled(false);
        auto* first = new QLineEdit;
        auto* details = new QLineEdit;
        auto* scroll = new QScrollBar;
        scroll->setRange(0, 100);
        rows->addWidget(disabled);
        rows->addWidget(first);
        rows->addWidget(details);
        rows->addWidget(scroll);
        PageActions next{};
        next.restorePosition = [&](BodyPosition target) {
            if (target.groupId == 3 && target.nodeId == 7 && target.column == 2 &&
                details->isVisible()) {
                details->setFocus();
            } else {
                shell.focusBody();
            }
            scroll->setValue(target.offset);
        };
        showHome = [&] {
            shell.mount(Section::Home, "首页", std::move(body), next);
            shell.restorePosition(anchor);
        };
        QTest::keyClick(&shell, Qt::Key_1, Qt::AltModifier);
        QCOMPARE(QApplication::focusWidget(), details);
        QCOMPARE(scroll->value(), 94);
        details->hide();
        shell.restorePosition({3, 7, 2, 101});
        QCOMPARE(QApplication::focusWidget(), first);
        QCOMPARE(scroll->value(), 100);
    }

    void U05_3_escapeOnlyPopsSubpageAndSaveBelongsToEditor() {
        DesktopShell shell({}, [] {});
        int backs = 0;
        int searches = 0;
        PageActions actions{};
        actions.back = [&] { ++backs; };
        actions.escape = [&] { ++searches; };
        shell.mount(DesktopShell::Section::Home, "全局路由", std::make_unique<QWidget>(), actions);
        shell.show();
        QTRY_VERIFY(shell.isActiveWindow());
        QToolButton* back = nullptr;
        QToolButton* save = nullptr;
        for (auto* button : shell.findChild<QWidget*>("titleBar")->findChildren<QToolButton*>()) {
            if (button->accessibleName() == "返回") {
                back = button;
            } else if (button->accessibleName() == "保存") {
                save = button;
            }
        }
        QVERIFY(back && save);
        QVERIFY(back->isVisible() && !save->isVisible());
        QTest::mouseClick(back, Qt::LeftButton);
        QCOMPARE(backs, 1);
        QTest::keyClick(&shell, Qt::Key_Escape);
        QCOMPARE(backs, 2);
        QCOMPARE(searches, 0);
        actions.showSave = true;
        shell.mount(DesktopShell::Section::Home, "添加节点", std::make_unique<QWidget>(), actions);
        QVERIFY(save->isVisible() && !save->isEnabled());
        QVERIFY(!shell.focusSave());
        actions.save = [] { QFAIL("restoring focus must not save"); };
        shell.mount(DesktopShell::Section::Home, "添加节点", std::make_unique<QWidget>(), actions);
        QVERIFY(shell.focusSave());
        QCOMPARE(shell.focusWidget(), save);
        shell.setCanSave(false);
        QVERIFY(!shell.focusSave());
        actions.back = {};
        shell.mount(DesktopShell::Section::Home, "nuclearboat", std::make_unique<QWidget>(),
                    actions);
        QVERIFY(!back->isVisible() && !save->isVisible());
        QVERIFY(!shell.focusSave());
        QTest::keyClick(&shell, Qt::Key_Escape);
        QCOMPARE(searches, 1);
        QCOMPARE(backs, 2);
    }

    void U05_3_shortcutsUseCurrentActionsOnceAndRespectModal() {
        using Section = DesktopShell::Section;
        QList<Section> visits;
        DesktopShell shell([&](Section section) { visits.push_back(section); }, [] {});
        QStringList calls;
        PageActions actions{};
        actions.add = [&] { calls << "old"; };
        shell.mount(Section::Config, "配置", std::make_unique<QWidget>(), actions);
        actions.add = [&] { calls << "add"; };
        actions.connect = [&] { calls << "connect"; };
        actions.search = [&] { calls << "search"; };
        actions.testAll = [&] { calls << "test"; };
        actions.escape = [&] { calls << "escape"; };
        auto editor = std::make_unique<QLineEdit>();
        auto* input = editor.get();
        shell.mount(Section::Home, "nuclearboat", std::move(editor), actions);
        shell.show();
        QTRY_VERIFY(shell.isActiveWindow());
        input->setFocus();
        const auto sendKeys = [](QWidget* target) {
            QTest::keyClick(target, Qt::Key_Return, Qt::ControlModifier);
            QTest::keyClick(target, Qt::Key_Enter, Qt::ControlModifier);
            QTest::keyClick(target, Qt::Key_F, Qt::ControlModifier);
            QTest::keyClick(target, Qt::Key_N, Qt::AltModifier);
            QTest::keyClick(target, Qt::Key_T, Qt::AltModifier);
            for (auto key : {Qt::Key_1, Qt::Key_2, Qt::Key_3, Qt::Key_4}) {
                QTest::keyClick(target, key, Qt::AltModifier);
            }
        };
        sendKeys(input);
        QCOMPARE(calls, (QStringList{"connect", "connect", "search", "add", "test"}));
        QCOMPARE(visits, (QList<Section>{Section::Home, Section::Config, Section::Data,
                                         Section::Settings}));
        calls.clear();
        visits.clear();
        shell.setCanAdd(false);
        QTest::keyClick(input, Qt::Key_N, Qt::AltModifier);
        QVERIFY(calls.isEmpty());
        shell.setCanAdd(true);
        QDialog modal(&shell);
        modal.open();
        QTRY_COMPARE(QApplication::activeModalWidget(), &modal);
        sendKeys(&modal);
        QTest::keyClick(&modal, Qt::Key_Escape);
        QTRY_VERIFY(!modal.isVisible());
        QVERIFY(calls.isEmpty() && visits.isEmpty());
        QTRY_VERIFY(shell.isActiveWindow());
        shell.mount(Section::Data, "数据", std::make_unique<QWidget>());
        shell.findChild<QWidget*>("sidebar")->setEnabled(false);
        sendKeys(&shell);
        QVERIFY(calls.isEmpty() && visits.isEmpty());
    }

    void U05_3_currentBodyCanRevokeShortcutsDuringDispatch() {
        DesktopShell shell({}, [] {});
        shell.mount(DesktopShell::Section::Home, "首页", std::make_unique<QWidget>());
        shell.show();
        QTRY_VERIFY(shell.isActiveWindow());
        QStringList calls;
        shell.setConnectionActions(
            [&] {
                shell.setConnectionActions({}, {});
                calls << "toggle";
            },
            [&] { calls << "old"; });
        QTest::keyClick(&shell, Qt::Key_Enter, Qt::ControlModifier);
        QTest::keyClick(&shell, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyClick(&shell, Qt::Key_T, Qt::AltModifier);
        QCOMPARE(calls, QStringList{"toggle"});
        shell.setConnectionActions({}, [&] { calls << "test"; });
        QTest::keyClick(&shell, Qt::Key_T, Qt::AltModifier);
        shell.mount(DesktopShell::Section::Settings, "设置", std::make_unique<QWidget>());
        QTest::keyClick(&shell, Qt::Key_T, Qt::AltModifier);
        QCOMPARE(calls, (QStringList{"toggle", "test"}));
    }

    void shutdownFeedbackBlocksOrdinaryActionsAndOnlyRetriesOnRequest() {
        const auto restore = qScopeGuard([] { nuclearboat::ui::setEnglish(false); });
        for (bool english : {false, true}) {
            nuclearboat::ui::setEnglish(english);
            int closes = 0, retries = 0, actions = 0;
            DesktopShell shell([&](auto) { ++actions; }, [&] { ++closes; });
            shell.resize(660, 360);
            shell.setCloseRetry([&] { ++retries; });
            PageActions page{};
            page.connect = page.testAll = page.add = [&] { ++actions; };
            shell.mount(DesktopShell::Section::Home, "nuclearboat", std::make_unique<QWidget>(),
                        page);
            shell.show();
            QTRY_VERIFY(shell.isActiveWindow());
            auto* message = shell.findChild<QLabel*>("shutdownMessage");
            auto* retry = shell.findChild<QToolButton*>("retryProxyRelease");
            auto* add = shell.findChild<QToolButton*>("titleAdd");
            QVERIFY(message && retry && add && add->isEnabled());
            shell.setCloseFailure(true);
            QVERIFY(!message->isVisible() && !retry->isVisible());
            QVERIFY(!shell.close());
            QVERIFY(message->isVisible() && !retry->isVisible() && !add->isEnabled());
            QCOMPARE(message->text(), english ? "Closing safely" : "正在安全退出");
            shell.setCloseFailure(true);
            QTRY_VERIFY(retry->hasFocus());
            QCOMPARE(retry->accessibleName(), english ? "Retry" : "重试");
            QCOMPARE(message->text(),
                     english ? "System proxy restoration unconfirmed." : "系统代理恢复未确认");
            QCOMPARE(message->accessibleName(), message->text());
            QTRY_COMPARE(message->visibleRegion(), QRegion(message->rect()));
            QTRY_COMPARE(retry->visibleRegion(), QRegion(retry->rect()));
            QTest::keyClick(&shell, Qt::Key_Return, Qt::ControlModifier);
            QTest::keyClick(&shell, Qt::Key_N, Qt::AltModifier);
            QTest::keyClick(&shell, Qt::Key_T, Qt::AltModifier);
            QTest::keyClick(&shell, Qt::Key_2, Qt::AltModifier);
            add->click();
            QCOMPARE(actions, 0);
            QTest::keyClick(retry, Qt::Key_Space);
            QCOMPARE(retries, 1);
            QVERIFY(!retry->isVisible() && !retry->isEnabled());
            QCOMPARE(message->text(), english ? "Closing safely" : "正在安全退出");
            retry->click();
            QCOMPARE(retries, 1);
            shell.setCloseFailure(true);
            QVERIFY(!shell.close());
            QCOMPARE(retries, 2);
            QCOMPARE(closes, 1);
            QVERIFY(shell.isVisible());
            shell.allowClose();
            QVERIFY(!shell.isVisible());
        }
    }

    void close_requestsOnceAndWaitsForPermission() {
        int requests = 0;
        DesktopShell shell({}, [&] { ++requests; });
        shell.mount(DesktopShell::Section::Home, "首页", std::make_unique<QWidget>());
        shell.show();
        QVERIFY(!shell.close());
        QVERIFY(!shell.close());
        QCOMPARE(requests, 1);
        QVERIFY(shell.isVisible());
        int retry = 0;
        shell.setCloseRetry([&] { ++retry; });
        QVERIFY(!shell.close());
        QCOMPARE(requests, 1);
        QCOMPARE(retry, 1);
        shell.allowClose();
        QVERIFY(!shell.isVisible());
    }
};

QTEST_MAIN(DesktopShellTests)
#include "desktop-shell.unit-tests.moc"
