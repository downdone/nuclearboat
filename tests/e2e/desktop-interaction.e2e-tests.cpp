// E2E-16 · D01.4　固定协议替身验证整窗，再给同一套 M11 页面注入尚未接入的动作。
// 只观察 Qt 界面、意图与受控回执。原生跨屏须显式开启，截图另见 desktop-connection-recovery.md。
#define QTEST_THROW_ON_FAIL
#include "../support/desktop-protocol-double.hpp"
#include "../support/desktop-screenshot.hpp"
#include "desktop-binding.hpp"

#include <QAbstractButton>
#include <QAbstractItemDelegate>
#include <QAccessible>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTreeView>
#include <QWindow>
#include <QtTest/QTest>

#include <cstdint>
#include <string>
#include <utility>
#include <variant>

using namespace nuclearboat;
using namespace nuclearboat::bootstrap;
using namespace nuclearboat::ui::presentation;

namespace {
constexpr std::uint64_t target = 0x100000015ULL;
constexpr std::uint64_t selected = 21;

void sizes() {
    QTest::addColumn<QSize>("size");
    QTest::newRow("default") << QSize(996, 662);
    QTest::newRow("narrow") << QSize(660, 480);
}

QAbstractButton* button(QWidget* root, const QString& name) {
    for (auto* item : root->findChildren<QAbstractButton*>()) {
        if (item->isVisible() && item->accessibleName() == name) {
            return item;
        }
    }
    return nullptr;
}

QModelIndex node(QTreeView* tree, int row, int column) {
    auto* model = tree->model();
    return model->index(row, column, model->index(0, 0));
}

// 点击由顶层窗口命中目标，避免直接发给子控件掩盖遮挡或跨屏坐标偏移。
void click(QWidget* widget, const QPoint& point) {
    auto* window = widget->window();
    const auto client = widget->mapTo(window, point);
    QVERIFY(window->rect().contains(client));
    QCOMPARE(window->childAt(client), widget);
    QTest::mouseClick(window->windowHandle(), Qt::LeftButton, {}, client);
}

// Windows 的 QWidget 可在首帧和顶层焦点交付前报告 isActiveWindow。
// 等待完整的快捷键上下文，避免向上一窗口发键或让待处理的激活事件关闭新菜单。
void waitForInputWindow(QWidget* window) {
    QTRY_VERIFY(window->windowHandle() && window->windowHandle()->isExposed());
    QTRY_COMPARE(QApplication::activeWindow(), window);
    QTRY_COMPARE(QGuiApplication::focusWindow(), window->windowHandle());
    QTRY_COMPARE(QGuiApplication::applicationState(), Qt::ApplicationActive);
}

struct Home final : QObject {
    CatalogView state;
    QStringList actions;
    int detailsOpened{};
    int paints{};
    ViewState view{[] {}};
    QWidget* window = view.window();

    explicit Home(QSize size) {
        state.available = state.canTestSingle = state.canToggleConnection = state.canTestAll = true;
        state.groups = {{7, "Pacific", 91, "2026-10-17 21:33:10"}};
        state.selected = selected;
        state.nodes = {{target, "Bravo", "VLESS / UDP", false, 7, "29 ms"},
                       {selected, std::string(96, 'C'), "HTTP", true, 7, "31 ms"},
                       {22, "Alpha", "HTTP", false, 7, "32 ms"}};
        for (std::uint64_t i = 23; i < 50; ++i) {
            state.nodes.push_back({i, "D" + std::to_string(i), "HTTP", false, 7});
        }
        CatalogActions callbacks;
        callbacks.select = [this](auto id) { actions << QString("select %1").arg(id); };
        callbacks.testLatency = [this](auto id) { actions << QString("measure %1").arg(id); };
        callbacks.favorite = [this](auto id, bool) { actions << QString("favorite %1").arg(id); };
        callbacks.toggleConnection = [this] { actions << "toggle"; };
        callbacks.testAll = [this] { actions << "testAll"; };
        callbacks.preview = [this](auto) { actions << "preview"; };
        callbacks.confirm = [this] { actions << "confirm"; };
        callbacks.discard = [this] { actions << "discard"; };
        view.bindCatalog(std::move(callbacks));
        view.setDisconnectedConfirmed(true);
        view.presentCatalog(state);
        window->resize(size);
        qApp->installEventFilter(this);
        view.show();
        waitForInputWindow(window);
        QCOMPARE(window->size(), size);
        QVERIFY(tree() && tree()->isVisible());
        qInfo() << QApplication::platformName() << size << "dpr" << window->devicePixelRatioF()
                << "screens" << QGuiApplication::screens().size()
                << QGuiApplication::applicationState() << "exposed"
                << window->windowHandle()->isExposed() << "active"
                << (QApplication::activeWindow() == window) << "focus"
                << (QGuiApplication::focusWindow() == window->windowHandle());
    }

    QTreeView* tree() const {
        auto* stack = window->findChild<QStackedWidget*>();
        return stack->currentWidget()->findChild<QTreeView*>("nodeList");
    }

    bool eventFilter(QObject* object, QEvent* event) override {
        if (event->type() == QEvent::Paint && object == window) {
            ++paints;
        }
        if (event->type() == QEvent::Show && object->objectName() == "nodeDetails" &&
            object->parent() == window) {
            ++detailsOpened;
        }
        return false;
    }
};

// 用整窗所装配的委托绘制同一单元格，与本机字体按 14/11 逻辑像素绘制的参照文字逐像素比较。
void verifyText(QTreeView* tree, QModelIndex index, const QString& title, const QString& detail) {
    QStyleOptionViewItem option;
    option.initFrom(tree);
    option.rect = tree->visualRect(index);
    option.rect.moveTo(0, 0);
    const auto dpr = tree->devicePixelRatioF();
    QImage image(option.rect.size() * dpr, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setFont(tree->font());
        tree->itemDelegateForIndex(index)->paint(&painter, option, index);
    }
    QImage expected = image;
    QPainter reference(&expected);
    const int width = option.rect.width() - 90;
    reference.fillRect(40, 3, width + 1, 31, QColor("#1a1c20"));
    auto line = [&](int top, int height, int px, QColor color, const QString& text) {
        auto font = tree->font();
        font.setPixelSize(px);
        reference.setFont(font);
        reference.setPen(color);
        QVERIFY(reference.fontMetrics().horizontalAdvance(text) <= width);
        reference.drawText(QRect(41, top, width, height),
                           Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, text);
    };
    line(3, 17, 14, QColor("#edeff2"), title);
    line(20, 14, 11, QColor("#9ba4b1"), detail);
    reference.end();
    QCOMPARE(image, expected);
}

void verifyDensity(Home& home) {
    auto* tree = home.tree();
    auto* viewport = tree->viewport();
    const auto first = tree->visualRect(node(tree, 0, 0));
    QCOMPARE(first.height(), 38);
    const int top = viewport->mapTo(home.window, first.topLeft()).y();
    QCOMPARE(top, 262);
    int complete = 0;
    for (int i = 0; i < tree->model()->rowCount(node(tree, 0, 0).parent()); ++i) {
        const auto row = tree->visualRect(node(tree, i, 0));
        QCOMPARE(row.height(), 38);
        complete += viewport->rect().contains(row);
    }
    if (home.window->size() == QSize(996, 662)) {
        QCOMPARE(complete, 10);
    }
    verifyText(tree, node(tree, 0, 0).parent(), "Pacific", "2026-10-17 21:33:10");
    verifyText(tree, node(tree, 0, 0), "Bravo", "VLESS / UDP");
    qInfo() << "firstY" << top << "complete" << complete << "row 38 fonts 14/11";
}

void verifyFocus(QTreeView* tree, const QModelIndex& cell, const char* action) {
    QTRY_VERIFY(tree->hasFocus());
    QCOMPARE(tree->currentIndex(), cell);
    auto* accessible = QAccessible::queryAccessibleInterface(tree);
    QVERIFY(accessible && accessible->tableInterface());
    auto* item = accessible->tableInterface()->cellAt(cell.row() + 1, cell.column());
    QVERIFY(item && item->isValid() && !item->state().disabled);
    QCOMPARE(accessible->focusChild(), item);
    QVERIFY(item->state().focused && !item->state().offscreen);
    QCOMPARE(bool(item->state().selected), cell.data(Qt::CheckStateRole).toInt() == Qt::Checked);
    qInfo() << action << "focus" << cell.data(Qt::UserRole).toULongLong() << cell.column()
            << "selected" << bool(item->state().selected) << "rect" << item->rect();
}

// 只抓取固定样例窗口本身。按平台、设备像素比和客户区隔离并行的 CTest 结果。
// 保留原始设备像素，读回核对尺寸和内容，避免写入失败时沿用上次结果。
QImage capture(QWidget* widget, const QSize& client, const QString& state) {
    QCoreApplication::processEvents();
    QVERIFY(widget->isVisible());
    const auto dpr = widget->devicePixelRatioF();
    const auto path = QApplication::platformName() + QString("/%1/%2x%3/%4.png")
                                                         .arg(qRound(dpr * 100))
                                                         .arg(client.width())
                                                         .arg(client.height())
                                                         .arg(state);
    const auto image = widget->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    QVERIFY(!image.isNull());
    QCOMPARE(image.size(), widget->size() * dpr);
    QVERIFY2(tests::recordScreenshot(path, image), qPrintable(path));
    qInfo() << "screenshot" << state << client << dpr << image.size();
    return image;
}

void verifyReturn(QWidget* expected) {
    auto* window = expected->window();
    QTRY_VERIFY(!QApplication::activeModalWidget());
    // offscreen 无窗口管理器，关闭活动模态后可能没有任何活动窗。先验证应用已恢复
    // 触发项，再只激活所属顶层窗。Windows 必须自行恢复，任何平台均不代设控件焦点。
    QTRY_COMPARE_WITH_TIMEOUT(window->focusWidget(), expected, 1000);
    if (QApplication::platformName() == "offscreen" && !QApplication::activeWindow()) {
        window->activateWindow();
    }
    waitForInputWindow(window);
    QTRY_VERIFY(expected->hasFocus());
}

void activateCell(Home& home, int row, int column, Qt::Key key = Qt::Key_unknown) {
    auto* tree = home.tree();
    const auto cell = node(tree, row, column);
    QCOMPARE(cell.data(Qt::UserRole).toULongLong(), target);
    const auto rect = tree->visualRect(cell);
    QVERIFY(tree->viewport()->rect().contains(rect));
    QCOMPARE(tree->indexAt(rect.center()), cell);
    const auto before = home.actions.size();
    const auto opened = home.detailsOpened;
    if (key == Qt::Key_unknown) {
        click(tree->viewport(), rect.center());
    } else {
        QVERIFY(tree->hasFocus());
        QCOMPARE(tree->currentIndex(), cell);
        QTest::keyClick(tree, key);
    }
    if (column == 2) {
        QTRY_COMPARE(home.detailsOpened, opened + 1);
        QCOMPARE(home.actions.size(), before);
        auto* dialog = QApplication::activeModalWidget();
        QVERIFY(dialog && dialog->objectName() == "nodeDetails");
        QTRY_VERIFY(dialog->isActiveWindow());
        QPointer<QWidget> pendingDialog = dialog;
        auto* label = dialog->findChild<QLabel*>("detailName");
        const auto values = dialog->findChildren<QLabel*>("detailValue");
        QVERIFY(label && label->text() == "Bravo" && values.size() == 5);
        QCOMPARE(values[1]->text(), "VLESS / UDP");
        // 详情是本地页面。额外按一次收藏，通过独立回调核实打开的是目标 ID。
        if (key == Qt::Key_Return) {
            auto* favorite = button(dialog, "收藏");
            QVERIFY(favorite);
            QTest::mouseClick(favorite, Qt::LeftButton);
            QCOMPARE(home.actions.mid(before), QStringList{QString("favorite %1").arg(target)});
        } else {
            QTest::keyClick(dialog, Qt::Key_Escape);
            QCOMPARE(home.actions.size(), before);
        }
        verifyReturn(tree);
        // WA_DeleteOnClose 的延迟销毁会在下一轮分派时收回弹出菜单的输入抓取。
        // 返回原格后，等本次详情对象销毁完毕再发下一次鼠标操作。
        QTRY_VERIFY(pendingDialog.isNull());
    } else {
        QCOMPARE(home.detailsOpened, opened);
        const QString expected = column == 0 ? "select %1" : "measure %1";
        QCOMPARE(home.actions.mid(before), QStringList{expected.arg(target)});
    }
    verifyFocus(tree, cell,
                key == Qt::Key_unknown  ? "click"
                : key == Qt::Key_Return ? "Enter"
                                        : "Space");
    qInfo() << "actions" << home.actions.mid(before) << "details" << home.detailsOpened - opened;
}

void clickColumns(Home& home, int row) {
    auto* tree = home.tree();
    for (int column = 0; column < 3; ++column) {
        const auto cell = node(tree, row, column);
        if (column) {
            const auto previous = tree->visualRect(cell.siblingAtColumn(column - 1));
            QCOMPARE(previous.right() + 1, tree->visualRect(cell).left());
        }
        activateCell(home, row, column);
    }
}

void verifyConnection(Home& home) {
    home.view.setDisconnectedConfirmed(false);
    home.state.connection = ActiveConnectionDetailsView{"Bravo", "代理", "00:01"};
    home.view.presentCatalog(home.state);
    auto* controls = home.window->findChild<QWidget*>("connectionControls");
    QVERIFY(controls);
    auto* name = button(controls, QString::fromStdString(home.state.nodes[1].name));
    auto* power = button(controls, "连接");
    QVERIFY(name && name->isEnabled() && power && power->isEnabled() && power->isChecked());
    QCOMPARE(controls->height(), 114);
    const auto tail = power->geometry();
    QCOMPARE(tail, QRect(controls->width() - 51, 7, 40, 24));
    QCOMPARE(name->geometry(), QRect(0, 0, tail.left(), 38));
    QCOMPARE(controls->childAt(tail.left() - 1, 19), name);
    QCOMPARE(controls->childAt(tail.left(), 19), power);
    const auto before = home.actions.size();
    name->setFocus();
    QTRY_VERIFY(name->hasFocus());
    auto* accessible = QAccessible::queryAccessibleInterface(power);
    QVERIFY(accessible && accessible->state().checked);
    QTest::keyClick(name, Qt::Key_Tab);
    QVERIFY(power->hasFocus() && accessible->state().focused);
    QTest::keyClick(power, Qt::Key_Backtab, Qt::ShiftModifier);
    QVERIFY(name->hasFocus());
    click(name, name->rect().center());
    auto* dialog = QApplication::activeModalWidget();
    QVERIFY(dialog && dialog->objectName() == "connectionDetails");
    QTRY_VERIFY(dialog->isActiveWindow());
    QTest::keyClick(dialog, Qt::Key_Escape);
    verifyReturn(name);
    QCOMPARE(home.actions.size(), before);
    click(power, power->rect().center());
    QVERIFY(power->hasFocus() && accessible->state().checked);
    QCOMPARE(home.actions.mid(before), QStringList{"toggle"});
    home.state.canToggleConnection = false;
    home.view.presentCatalog(home.state);
    QVERIFY(name->hasFocus() && !power->isEnabled());
    qInfo() << "connection name" << name->geometry() << "tail" << tail
            << "Tab switch Shift+Tab name Esc name toggle 1 revoked focus name";
    home.state.connection.reset();
    home.state.canToggleConnection = true;
    home.view.presentCatalog(home.state);
    home.view.setDisconnectedConfirmed(true);
}
} // namespace

class DesktopInteraction final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QApplication::setQuitOnLastWindowClosed(false); }

    void protocolRejection_data() { sizes(); }
    void protocolRejection() {
        QFETCH(QSize, size);
        tests::DesktopProtocolDouble ports;
        auto& snapshot = ports.snapshot;
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = contract::CatalogRevision{9};
        snapshot.runtimeRevision = contract::RuntimeRevision{4};
        snapshot.nodeGroups = {{contract::GroupId{7},
                                "Pacific",
                                {{contract::NodeId{target}, "Bravo", "HTTP", false},
                                 {contract::NodeId{selected}, "Charlie", "HTTP", false}}}};
        snapshot.selectedNodeId = contract::NodeId{selected};
        foundation::DiagnosticBuffer log(1);
        int closed = 0;
        {
            DesktopBinding binding(
                {ports, ports, ports}, log, [](DesktopLifecycle::Task ready) { ready(); },
                [&] { ++closed; });
            auto* window = binding.window();
            window->resize(size);
            binding.show();
            QTRY_VERIFY(binding.synchronized());
            waitForInputWindow(window);
            auto* tree = window->findChild<QTreeView*>("nodeList");
            auto* feedback = window->findChild<QLabel*>("catalogFeedback");
            QVERIFY(tree && feedback && !feedback->isVisible());
            const auto first = node(tree, 0, 0);
            tree->setFocus();
            tree->setCurrentIndex(first);
            QTest::keyClick(tree, Qt::Key_Return);
            QCOMPARE(ports.writes, 1);
            const auto* command = std::get_if<contract::SelectNode>(&ports.payload);
            QVERIFY(command && ports.receipt);
            QCOMPARE(command->nodeId.value, target);
            ports.receipt({snapshot.sdkInstanceId, ports.submitted,
                           contract::PublicError{"REQUEST.BUSY", "catalog", true, "retry",
                                                 contract::OperationId{8}}});
            QTRY_VERIFY(feedback->isVisible());
            QCOMPARE(feedback->text(), "目录繁忙，请稍后重试");
            QVERIFY(!QApplication::activeModalWidget() && tree->isVisible() && tree->hasFocus());
            QCOMPARE(tree, window->findChild<QTreeView*>("nodeList"));
            QCOMPARE(tree->currentIndex().data(Qt::UserRole).toULongLong(), target);
            QCOMPARE(first.data(Qt::CheckStateRole).toInt(), int(Qt::Unchecked));
            QCOMPARE(node(tree, 1, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            capture(window, size, "08-inline-error");
            qInfo() << "M25 request" << ports.submitted.value << "select" << target
                    << "REQUEST.BUSY focus" << tree->currentIndex().column() << "writes"
                    << ports.writes;
            QVERIFY(!window->close());
            QTRY_COMPARE(closed, 1);
        }
        QCOMPARE(ports.snapshots, 1);
        QCOMPARE(ports.subscriptions, 1);
        QCOMPARE(ports.released, 1);
        QCOMPARE(ports.writes, 1);
    }

    void visualStates_data() { sizes(); }
    void visualStates() {
        QFETCH(QSize, size);
        Home home(size);
        home.state.routingAvailable = true;
        home.state.routing.showLayout = true;
        home.state.routing.choices = {{"配置", true, true}, {"代理"}, {"直连"}, {"场景"}};
        home.state.routing.groupsAvailable = true;
        home.state.routing.fallback = false;
        home.state.groups[0].name = "Pacific Network";
        home.state.nodes = {{selected, "日本 东京专线 01", "VLESS / UDP", false, 7, "29 ms", "JP"},
                            {target, "日本 大阪专线 02", "HTTP", false, 7, "37 ms", "JP"},
                            {22, "香港 BGP 中转 01", "SHADOWSOCKS / UDP", false, 7, "15 ms", "HK"},
                            {23, "香港 BGP 中转 02", "VLESS / UDP", false, 7, "26 ms", "HK"},
                            {24, "新加坡 BGP 中转 01", "HTTP", false, 7, "61 ms", "SG"},
                            {25, "新加坡 BGP 中转 02", "VLESS / UDP", false, 7, "56 ms", "SG"},
                            {26, "美国 BGP 中转 01", "HTTP", false, 7, "超时", "US"},
                            {27, "美国 洛杉矶专线 02", "VLESS / UDP", false, 7, "145 ms", "US"},
                            {28, "德国 法兰克福 01", "VLESS / UDP", false, 7, "168 ms", "DE"},
                            {29, "英国 伦敦专线 01", "HTTP", false, 7, "214 ms", "UK"},
                            {30, "法国 巴黎专线 01", "HTTP", false, 7, "202 ms", "FR"}};
        home.view.presentCatalog(home.state);
        auto* tree = home.tree();
        auto* power = button(home.window, "连接");
        QVERIFY(tree && power && !power->isChecked());
        const auto group = node(tree, 0, 0).parent();
        capture(home.window, size, "16-home");
        // 真实窗口命中测试仍走普通点击。编辑期间批选不能替换连接目标。
        auto* more = button(home.window, "更多");
        QVERIFY(more);
        click(more, more->rect().center());
        QTRY_VERIFY(QApplication::activePopupWidget());
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QVERIFY(menu);
        QAction* edit = nullptr;
        for (auto* action : menu->actions())
            if (action->text() == "编辑节点列表")
                edit = action;
        QVERIFY(edit && edit->isEnabled());
        QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(edit).center());
        QTRY_VERIFY(button(home.window, "完成"));
        waitForInputWindow(home.window);
        capture(home.window, size, "18-editing");
        click(tree->viewport(), tree->visualRect(node(tree, 1, 0)).center());
        click(tree->viewport(), tree->visualRect(node(tree, 3, 0)).center());
        QCOMPARE(group.data(Qt::CheckStateRole).toInt(), int(Qt::PartiallyChecked));
        QVERIFY(home.actions.isEmpty());
        capture(home.window, size, "19-marked");
        auto* finish = button(home.window, "完成");
        QVERIFY(finish);
        click(finish, finish->rect().center());
        QCOMPARE(node(tree, 0, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        click(tree->viewport(), tree->visualRect(node(tree, 1, 0)).center());
        QCOMPARE(home.actions, QStringList{QString("select %1").arg(target)});
        home.actions.clear();
        home.state.selected = target;
        home.view.presentCatalog(home.state);
        QCOMPARE(node(tree, 1, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        capture(home.window, size, "20-selected");
        home.state.selected = selected;
        home.view.presentCatalog(home.state);
        tree->setFocus();
        QTest::keyClick(tree, Qt::Key_Home);
        tree->setCurrentIndex(node(tree, 1, 0));
        const QStringList states{"01-name", "02-latency", "03-details"};
        QImage last;
        for (int column = 0; column < 3; ++column) {
            if (column) {
                QTest::keyClick(tree, Qt::Key_Tab);
            }
            const auto cell = node(tree, 1, column);
            verifyFocus(tree, cell, "screenshot");
            QCOMPARE(cell.data(Qt::UserRole).toULongLong(), target);
            QCOMPARE(node(tree, 0, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
            const auto image = capture(home.window, size, states[column]);
            // 焦点所在单元格应出现蓝色描边，不能仅凭模型中的 currentIndex 通过。
            auto rect = tree->visualRect(cell);
            rect.moveTopLeft(tree->viewport()->mapTo(home.window, rect.topLeft()));
            const auto dpr = home.window->devicePixelRatioF();
            const QRect pixels(rect.topLeft() * dpr, rect.size() * dpr);
            QVERIFY(image.rect().contains(pixels));
            int border = 0;
            for (int y = pixels.top(); y <= pixels.bottom(); ++y) {
                for (int x = pixels.left(); x <= pixels.right(); ++x) {
                    border += image.pixel(x, y) == qRgb(0x72, 0xb1, 0xfc);
                }
            }
            QVERIFY(border > rect.width() / 2);
            QVERIFY(image != last);
            last = image;
        }
        tree->setCurrentIndex(group);
        QTest::keyClick(tree, Qt::Key_Return);
        QVERIFY(!tree->isExpanded(group));
        const auto closed = capture(home.window, size, "04-collapsed");
        QTest::keyClick(tree, Qt::Key_Space);
        QVERIFY(tree->isExpanded(group));
        QVERIFY(capture(home.window, size, "05-expanded") != closed);

        home.view.setDisconnectedConfirmed(false);
        home.state.connection =
            ActiveConnectionDetailsView{home.state.nodes[1].name, "配置", "00:12"};
        home.view.presentCatalog(home.state);
        power = button(home.window, "连接");
        QVERIFY(power && power->isEnabled() && power->isChecked());
        power->setFocus();
        QTRY_VERIFY(power->hasFocus());
        QCOMPARE(node(home.tree(), 0, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        capture(home.window, size, "06-connected");
        auto* name = button(home.window, QString::fromStdString(home.state.nodes[0].name));
        QVERIFY(name && name->isEnabled());
        click(name, name->rect().center());
        auto* dialog = QApplication::activeModalWidget();
        QVERIFY(dialog && dialog->objectName() == "connectionDetails");
        QTRY_VERIFY(dialog->isActiveWindow());
        auto* facts = dialog->findChild<QLabel*>();
        QVERIFY(facts &&
                facts->text().contains("所选节点　日本 东京专线 01\n实际出口　日本 大阪专线 02"));
        capture(dialog, size, "07-connection-details");
        QTest::keyClick(dialog, Qt::Key_Escape);
        verifyReturn(name);
        auto* route = button(home.window, "全局路由");
        QVERIFY(route && route->isEnabled());
        click(route, route->rect().center());
        auto* modes = home.window->findChild<QTreeView*>("routingActions");
        QVERIFY(modes && modes->isVisible());
        QCOMPARE(modes->model()->rowCount(), 7);
        capture(home.window, size, "17-routing");
        auto* back = button(home.window, "返回");
        QVERIFY(back);
        click(back, back->rect().center());
        QTRY_VERIFY(button(home.window, "全局路由") && button(home.window, "全局路由")->hasFocus());
        QVERIFY(home.actions.isEmpty());
    }

    void pageStates_data() { sizes(); }
    void pageStates() {
        QFETCH(QSize, size);
        Home home(size);
        auto* window = home.window;
        auto* title = window->findChild<QLabel*>("pageTitle");
        auto* stack = window->findChild<QStackedWidget*>();
        auto* side = window->findChild<QWidget*>("sidebar");
        QVERIFY(title && stack && side);
        home.state = {};
        home.state.available = true;
        home.view.presentCatalog(home.state);
        // 从真实导航切换，必须先核对标题、侧栏和正文都已归属新页，避免留存上一帧。
        const QStringList names{"首页", "配置", "数据", "设置"};
        const QStringList files{"12-empty", "09-config", "10-data", "11-settings"};
        QImage previous;
        for (int i : {1, 2, 3, 0}) {
            QTest::keyClick(window, Qt::Key(Qt::Key_1 + i), Qt::AltModifier);
            auto* entry = button(side, names[i]);
            QVERIFY(entry && entry->isChecked());
            QCOMPARE(title->accessibleName(), i ? names[i] : QStringLiteral("nuclearboat"));
            QCOMPARE(stack->count(), 1);
            QVERIFY(stack->currentWidget()->isVisible());
            const auto image = capture(window, size, files[i]);
            QVERIFY(previous != image);
            previous = image;
        }
        QVERIFY(!home.tree());
        QTest::keyClick(window, Qt::Key_N, Qt::AltModifier);
        QCOMPARE(title->accessibleName(), "添加节点");
        auto* editor = stack->currentWidget();
        auto* type = editor->findChild<QComboBox*>("nodeType");
        auto* address = editor->findChild<QLineEdit*>("subscriptionAddress");
        auto* host = editor->findChild<QLineEdit*>("httpServer");
        auto* port = editor->findChild<QLineEdit*>("httpPort");
        auto* remark = editor->findChild<QLineEdit*>("httpRemark");
        auto* save = button(window, "保存");
        QVERIFY(type && address && host && port && remark && save);
        QCOMPARE(type->currentText(), "Subscribe");
        QVERIFY(address->isVisible() && !save->isEnabled());
        const auto subscribe = capture(window, size, "13-subscribe");
        type->setCurrentText("HTTP");
        host->setText("proxy.example");
        port->setText("8080");
        auto* account = editor->findChild<QLineEdit*>("httpUsername");
        auto* secret = editor->findChild<QLineEdit*>("httpPassword");
        QVERIFY(account && secret && account->isVisible() && secret->isVisible());
        account->setText("demo");
        secret->setText("example123");
        QCOMPARE(secret->echoMode(), QLineEdit::Password);
        QVERIFY(secret->displayText() != secret->text());
        remark->setText("东京 01");
        QVERIFY(!address->isVisible() && host->isVisible() && port->isVisible() &&
                save->isEnabled());
        QVERIFY(capture(window, size, "14-http") != subscribe);
        click(save, save->rect().center());
        QCOMPARE(home.actions, QStringList{"preview"});
        QVERIFY(account->text().isEmpty() && secret->text().isEmpty());
        home.state.previewName = "东京 01";
        home.view.presentCatalog(home.state);
        auto* dialog = QApplication::activeModalWidget();
        QVERIFY(dialog && dialog->objectName() == "httpPreview");
        waitForInputWindow(dialog);
        capture(dialog, size, "15-preview");
        QTest::keyClick(dialog, Qt::Key_Escape);
        verifyReturn(save);
        QCOMPARE(home.actions, (QStringList{"preview", "discard"}));
        QCOMPARE(stack->currentWidget(), editor);
        QCOMPARE(remark->text(), "东京 01");
    }

    void threeColumns_data() { sizes(); }
    void threeColumns() {
        QFETCH(QSize, size);
        Home home(size);
        verifyDensity(home);
        auto* tree = home.tree();
        auto* accessible = QAccessible::queryAccessibleInterface(tree);
        QVERIFY(accessible);
        auto* table = accessible->tableInterface();
        QVERIFY(table && table->cellAt(0, 0) && table->cellAt(2, 0));
        QVERIFY(table->cellAt(0, 0)->state().expanded && !table->cellAt(0, 0)->state().selected);
        QVERIFY(table->cellAt(2, 0)->state().selected && !table->cellAt(2, 0)->state().expandable);
        tree->setFocus();
        tree->setCurrentIndex(node(tree, 0, 0).parent());
        QSignalSpy collapsed(tree, &QTreeView::collapsed);
        QSignalSpy expanded(tree, &QTreeView::expanded);
        QTest::keyClick(tree, Qt::Key_Return);
        QCOMPARE(collapsed.size(), 1);
        QVERIFY(table->cellAt(0, 0)->state().collapsed);
        QTest::keyClick(tree, Qt::Key_Space);
        QCOMPARE(expanded.size(), 1);
        QVERIFY(table->cellAt(0, 0)->state().expanded && table->cellAt(2, 0)->state().selected);
        QVERIFY(home.actions.isEmpty());
        qInfo() << "Enter collapsed" << collapsed.size() << "Space expanded" << expanded.size()
                << "selected" << node(tree, 1, 0).data(Qt::UserRole).toULongLong();
        for (int row : {0, 1}) {
            if (row) {
                auto* sort = button(home.window, "排序");
                QVERIFY(sort);
                QSignalSpy sorted(sort, &QAbstractButton::clicked);
                click(sort, sort->rect().center());
                QCOMPARE(sorted.size(), 1);
                auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                QVERIFY(menu);
                const auto order = menu->actions();
                QVERIFY(order.size() >= 2 && order[1]->text() == "名称排序");
                QTest::mouseClick(menu, Qt::LeftButton, {},
                                  menu->actionGeometry(order[1]).center());
                QTRY_VERIFY(home.window->isActiveWindow() && !QApplication::activePopupWidget());
                QCOMPARE(tree->currentIndex(), node(tree, row, 2));
                QCOMPARE(node(tree, 0, 0).data().toString(), "Alpha");
            }
            clickColumns(home, row);
            const auto count = home.actions.size();
            const auto opened = home.detailsOpened;
            QTest::keyClick(tree, Qt::Key_Down);
            verifyFocus(tree, node(tree, row + 1, 2), "Down");
            QTest::keyClick(tree, Qt::Key_Up);
            verifyFocus(tree, node(tree, row, 2), "Up");
            QCOMPARE(home.actions.size(), count);
            QCOMPARE(home.detailsOpened, opened);
            // 正反穿过整行，从相邻行进入首尾项。分组的禁用列也必须跳过。
            QTest::keyClick(tree, Qt::Key_Tab);
            verifyFocus(tree, node(tree, row + 1, 0), "Tab");
            for (int column = 2; column >= 0; --column) {
                QTest::keyClick(tree, Qt::Key_Backtab, Qt::ShiftModifier);
                verifyFocus(tree, node(tree, row, column), "Shift+Tab");
                activateCell(home, row, column, Qt::Key_Space);
            }
            QTest::keyClick(tree, Qt::Key_Backtab, Qt::ShiftModifier);
            QCOMPARE(tree->currentIndex(), row ? node(tree, 0, 2) : node(tree, 0, 0).parent());
            for (int column = 0; column < 3; ++column) {
                QTest::keyClick(tree, Qt::Key_Tab);
                verifyFocus(tree, node(tree, row, column), "Tab");
                activateCell(home, row, column, Qt::Key_Return);
            }
            QCOMPARE(node(tree, row + 1, 0).data(Qt::CheckStateRole).toInt(), int(Qt::Checked));
        }
        QCOMPARE(home.actions.size(), 14);
        QCOMPARE(home.detailsOpened, 6);
        verifyConnection(home);
    }

    void shortcuts_data() { sizes(); }
    void shortcuts() {
        QFETCH(QSize, size);
        Home home(size);
        auto* window = home.window;
        auto* stack = window->findChild<QStackedWidget*>();
        auto* title = window->findChild<QLabel*>("pageTitle");
        auto* side = window->findChild<QWidget*>("sidebar");
        QVERIFY(stack && title && side);
        const QStringList names{"首页", "配置", "数据", "设置"};
        for (int i : {1, 2, 3, 0}) {
            auto* item = button(side, names[i]);
            QVERIFY(item);
            QSignalSpy clicked(item, &QAbstractButton::clicked);
            QSignalSpy removed(stack, &QStackedWidget::widgetRemoved);
            QTest::keyClick(window, Qt::Key(Qt::Key_1 + i), Qt::AltModifier);
            QCOMPARE(clicked.size(), 1);
            QCOMPARE(removed.size(), 1);
            QCOMPARE(stack->count(), 1);
            QVERIFY(item->isChecked() && window->focusWidget());
            QCOMPARE(title->accessibleName(), i ? names[i] : QStringLiteral("nuclearboat"));
            qInfo() << "Alt" << i + 1 << "navigation" << clicked.size() << "focus"
                    << window->focusWidget()->accessibleName();
        }
        auto* tree = home.tree();
        auto* power = button(window, "连接");
        auto* all = button(window, "连通性测试");
        auto* add = button(window, "添加节点");
        auto* search = stack->currentWidget()->findChild<QLineEdit*>("nodeSearch");
        QVERIFY(tree && power && all && add && search);
        tree->setFocus();
        tree->setCurrentIndex(node(tree, 0, 0));
        QTest::keyClick(tree, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(home.actions, QStringList{"toggle"});
        QVERIFY(!power->isChecked());
        QTest::keyClick(tree, Qt::Key_T, Qt::AltModifier);
        QCOMPARE(home.actions, (QStringList{"toggle", "testAll"}));
        click(all, all->rect().center());
        QCOMPARE(home.actions, (QStringList{"toggle", "testAll", "testAll"}));
        qInfo() << "Ctrl+Enter Alt+T click" << home.actions << "checked" << power->isChecked();
        home.actions.clear();

        // 详情上方保留已授权的首页。窗口分发和直接激活均不得越过模态。
        click(tree->viewport(), tree->visualRect(node(tree, 0, 2)).center());
        auto* dialog = QApplication::activeModalWidget();
        QVERIFY(dialog && dialog->objectName() == "nodeDetails");
        QTRY_VERIFY(dialog->isActiveWindow());
        auto* favorite = button(dialog, "收藏");
        QVERIFY(favorite);
        favorite->setFocus();
        QSignalSpy navigation(stack, &QStackedWidget::widgetRemoved);
        QTest::keyClick(favorite, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyClick(favorite, Qt::Key_F, Qt::ControlModifier);
        for (auto key : {Qt::Key_N, Qt::Key_T, Qt::Key_1, Qt::Key_2, Qt::Key_3, Qt::Key_4}) {
            QTest::keyClick(favorite, key, Qt::AltModifier);
        }
        power->click();
        all->click();
        add->click();
        QCOMPARE(QApplication::activeModalWidget(), dialog);
        QVERIFY(favorite->hasFocus() && !search->isVisible());
        QCOMPARE(navigation.size(), 0);
        QVERIFY(home.actions.isEmpty());
        QTest::keyClick(favorite, Qt::Key_Escape);
        verifyReturn(tree);
        verifyFocus(tree, node(tree, 0, 2), "Esc");

        home.state.busy = true;
        home.view.presentCatalog(home.state);
        QVERIFY(!power->isEnabled() && !all->isEnabled() && !add->isEnabled());
        QTest::keyClick(tree, Qt::Key_Return, Qt::ControlModifier);
        QTest::keyClick(tree, Qt::Key_T, Qt::AltModifier);
        QTest::keyClick(tree, Qt::Key_N, Qt::AltModifier);
        for (auto* disabled : {power, all, add}) {
            click(disabled, disabled->rect().center());
        }
        QVERIFY(!node(tree, 1, 0).flags().testFlag(Qt::ItemIsEnabled));
        QVERIFY(!node(tree, 1, 1).flags().testFlag(Qt::ItemIsEnabled));
        QTest::keyClick(tree, Qt::Key_Tab);
        verifyFocus(tree, node(tree, 1, 2), "Tab skip disabled");
        QTest::keyClick(tree, Qt::Key_Backtab, Qt::ShiftModifier);
        verifyFocus(tree, node(tree, 0, 2), "Shift+Tab skip disabled");
        QCOMPARE(navigation.size(), 0);
        QCOMPARE(home.detailsOpened, 1);
        QVERIFY(home.actions.isEmpty());
        qInfo() << "modal and disabled background actions" << home.actions.size();
    }

    void escapeOneLayer_data() { sizes(); }
    void escapeOneLayer() {
        QFETCH(QSize, size);
        Home home(size);
        auto* window = home.window;
        auto* title = window->findChild<QLabel*>("pageTitle");
        auto* stack = window->findChild<QStackedWidget*>();
        auto* add = button(window, "添加节点");
        auto* search = window->findChild<QLineEdit*>("nodeSearch");
        QVERIFY(title && stack && add && search);
        QSignalSpy additions(add, &QAbstractButton::clicked);
        QSignalSpy focus(qApp, &QApplication::focusChanged);
        QTest::keyClick(window, Qt::Key_F, Qt::ControlModifier);
        QVERIFY(search->isVisible() && search->hasFocus());
        QCOMPARE(focus.size(), 1);
        QTest::keyClicks(search, "HTTP");
        auto* tree = home.tree();
        const auto anchor = node(tree, 14, 2);
        const auto id = anchor.data(Qt::UserRole).toULongLong();
        tree->setFocus();
        tree->setCurrentIndex(anchor);
        tree->scrollTo(anchor, QAbstractItemView::PositionAtCenter);
        const auto offset = tree->visualRect(anchor).top();
        QVERIFY(id && offset > 0);
        QTest::keyClick(tree, Qt::Key_N, Qt::AltModifier);
        QCOMPARE(additions.size(), 1);
        QCOMPARE(title->accessibleName(), "添加节点");
        auto* body = stack->currentWidget();
        auto* type = body->findChild<QComboBox*>("nodeType");
        auto* host = body->findChild<QLineEdit*>("httpServer");
        auto* port = body->findChild<QLineEdit*>("httpPort");
        auto* save = button(window, "保存");
        QVERIFY(type && host && port && save && type->hasFocus());
        type->setCurrentText("HTTP");
        host->setText("node.example");
        port->setText("80");
        click(save, save->rect().center());
        QCOMPARE(home.actions, QStringList{"preview"});
        home.state.previewName = "sample";
        home.view.presentCatalog(home.state);
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        QVERIFY(dialog && dialog->objectName() == "httpPreview");
        QTRY_VERIFY(dialog->isActiveWindow());
        auto* cancel = button(dialog, "取消");
        auto* confirm = button(dialog, "确认");
        QVERIFY(cancel && confirm);
        cancel->setFocus();
        QTest::keyClick(cancel, Qt::Key_Tab);
        QVERIFY(confirm->hasFocus());
        QTest::keyClick(confirm, Qt::Key_Tab);
        QVERIFY(cancel->hasFocus());
        QTest::keyClick(cancel, Qt::Key_Backtab, Qt::ShiftModifier);
        QVERIFY(confirm->hasFocus());
        QSignalSpy finished(dialog, &QDialog::finished);
        QTest::keyClick(confirm, Qt::Key_Escape);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(home.actions, (QStringList{"preview", "discard"}));
        QCOMPARE(stack->currentWidget(), body);
        QCOMPARE(title->accessibleName(), "添加节点");
        verifyReturn(save);
        qInfo() << "Ctrl+F 1 Alt+N" << additions.size()
                << "modal Tab confirm Tab cancel Shift+Tab confirm Esc" << home.actions << "focus"
                << window->focusWidget()->accessibleName();
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(title->accessibleName(), "nuclearboat");
        tree = home.tree();
        search = stack->currentWidget()->findChild<QLineEdit*>("nodeSearch");
        QVERIFY(search && tree && search->isVisible());
        QCOMPARE(search->text(), "HTTP");
        verifyFocus(tree, node(tree, 14, 2), "Esc editor");
        QCOMPARE(tree->currentIndex().data(Qt::UserRole).toULongLong(), id);
        QCOMPARE(tree->visualRect(tree->currentIndex()).top(), offset);
        QTest::keyClick(tree, Qt::Key_Escape);
        QVERIFY(search->isHidden() && search->text().isEmpty());
        auto* trigger = button(window, "搜索");
        QVERIFY(trigger && trigger->hasFocus());
        QCOMPARE(home.actions, (QStringList{"preview", "discard"}));
        qInfo() << "Esc search focus" << trigger->accessibleName() << "restored offset" << offset;
    }

    void moveAcrossScreens_data() { sizes(); }
    void moveAcrossScreens() {
        if (qEnvironmentVariable("NUCLEARBOAT_CROSS_SCREEN") != "1") {
            QSKIP("Native Windows screen move requires NUCLEARBOAT_CROSS_SCREEN=1");
        }
        QCOMPARE(QApplication::platformName(), "windows");
        QFETCH(QSize, size);
        Home home(size);
        auto* handle = home.window->windowHandle();
        auto* source = handle->screen();
        QScreen* destination = nullptr;
        for (auto* screen : source->virtualSiblings()) {
            if (screen != source) {
                destination = screen;
                if (screen->devicePixelRatio() != source->devicePixelRatio()) {
                    break;
                }
            }
        }
        QVERIFY2(destination, "Two physical screens in extended desktop mode are required");
        QSignalSpy changed(handle, &QWindow::screenChanged);
        int rounds = 0;
        const auto checkScreen = [&](QScreen* screen) {
            // Windows 在不同 DPI 间移动时可能先用原屏最小尺寸修正客户区。
            // 等新屏完成绘制后，分别检查系统给出的实际尺寸和指定的测试尺寸。
            const auto paints = home.paints;
            home.window->update();
            QTRY_VERIFY(home.paints > paints);
            QCOMPARE(home.window->windowHandle(), handle);
            QCOMPARE(handle->screen(), screen);
            QCOMPARE(home.window->devicePixelRatioF(), screen->devicePixelRatio());
            QCOMPARE(home.window->size(), handle->size());
            QVERIFY(screen->geometry().contains(home.window->frameGeometry().center()));
            qInfo() << "screen" << screen->geometry() << "dpr" << screen->devicePixelRatio()
                    << "screenChanged" << changed.count() << "client" << home.window->size();
            verifyDensity(home);
            clickColumns(home, 0);
            verifyConnection(home);
            ++rounds;
            QCOMPARE(home.actions.size(), 3 * rounds);
            QCOMPARE(home.detailsOpened, rounds);
        };
        for (auto* screen : {source, destination}) {
            if (screen == destination) {
                home.window->move(screen->availableGeometry().center() -
                                  home.window->rect().center());
                QTRY_VERIFY(!changed.empty() && handle->screen() == destination);
                QCOMPARE(changed.last().front().value<QScreen*>(), destination);
            }
            QTRY_COMPARE(home.window->devicePixelRatioF(), screen->devicePixelRatio());
            checkScreen(screen);
            if (home.window->size() != size) {
                home.window->resize(size);
                checkScreen(screen);
            }
            QCOMPARE(home.window->size(), size);
        }
    }
};

QTEST_MAIN(DesktopInteraction)
#include "desktop-interaction.e2e-tests.moc"
