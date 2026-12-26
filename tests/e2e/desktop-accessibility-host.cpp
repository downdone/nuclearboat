// E2E-16 · 供原生 Windows UI Automation 操作的固定窗口。
// 仅记录本窗口的动作编号与焦点，不装配真实存储、网络或系统代理。验证见
// tools/check-desktop-accessibility.ps1。
#include "view-state.hpp"

#include <QApplication>
#include <QFile>
#include <QTextStream>
#include <QTimer>
#include <QTreeView>

using namespace nuclearboat::ui::presentation;

namespace {
class TestObserver final : public QObject {
public:
    explicit TestObserver(QFile* output) : log(output) {}

    bool eventFilter(QObject* target, QEvent* event) override {
        if (event->type() == QEvent::Show && target->objectName() == "nodeDetails") {
            log << "details" << Qt::endl;
        }
        return false;
    }

    QTextStream log;
};
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    if (app.arguments().size() != 2) {
        return 2;
    }
    QFile output(app.arguments().at(1));
    if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        return 3;
    }
    TestObserver observer(&output);
    app.installEventFilter(&observer);
    CatalogView state;
    state.available = state.canTestSingle = true;
    state.groups = {{3, "测试分组"}};
    state.nodes = {{21, "东京", "HTTP", false, 3, "29 ms"},
                   {22, "大阪", "HTTP", false, 3, "37 ms"}};
    state.selected = 21;
    ViewState view([&app] { app.quit(); });
    CatalogActions actions{};
    actions.toggleConnection = [&] { observer.log << "toggle" << Qt::endl; };
    actions.select = [&](std::uint64_t id) { observer.log << "select " << id << Qt::endl; };
    actions.testLatency = [&](std::uint64_t id) { observer.log << "measure " << id << Qt::endl; };
    view.bindCatalog(std::move(actions));
    view.setDisconnectedConfirmed(true);
    view.presentCatalog(state);
    view.show();
    auto* window = view.window();
    window->setWindowTitle("nuclearboat E2E-16");
    auto* tree = window->findChild<QTreeView*>("nodeList");
    if (!tree) {
        return 4;
    }
    QObject::connect(tree->selectionModel(), &QItemSelectionModel::currentChanged, tree,
                     [&](const QModelIndex& item) {
                         observer.log << "focus " << item.data(Qt::UserRole).toULongLong() << " "
                                      << item.column() << Qt::endl;
                     });
    QObject::connect(tree, &QTreeView::collapsed, tree,
                     [&](const QModelIndex&) { observer.log << "collapsed" << Qt::endl; });
    QObject::connect(tree, &QTreeView::expanded, tree,
                     [&](const QModelIndex&) { observer.log << "expanded" << Qt::endl; });
    observer.log << "ready " << window->devicePixelRatioF() << Qt::endl;
    // 运行器即使意外退出也不会留下常驻窗口。
    QTimer::singleShot(90000, &app, &QCoreApplication::quit);
    return app.exec();
}
