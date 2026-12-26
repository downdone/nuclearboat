// M06 · ui/containers/connection-controls · HOME-04　连接名称与开关独立，只有外部确认能改变开关。
// 验证　tests/ui/containers/connection-controls/connection-controls.unit-tests.cpp
#include "connection-controls.hpp"
#include "desktop-text.hpp"
#include "desktop-theme.hpp"

#include "input-controls.hpp"
#include "list-row.hpp"

#include <QHBoxLayout>
#include <QPainter>
#include <QVBoxLayout>

#include <utility>

namespace nuclearboat::ui::containers {
using components::ControlledSwitch;
using components::InputControls;
using components::ListRowLayout;

namespace {
void updateRowActions(QAbstractButton* name, bool canOpen, QAbstractButton* tail, bool canUseTail) {
    // Qt 会在禁用焦点控件时立即按 Tab 顺序跳到下一行。先启用并移交给同行替代项。
    if (canOpen && !canUseTail && tail->hasFocus()) {
        name->setEnabled(true);
        name->setFocus(Qt::OtherFocusReason);
    } else if (canUseTail && !canOpen && name->hasFocus()) {
        tail->setEnabled(true);
        tail->setFocus(Qt::OtherFocusReason);
    }
    name->setEnabled(canOpen);
    tail->setEnabled(canUseTail);
}
} // namespace

ConnectionControls::ConnectionControls(ConnectionActions actions, QWidget* parent)
    : QWidget(parent) {
    setFixedHeight(ListRowLayout::height * 3);
    setObjectName("connectionControls");
    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(0);
    layout->setContentsMargins(0, 0, 0, 0);
    auto paintLabel = [](QPainter& painter, const QToolButton& button) {
        // 平台样式的默认图文间距与列表行不一致。名称与分隔线按同一逻辑起点绘制。
        const auto row = ListRowLayout::measure(button.width(), 0, false);
        button.icon().paint(&painter, row.icon, Qt::AlignCenter,
                            button.isEnabled() ? QIcon::Normal : QIcon::Disabled);
        row.drawText(painter, button.accessibleName(), {}, button.isEnabled());
    };
    auto append = [&](QToolButton* name, QAbstractButton* tail, const QByteArray& icon) {
        auto* row = new QHBoxLayout;
        row->setContentsMargins(0, 0, 11, 0);
        row->setSpacing(0);
        name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        name->setFixedHeight(ListRowLayout::height);
        name->setIcon(InputControls::icon(icon, theme::icon()));
        row->addWidget(name, 1);
        if (tail) {
            row->addWidget(tail);
        }
        layout->addLayout(row, 1);
    };
    // 回调可能同步切页或撤销自身，调用期间保留本次动作，不重复绑定信号。
    auto dispatch = [this](auto member) {
        return [this, member] {
            if (auto action = actions_.*member) {
                action();
            }
        };
    };
    target_ =
        InputControls::button(this, {}, dispatch(&ConnectionActions::showDetails), paintLabel);
    target_->setObjectName("connectionTarget");
    power_ = new ControlledSwitch(this, uiText("连接", "Connect"));
    power_->setObjectName("connectionSwitch");
    connect(power_, &QAbstractButton::clicked, this, dispatch(&ConnectionActions::toggle));
    append(target_, power_, "M12 2v9M7 5a9 9 0 1 0 10 0");
    routing_ = InputControls::button(
        this, uiText("全局路由", "Global routing"), dispatch(&ConnectionActions::showRouting),
        [this, paintLabel](QPainter& painter, const QToolButton& button) {
            paintLabel(painter, button);
            if (!actions_.showRouting)
                return;
            painter.setPen(QPen(QColor(theme::secondary()), 1.4));
            const int edge = button.width() - 5;
            painter.drawLine(edge - 4, 15, edge, 19);
            painter.drawLine(edge, 19, edge - 4, 23);
            const auto metrics = painter.fontMetrics();
            const int start = ListRowLayout::measure(button.width(), 0, false).title.x() +
                              metrics.horizontalAdvance(button.accessibleName()) + 12;
            const int width = qMax(0, button.width() - start - 18);
            painter.drawText(QRect(start, 0, width, 38), Qt::AlignVCenter | Qt::AlignRight,
                             metrics.elidedText(actions_.routeName, Qt::ElideRight, width));
        });
    routing_->setObjectName("globalRouting");
    append(routing_, nullptr, "M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0M8 16l2-6 6-2-2 6Z");
    testAll_ = InputControls::button(this, uiText("连通性测试", "Connectivity test"),
                                     dispatch(&ConnectionActions::testAll), paintLabel);
    method_ = InputControls::button(this, uiText("测试方法", "Test method"),
                                    dispatch(&ConnectionActions::chooseMethod));
    method_->setText({});
    method_->setToolButtonStyle(Qt::ToolButtonIconOnly);
    method_->setIcon(InputControls::icon("M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0M8 8h8M12 8v9",
                                         theme::icon()));
    method_->setIconSize({19, 19});
    method_->setFixedSize(28, 28);
    append(testAll_, method_, "M3 19a10 10 0 1 1 18 0H3ZM12 15l5-6M5 13h1M12 6v1M18 13h1");
    setActions(std::move(actions));
}

void ConnectionControls::setActions(ConnectionActions actions) {
    actions_ = std::move(actions);
    const QString resume = actions_.paused && actions_.showDetails
                               ? QString::fromUtf8(uiText("提前恢复", "Resume now"))
                               : QString{};
    target_->setAccessibleDescription(resume);
    target_->setToolTip(resume);
    QString cancel;
    if (actions_.waitingNetwork && actions_.toggle)
        cancel = uiText("取消自动重连", "Cancel automatic reconnect");
    else if (actions_.paused && actions_.toggle)
        cancel = uiText("取消暂停", "Cancel pause");
    else if (actions_.canCancelConnection && actions_.toggle)
        cancel = uiText("取消连接", "Cancel connection");
    power_->setAccessibleDescription(cancel);
    power_->setToolTip(cancel);
    updateRowActions(target_, bool(actions_.showDetails), power_, canToggle_ && actions_.toggle);
    const auto routeName = actions_.showRouting ? actions_.routeName : QString{};
    routing_->setAccessibleDescription(routeName);
    routing_->setToolTip(routeName);
    routing_->update();
    routing_->setEnabled(bool(actions_.showRouting));
    const auto label = actions_.measuring
                           ? QString::fromUtf8(uiText("取消测试", "Cancel test"))
                           : QString::fromUtf8(uiText("连通性测试", "Connectivity test"));
    if (testAll_->accessibleName() != label) {
        testAll_->setAccessibleName(label);
        testAll_->setText(label);
        testAll_->update();
    }
    // 名称用于定位动作，当前值独立提供给读屏与鼠标悬停，不挤占测速行。
    method_->setAccessibleDescription(actions_.methodName);
    method_->setToolTip(actions_.methodName.isEmpty()
                            ? QString{}
                            : method_->accessibleName() + " · " + actions_.methodName);
    updateRowActions(testAll_, bool(actions_.testAll), method_, bool(actions_.chooseMethod));
}

void ConnectionControls::focusRouting() {
    if (routing_->isEnabled())
        routing_->setFocus(Qt::OtherFocusReason);
}

void ConnectionControls::focusProbeMethod() {
    if (method_->isEnabled())
        method_->setFocus(Qt::OtherFocusReason);
}

void ConnectionControls::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(theme::surface()));
    painter.drawRoundedRect(rect(), 8, 8);
    painter.setPen(QColor(theme::border()));
    const auto row = ListRowLayout::measure(width(), 0, false);
    for (int y : {ListRowLayout::height, 2 * ListRowLayout::height}) {
        painter.drawLine(row.title.x(), y, width(), y);
    }
}

void ConnectionControls::present(const QString& name, bool connected, bool canToggle) {
    target_->setText(QString(name).replace("&", "&&"));
    target_->setAccessibleName(name);
    static_cast<ControlledSwitch*>(power_)->setConfirmed(connected);
    canToggle_ = canToggle;
    updateRowActions(target_, bool(actions_.showDetails), power_, canToggle_ && actions_.toggle);
}
} // namespace nuclearboat::ui::containers
