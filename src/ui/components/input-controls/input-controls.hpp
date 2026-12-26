// M10 · ui/components/input-controls · SYS-02、SYS-03　控件归父对象，操作只发意图，开关由上层回填。
// 验证　tests/ui/components/input-controls/input-controls.unit-tests.cpp
#pragma once

#include <QAbstractButton>
#include <QByteArray>
#include <QComboBox>
#include <QIcon>
#include <QLineEdit>
#include <QToolButton>

#include <functional>

class QPainter;

namespace nuclearboat::ui::components {
class InputControls final {
public:
    // 容器可指定前景图文的布局。背景、焦点及激活方式仍由同一个按钮管理。
    using PaintLabel = std::function<void(QPainter&, const QToolButton&)>;

    // GUI 线程内按当前可见、启用及模态关系核对动作资格，旧的可访问对象也须复核。
    [[nodiscard]] static bool acceptsInput(const QWidget* widget);
    // 列表、按钮、开关共用，避免未匹配的窗口快捷键误触当前行。
    [[nodiscard]] static bool acceptsActivationKey(const QKeyEvent& event);
    // 仅使用代码内静态图标路径，禁止将外部输入拼为 SVG。
    [[nodiscard]] static QIcon icon(const QByteArray& path, const QByteArray& color);
    [[nodiscard]] static QToolButton* button(QWidget* parent, const QString& name,
                                             std::function<void()> action,
                                             PaintLabel paintLabel = {});
    static void refreshButton(QToolButton* button);
    [[nodiscard]] static QLineEdit* editor(QWidget* parent, const QString& name, bool sensitive);
    [[nodiscard]] static QComboBox* choice(QWidget* parent, const QString& name,
                                           const QStringList& options);
};

class ControlledSwitch final : public QAbstractButton {
public:
    explicit ControlledSwitch(QWidget* parent, const QString& name);
    void setConfirmed(bool checked);

private:
    void nextCheckState() override {}
    void keyPressEvent(QKeyEvent* event) override;
    void paintEvent(QPaintEvent*) override;
};
} // namespace nuclearboat::ui::components
