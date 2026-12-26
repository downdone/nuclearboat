// M10 · ui/components/input-controls · SYS-02、SYS-03　控件归父对象，操作只发意图，开关由上层回填。
// 验证　tests/ui/components/input-controls/input-controls.unit-tests.cpp
#include "input-controls.hpp"
#include "desktop-theme.hpp"

#include <QAccessibleWidget>
#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QWindow>

#include <utility>

namespace nuclearboat::ui::components {
namespace {
bool handleButtonActivation(QAbstractButton& button, QKeyEvent* event) {
    if (event->key() == Qt::Key_Space) {
        // 只让普通空格交给 Qt 的按下和松开处理。
        return !InputControls::acceptsActivationKey(*event);
    }
    if (event->key() != Qt::Key_Return && event->key() != Qt::Key_Enter) {
        return false;
    }
    // Ctrl+Enter 属于窗口操作。模态中窗口快捷键被拦截，不能退化成按下确认。
    if (InputControls::acceptsActivationKey(*event)) {
        button.click();
    }
    return true;
}

// Qt 默认 Toggle 直接翻转 checked，Press 还能越过模态。旧接口每次激活前须重验资格，
// 开关与按钮共用 click()，保留受控开关的 nextCheckState 和导航组的互斥语义。
class AccessibleButton final : public QAccessibleWidget {
public:
    AccessibleButton(QAbstractButton* button, QAccessible::Role role)
        : QAccessibleWidget(button, role) {}

    QAccessible::State state() const override {
        auto result = QAccessibleWidget::state();
        result.disabled = !InputControls::acceptsInput(widget());
        result.checkable = button()->isCheckable();
        result.checked = button()->isChecked();
        result.pressed = button()->isDown();
        return result;
    }

    QStringList actionNames() const override {
        const auto current = state();
        if (current.disabled || current.invisible) {
            return {};
        }
        QStringList actions{pressAction(), setFocusAction()};
        if (current.checkable) {
            actions.prepend(toggleAction());
        }
        return actions;
    }

    void doAction(const QString& action) override {
        if (!actionNames().contains(action)) {
            return;
        }
        if (action == setFocusAction()) {
            widget()->setFocus(Qt::OtherFocusReason);
        } else {
            button()->click();
        }
    }

    QStringList keyBindingsForAction(const QString& action) const override {
        if (action != setFocusAction() && actionNames().contains(action)) {
            return {"Enter", "Space"};
        }
        return {};
    }

private:
    QAbstractButton* button() const { return static_cast<QAbstractButton*>(widget()); }
};

class ActionButton final : public QToolButton {
public:
    ActionButton(QWidget* parent, InputControls::PaintLabel paintLabel)
        : QToolButton(parent), paintLabel_(std::move(paintLabel)) {
        QAccessible::registerAccessibleInterface(new AccessibleButton(this, QAccessible::Button));
    }

private:
    void paintEvent(QPaintEvent* event) override {
        if (!paintLabel_ && toolButtonStyle() != Qt::ToolButtonTextBesideIcon) {
            QToolButton::paintEvent(event);
            return;
        }
        QStyleOptionToolButton option;
        initStyleOption(&option);
        if (paintLabel_) {
            option.text.clear();
            option.icon = {};
        } else {
            option.text = fontMetrics().elidedText(option.text, Qt::ElideRight,
                                                   qMax(0, width() - iconSize().width() - 24),
                                                   Qt::TextShowMnemonic);
        }
        QStylePainter painter(this);
        painter.drawComplexControl(QStyle::CC_ToolButton, option);
        if (paintLabel_) {
            paintLabel_(painter, *this);
        }
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (!handleButtonActivation(*this, event)) {
            QToolButton::keyPressEvent(event);
        }
    }

    const InputControls::PaintLabel paintLabel_;
};
} // namespace

bool InputControls::acceptsActivationKey(const QKeyEvent& event) {
    return (event.key() == Qt::Key_Return || event.key() == Qt::Key_Enter ||
            event.key() == Qt::Key_Space) &&
           !event.isAutoRepeat() && (event.modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier;
}

bool InputControls::acceptsInput(const QWidget* widget) {
    if (!widget || !widget->isEnabled() || !widget->isVisible()) {
        return false;
    }
    const auto* active = QApplication::modalWindow();
    if (!active) {
        return true;
    }
    const auto* window = widget->window()->windowHandle();
    if (!window) {
        return false;
    }
    if (active == window || active->isAncestorOf(window)) {
        return true;
    }
    // 两个独立桌面窗口可以各有自己的模态。只看当前最上层的对话框会放行另一侧的父窗。
    for (const auto* modal : QApplication::topLevelWindows()) {
        if (!modal->isVisible() || !modal->isModal() || modal == window ||
            modal->isAncestorOf(window)) {
            continue;
        }
        if (modal->modality() == Qt::ApplicationModal) {
            return false;
        }
        for (auto* owner = window; owner; owner = owner->parent(QWindow::IncludeTransients)) {
            if (owner->isAncestorOf(modal)) {
                return false;
            }
        }
    }
    return true;
}

QIcon InputControls::icon(const QByteArray& path, const QByteArray& color) {
    const QByteArray svg = "<svg xmlns='http://www.w3.org/2000/svg' width='76' height='76' "
                           "viewBox='0 0 24 24' fill='none' stroke='" +
                           color +
                           "' stroke-width='1.7' stroke-linecap='round' stroke-linejoin='round'>"
                           "<path d='" +
                           path + "'/></svg>";
    QPixmap image;
    image.loadFromData(svg, "SVG");
    return QIcon(image);
}

QToolButton* InputControls::button(QWidget* parent, const QString& name,
                                   std::function<void()> action, PaintLabel paintLabel) {
    auto* button = new ActionButton(parent, std::move(paintLabel));
    button->setAccessibleName(name);
    button->setText(name);
    button->setFocusPolicy(Qt::StrongFocus);
    button->setMinimumSize(28, 28);
    refreshButton(button);
    button->setEnabled(bool(action));
    if (action) {
        QObject::connect(button, &QToolButton::clicked, button, std::move(action));
    }
    return button;
}

void InputControls::refreshButton(QToolButton* button) {
    button->setStyleSheet(
        QStringLiteral("QToolButton{border:2px solid transparent;border-radius:5px;color:%1;"
                       "background:transparent;padding:0 6px;}"
                       "QToolButton:enabled:hover{background:%2;color:%3;}"
                       "QToolButton:checked{background:%4;color:%3;font-weight:600;}"
                       "QToolButton:focus{border-color:%3;}"
                       "QToolButton:disabled{color:%5;}")
            .arg(theme::control(), theme::hover(), theme::accent(), theme::selection(),
                 theme::disabled()));
}

QLineEdit* InputControls::editor(QWidget* parent, const QString& name, bool sensitive) {
    auto* edit = new QLineEdit(parent);
    edit->setAccessibleName(name);
    edit->setEchoMode(sensitive ? QLineEdit::Password : QLineEdit::Normal);
    edit->setStyleSheet(
        QStringLiteral("QLineEdit{background:%1;border:2px solid %2;border-radius:6px;"
                       "color:%3;padding:0 8px;}QLineEdit:focus{border-color:%4;}")
            .arg(theme::canvas(), theme::border(), theme::text(), theme::accent()));
    return edit;
}

QComboBox* InputControls::choice(QWidget* parent, const QString& name, const QStringList& options) {
    auto* box = new QComboBox(parent);
    box->setAccessibleName(name);
    box->addItems(options);
    box->setStyleSheet(
        QStringLiteral("QComboBox{background:%1;border:2px solid %2;border-radius:6px;"
                       "color:%3;padding:0 8px;}QComboBox:focus{border-color:%4;}"
                       "QComboBox QAbstractItemView{background:%5;color:%3;"
                       "selection-background-color:%6;selection-color:%4;}")
            .arg(theme::canvas(), theme::border(), theme::text(), theme::accent(), theme::surface(),
                 theme::selection()));
    return box;
}

ControlledSwitch::ControlledSwitch(QWidget* parent, const QString& name) : QAbstractButton(parent) {
    QAccessible::registerAccessibleInterface(new AccessibleButton(this, QAccessible::CheckBox));
    setCheckable(true);
    setAccessibleName(name);
    setFixedSize(40, 24);
    setFocusPolicy(Qt::StrongFocus);
}

void ControlledSwitch::keyPressEvent(QKeyEvent* event) {
    if (!handleButtonActivation(*this, event)) {
        QAbstractButton::keyPressEvent(event);
    }
}

void ControlledSwitch::setConfirmed(bool checked) {
    const QSignalBlocker guard(this);
    setChecked(checked);
}

void ControlledSwitch::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(isEnabled() ? 1 : .55);
    painter.setPen(hasFocus() ? QPen(QColor(theme::accent()), 2) : QPen(Qt::NoPen));
    painter.setBrush(isChecked() ? QColor(theme::power()) : QColor(theme::switchOff()));
    painter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 11, 11);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    painter.drawEllipse(isChecked() ? 18 : 3, 3, 18, 18);
}
} // namespace nuclearboat::ui::components
