// M06 · ui/containers/connection-controls · HOME-04　连接名称与开关独立，只有外部确认能改变开关。
// 验证　tests/ui/containers/connection-controls/connection-controls.unit-tests.cpp
#pragma once

#include <QString>
#include <QWidget>

#include <functional>

class QAbstractButton;
class QToolButton;

namespace nuclearboat::ui::containers {
struct ConnectionActions {
    std::function<void()> showDetails;
    std::function<void()> toggle;
    std::function<void()> showRouting;
    std::function<void()> testAll;
    std::function<void()> chooseMethod;
    bool measuring{};
    QString routeName{};
    QString methodName{};
    bool canCancelConnection{};
    bool paused{};
    bool waitingNetwork{};
};

class ConnectionControls final : public QWidget {
public:
    explicit ConnectionControls(ConnectionActions actions, QWidget* parent = nullptr);
    // 列表局部刷新时复用三行控件，撤回的动作立即禁用。
    void setActions(ConnectionActions actions);
    void focusRouting();
    void focusProbeMethod();
    void present(const QString& name, bool connected, bool canToggle);

private:
    void paintEvent(QPaintEvent*) override;
    QToolButton* target_;
    QAbstractButton* power_;
    QToolButton* routing_;
    QToolButton* testAll_;
    QToolButton* method_;
    ConnectionActions actions_;
    bool canToggle_ = false;
};
} // namespace nuclearboat::ui::containers
