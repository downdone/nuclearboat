// D13.1、D13.2、D20.1 · 桌面路由页共用控件定位和命令观察。每次换页后重新定位可见控件。
// 验证 routeMode、directRouting、sceneRouting。只读观察命令，原请求和回执完整转交 SDK。
#pragma once

#include "../support/desktop-screenshot.hpp"
#include "desktop-commands.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QLabel>
#include <QPointer>
#include <QTreeView>
#include <QtTest/QTest>

#include <functional>
#include <utility>
#include <vector>

namespace nuclearboat::tests::routingActions {
struct ObservedCommands final : contract::DesktopCommands {
    explicit ObservedCommands(contract::DesktopCommands& sdk) : sdk(sdk) {}
    contract::DesktopCommands& sdk;
    std::vector<contract::DesktopCommand> changes, selections;
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        if (std::holds_alternative<contract::SetRouteMode>(command.payload) ||
            std::holds_alternative<contract::SetSceneRouteMode>(command.payload))
            changes.push_back(command);
        if (std::holds_alternative<contract::SelectNode>(command.payload))
            selections.push_back(command);
        sdk.submitCommand(std::move(command), std::move(receive));
    }
};

inline QAbstractButton* control(QWidget* window, const QString& name) {
    for (auto* bar : window->findChildren<QWidget*>("connectionControls"))
        for (auto* button : bar->findChildren<QAbstractButton*>())
            if (button->isVisible() && button->accessibleName() == name)
                return button;
    return nullptr;
}

inline QTreeView* routing(QWidget* window, const QString& page = "routingActions") {
    for (auto* tree : window->findChildren<QTreeView*>(page))
        if (tree->isVisible())
            return tree;
    return nullptr;
}

inline bool choose(QWidget* window, int row, bool keyboard, const QString& page = "routingActions",
                   int column = 0) {
    auto* tree = routing(window, page);
    if (!tree)
        return false;
    const auto index = tree->model()->index(row, column);
    if (!index.flags().testFlag(Qt::ItemIsEnabled))
        return false;
    if (keyboard) {
        tree->setCurrentIndex(index);
        tree->setFocus();
        QTest::keyClick(tree, Qt::Key_Return);
    } else {
        const auto box = tree->visualRect(index);
        const QPoint point(box.center().x(), box.bottom() - 19);
        if (!box.contains(point) || tree->indexAt(point) != index)
            return false;
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    }
    return true;
}

inline QString feedback(QWidget* window) {
    for (auto* label : window->findChildren<QLabel*>("catalogFeedback"))
        if (label->isVisible())
            return label->text();
    return {};
}

inline bool capture(QWidget* widget, bool english, const QString& phase, const QString& folder) {
    const QPointer<QWidget> target(widget);
    QCoreApplication::processEvents();
    if (!target || !target->isVisible())
        return false;
    return recordScreenshot(folder + (english ? "en-" : "zh-") + phase + ".png",
                            target->grab().toImage().convertToFormat(QImage::Format_ARGB32));
}

inline QStringList modeNames(bool english) {
    return {english ? "Profile" : "配置", english ? "Proxy" : "代理", english ? "Direct" : "直连"};
}

inline bool showsModes(QWidget* window, bool english, int selected, bool online,
                       bool waiting = false) {
    auto* tree = routing(window);
    const auto modes = modeNames(english);
    if (!tree || tree->model()->rowCount() != modes.size() + 1)
        return false;
    const QString active = english ? "Selected · Active" : "已选择 · 生效中";
    const QString chosen = english ? "Selected" : "已选择";
    for (int row = 0; row < modes.size(); ++row) {
        const auto index = tree->model()->index(row, 0);
        const bool current = row == selected;
        const auto description = current ? (online ? active : chosen) : QString{};
        if (index.data().toString() != modes[row] ||
            index.data(Qt::AccessibleDescriptionRole).toString() != description ||
            index.flags().testFlag(Qt::ItemIsEnabled) != (!current && !waiting))
            return false;
    }
    const auto scene = tree->model()->index(3, 0);
    return scene.data().toString() == (english ? "Scene" : "场景") &&
           scene.data(Qt::AccessibleDescriptionRole).toString().isEmpty() &&
           scene.flags().testFlag(Qt::ItemIsEnabled) == !waiting;
}
} // namespace nuclearboat::tests::routingActions
