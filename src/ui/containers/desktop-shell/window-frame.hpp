// M05 · 自绘窗口按钮与系统移动、缩放手势。仅操作 Qt 顶层窗口，关闭须经过 DesktopShell。
// 验证 tests/ui/containers/desktop-shell/desktop-shell.unit-tests.cpp
#pragma once

#include <QObject>
#include <QPoint>
#include <array>

class QWidget;
class QPushButton;
class QGridLayout;

namespace nuclearboat::ui::containers {
class WindowFrame final : public QObject {
public:
    WindowFrame(QWidget* window, QWidget* bar, QWidget* editor, QGridLayout* header);
    void refresh();

private:
    bool eventFilter(QObject* target, QEvent* event) override;
    void updateEdges();
    void toggleMaximized();

    QWidget* window_;
    QWidget* bar_;
    QWidget* editor_;
    std::array<QWidget*, 8> grips_{};
    std::array<QPushButton*, 3> buttons_{};
    QPoint dragOrigin_;
    bool dragging_{};
};
} // namespace nuclearboat::ui::containers
