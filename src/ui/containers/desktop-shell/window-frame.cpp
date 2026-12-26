// M05 · 保留 56 px 标题区与中心线。交互控件独立于拖动区，系统接管手势和多屏坐标。
// 验证 U05、desktop_preferences。角落覆盖边缘，最大化后撤去所有命中区。
#include "window-frame.hpp"
#include "desktop-text.hpp"
#include "desktop-theme.hpp"
#include <QApplication>
#include <QGridLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QWindow>

namespace nuclearboat::ui::containers {
namespace {
constexpr Qt::Edges edges[]{Qt::LeftEdge,
                            Qt::RightEdge,
                            Qt::TopEdge,
                            Qt::BottomEdge,
                            Qt::LeftEdge | Qt::TopEdge,
                            Qt::RightEdge | Qt::TopEdge,
                            Qt::LeftEdge | Qt::BottomEdge,
                            Qt::RightEdge | Qt::BottomEdge};
constexpr Qt::CursorShape cursors[]{Qt::SizeHorCursor,   Qt::SizeHorCursor,   Qt::SizeVerCursor,
                                    Qt::SizeVerCursor,   Qt::SizeFDiagCursor, Qt::SizeBDiagCursor,
                                    Qt::SizeBDiagCursor, Qt::SizeFDiagCursor};

class CaptionButton final : public QPushButton {
public:
    CaptionButton(QWidget* parent, int action) : QPushButton(parent), action_(action) {
        setFixedSize(32, 30);
        setAutoDefault(false);
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_Hover);
    }

private:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool hovered = isEnabled() && (underMouse() || isDown());
        const bool danger = hovered && action_ == 2;
        painter.setPen(hasFocus() ? QPen(QColor(theme::accent()), 1.5) : QPen(Qt::NoPen));
        if (hovered)
            painter.setBrush(QColor(danger ? "#c52e42" : theme::hover()));
        painter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 5, 5);
        painter.setPen(QPen(danger ? QColor(Qt::white) : QColor(theme::control()), 1.2));
        if (action_ == 0)
            painter.drawLine(QPointF(11, 15.5), QPointF(21, 15.5));
        else if (action_ == 1) {
            if (window()->isMaximized()) {
                painter.drawRect(QRectF(10.5, 12.5, 9, 8));
                painter.drawPolyline(
                    QPolygonF{{12.5, 11}, {12.5, 9.5}, {21.5, 9.5}, {21.5, 17.5}, {21, 17.5}});
            } else
                painter.drawRect(QRectF(11, 10, 10, 10));
        } else {
            painter.drawLine(11, 10, 21, 20);
            painter.drawLine(11, 20, 21, 10);
        }
    }
    int action_;
};
} // namespace

WindowFrame::WindowFrame(QWidget* window, QWidget* bar, QWidget* editor, QGridLayout* header)
    : QObject(window), window_(window), bar_(bar), editor_(editor) {
    constexpr const char* names[]{"windowMinimize", "windowMaximize", "windowClose"};
    for (int i = 0; i < 3; ++i) {
        auto* button = new CaptionButton(bar, i);
        button->setObjectName(names[i]);
        buttons_[i] = button;
        header->addWidget(button, 0, 4 + i, Qt::AlignVCenter);
    }
    connect(buttons_[0], &QPushButton::clicked, window, &QWidget::showMinimized);
    connect(buttons_[1], &QPushButton::clicked, this, &WindowFrame::toggleMaximized);
    connect(buttons_[2], &QPushButton::clicked, window, &QWidget::close);
    for (int i = 0; i < 8; ++i) {
        auto* grip = new QWidget(window);
        grip->setObjectName(QStringLiteral("windowEdge%1").arg(i));
        grip->setCursor(cursors[i]);
        grip->installEventFilter(this);
        grips_[i] = grip;
    }
    window->installEventFilter(this);
    bar->installEventFilter(this);
    editor->installEventFilter(this);
    refresh();
    updateEdges();
}

void WindowFrame::refresh() {
    const char* labels[]{uiText("最小化", "Minimize"),
                         window_->isMaximized() ? uiText("还原", "Restore")
                                                : uiText("最大化", "Maximize"),
                         uiText("关闭", "Close")};
    for (int i = 0; i < 3; ++i) {
        buttons_[i]->setAccessibleName(labels[i]);
        buttons_[i]->setToolTip(labels[i]);
        buttons_[i]->update();
    }
}

void WindowFrame::toggleMaximized() {
    if (window_->isMaximized())
        window_->showNormal();
    else
        window_->showMaximized();
}

void WindowFrame::updateEdges() {
    const int w = window_->width(), h = window_->height();
    constexpr int edge = 4, corner = 8;
    const QRect boxes[]{{0, corner, edge, h - 2 * corner},
                        {w - edge, corner, edge, h - 2 * corner},
                        {corner, 0, w - 2 * corner, edge},
                        {corner, h - edge, w - 2 * corner, edge},
                        {0, 0, corner, corner},
                        {w - corner, 0, corner, corner},
                        {0, h - corner, corner, corner},
                        {w - corner, h - corner, corner, corner}};
    for (int i = 0; i < 8; ++i) {
        grips_[i]->setGeometry(boxes[i]);
        grips_[i]->setVisible(!window_->isMaximized() && !window_->isFullScreen());
        grips_[i]->raise();
    }
}

bool WindowFrame::eventFilter(QObject* target, QEvent* event) {
    if (target == window_) {
        if (event->type() == QEvent::WindowStateChange)
            refresh();
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show ||
            event->type() == QEvent::WindowStateChange)
            updateEdges();
        return false;
    }
    if (!window_->windowHandle())
        return false;
    if (target != bar_ && target != editor_) {
        if (event->type() == QEvent::MouseButtonPress &&
            static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton)
            for (int i = 0; i < 8; ++i)
                if (target == grips_[i])
                    return window_->windowHandle()->startSystemResize(edges[i]);
        return false;
    }
    if (event->type() == QEvent::MouseButtonRelease)
        dragging_ = false;
    if (event->type() == QEvent::MouseButtonDblClick &&
        static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
        dragging_ = false;
        toggleMaximized();
        return true;
    }
    if (event->type() == QEvent::MouseButtonPress) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        dragging_ = mouse->button() == Qt::LeftButton;
        dragOrigin_ = mouse->globalPosition().toPoint();
        return dragging_;
    }
    // 等待拖动阈值，避免系统移动循环吞掉标题双击。
    if (event->type() == QEvent::MouseMove && dragging_) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (!(mouse->buttons() & Qt::LeftButton))
            dragging_ = false;
        else if ((mouse->globalPosition().toPoint() - dragOrigin_).manhattanLength() >=
                 QApplication::startDragDistance()) {
            dragging_ = false;
            return window_->windowHandle()->startSystemMove();
        }
    }
    return false;
}
} // namespace nuclearboat::ui::containers
