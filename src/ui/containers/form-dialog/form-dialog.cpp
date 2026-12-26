// M08 · ui/containers/form-dialog · SYS-03　异步模态外壳，拒绝重复交付结果。
// 验证　tests/ui/containers/form-dialog/form-dialog.unit-tests.cpp
#include "form-dialog.hpp"
#include "desktop-text.hpp"
#include "desktop-theme.hpp"

#include "input-controls.hpp"

#include <QApplication>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

#include <utility>

namespace nuclearboat::ui::containers {
namespace {
// 标题始终来自当前预览阶段。关闭只走底部取消和 reject，避免绕过等待中的撤销权限。
class DialogHeading final : public QWidget {
public:
    explicit DialogHeading(QDialog* owner) : QWidget(owner) {
        setObjectName("dialogHeading");
        setFixedHeight(23);
        auto heading = font();
        heading.setPixelSize(15);
        heading.setWeight(QFont::DemiBold);
        setFont(heading);
        connect(owner, &QWidget::windowTitleChanged, this, [this] { update(); });
    }

private:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setPen(QColor(theme::text()));
        painter.drawText(
            rect(), Qt::AlignLeft | Qt::AlignVCenter,
            fontMetrics().elidedText(window()->windowTitle(), Qt::ElideRight, width()));
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && window()->windowHandle())
            window()->windowHandle()->startSystemMove();
    }
};
} // namespace
std::unique_ptr<QWidget> FormDialog::detailRows(const QString& name,
                                                const std::vector<DetailRow>& rows) {
    auto body = std::make_unique<QWidget>();
    auto* grid = new QGridLayout(body.get());
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setVerticalSpacing(0);
    grid->setHorizontalSpacing(18);
    grid->setColumnStretch(1, 1);
    auto field = [&](const QString& text, const char* role) {
        auto* label = new QLabel(body.get());
        label->setObjectName(QString::fromLatin1(role));
        label->setTextFormat(Qt::PlainText);
        label->setText(text);
        label->setStyleSheet(QStringLiteral("color:%1;font-size:14px;").arg(theme::text()));
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setMinimumHeight(28);
        label->setMinimumWidth(0);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        return label;
    };
    auto* heading = field(name, "detailName");
    heading->setStyleSheet(
        QStringLiteral("color:%1;font-size:15px;font-weight:600;").arg(theme::text()));
    grid->addWidget(heading, 0, 0, 1, 2);
    grid->setRowMinimumHeight(1, 8);
    int index = 2;
    for (const auto& row : rows) {
        auto* key = field(row.label, "detailLabel");
        key->setStyleSheet(QStringLiteral("color:%1;font-size:14px;").arg(theme::label()));
        key->setWordWrap(false);
        key->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
        auto* value = field(row.value, "detailValue");
        value->setAccessibleName(row.label + " " + row.value);
        grid->addWidget(key, index, 0);
        grid->addWidget(value, index++, 1);
    }
    grid->setRowStretch(index, 1);
    return body;
}

FormDialog::FormDialog(QWidget& window, const QString& title, std::unique_ptr<QWidget> body)
    : QDialog(&window), trigger_(window.focusWidget()) {
    setWindowFlag(Qt::FramelessWindowHint);
    setWindowTitle(title);
    setFixedWidth(396);
    setMaximumHeight(window.height() * 9 / 10);
    setStyleSheet(QStringLiteral("QDialog{background:%1;border:1px solid %2;}")
                      .arg(theme::surface(), theme::border()));
    auto* content = new QVBoxLayout(this);
    content->setContentsMargins(20, 16, 20, 16);
    content->setSpacing(16);
    content->addWidget(new DialogHeading(this));
    scroll_ = new QScrollArea(this);
    auto* scroll = scroll_;
    scroll->setStyleSheet("QScrollArea{background:transparent;border:0;}");
    // 表单由各输入框带动滚动，避免空视口占用一个 Tab。长说明仍需键盘翻页。
    scroll->setFocusPolicy(Qt::NoFocus);
    connect(scroll->verticalScrollBar(), &QScrollBar::rangeChanged, scroll,
            [scroll](int minimum, int maximum) {
                auto* widget = scroll->widget();
                if (!widget) {
                    return;
                }
                auto* candidate = widget;
                do {
                    if (candidate->isEnabled() && candidate->isVisibleTo(scroll) &&
                        (candidate->focusPolicy() & Qt::TabFocus)) {
                        scroll->setFocusPolicy(Qt::NoFocus);
                        return;
                    }
                    candidate = candidate->nextInFocusChain();
                } while (candidate != widget && widget->isAncestorOf(candidate));
                scroll->setFocusPolicy(maximum > minimum ? Qt::StrongFocus : Qt::NoFocus);
            });
    scroll->setWidgetResizable(true);
    scroll->setWidget(body.release());
    scroll->widget()->setAutoFillBackground(false);
    content->addWidget(scroll, 1);
    footer_ = new QHBoxLayout;
    footer_->setContentsMargins(0, 0, 0, 0);
    footer_->setSpacing(10);
    footer_->addStretch();
    cancel_ =
        components::InputControls::button(this, uiText("取消", "Cancel"), [this] { reject(); });
    cancel_->setObjectName("cancelAction");
    footer_->addWidget(cancel_);
    confirm_ =
        components::InputControls::button(this, uiText("确认", "Confirm"), [this] { accept(); });
    confirm_->setObjectName("confirmAction");
    confirm_->setEnabled(false);
    footer_->addWidget(confirm_);
    content->addLayout(footer_);
}

void FormDialog::setSecondaryAction(const QString& id, const QString& text,
                                    std::function<void()> action) {
    if (!action || secondary_ || finished_ || confirmationRevoked_)
        return;
    secondary_ = components::InputControls::button(this, text, [this, action = std::move(action)] {
        if (finished_ || confirmationRevoked_ || !isVisible())
            return;
        revokeConfirmation();
        action();
    });
    secondary_->setObjectName(id);
    footer_->insertWidget(0, secondary_);
    setTabOrder(secondary_, cancel_);
    setTabOrder(cancel_, confirm_);
}

void FormDialog::setConfirmText(const QString& text) {
    confirm_->setText(text);
    confirm_->setAccessibleName(text);
    confirm_->setVisible(!text.isEmpty());
    if (text.isEmpty()) {
        setCanConfirm(false);
    }
}

void FormDialog::setCanConfirm(bool enabled) {
    confirm_->setEnabled(enabled && !finished_ && !confirmationRevoked_ &&
                         !confirm_->text().isEmpty());
}

void FormDialog::focusCancel() {
    if (!finished_ && cancel_->isEnabled())
        cancel_->setFocus(Qt::OtherFocusReason);
}

void FormDialog::setPreviewAction(std::function<void()> preview) {
    preview_ = std::move(preview);
}

void FormDialog::setPreviewPending(const QString& status) {
    if (finished_ || confirmationRevoked_ || !preview_)
        return;
    setCanConfirm(false);
    setConfirmText(status);
    // 远程读取可能持续数秒。保留键盘取消入口，不把回车送入下一步保存。
    cancel_->setFocus(Qt::OtherFocusReason);
}

void FormDialog::showPreview(const QString& title, std::unique_ptr<QWidget> body,
                             const QString& action, std::function<void()> submit) {
    if (finished_ || confirmationRevoked_ || (!preview_ && !submit) || !body)
        return;
    preview_ = std::move(submit);
    setWindowTitle(title);
    scroll_->setWidget(body.release());
    scroll_->widget()->setAutoFillBackground(false);
    // 滚动区沿用首次编辑正文的建议高度。短摘要按当前宽度收紧，长名称仍可换行。
    const auto* summary = scroll_->widget();
    scroll_->setMaximumHeight(
        qMax(summary->sizeHint().height(), summary->heightForWidth(scroll_->viewport()->width())));
    if (action.isEmpty())
        setCloseOnly();
    else {
        setConfirmText(action);
        setCanConfirm(true);
    }
    // 编辑时按下的回车不能接着落到保存上。
    cancel_->setFocus(Qt::OtherFocusReason);
    adjustSize();
}

void FormDialog::setCloseOnly() {
    revokeConfirmation();
    setConfirmText({});
    const QString close = uiText("关闭", "Close");
    cancel_->setText(close);
    cancel_->setAccessibleName(close);
    setCanCancel(true);
}

void FormDialog::setCanCancel(bool enabled) {
    cancel_->setEnabled(enabled && !finished_);
}

void FormDialog::setPendingCancel(std::function<void()> request) {
    pendingCancel_ = std::move(request);
    setCanCancel(bool(pendingCancel_));
}

void FormDialog::revokeConfirmation() {
    confirmationRevoked_ = true;
    setCanConfirm(false);
    if (secondary_)
        secondary_->setEnabled(false);
}

void FormDialog::setFocusAnchor(std::function<bool()> restore) {
    restoreAnchor_ = std::move(restore);
}

void FormDialog::setFocusFallback(std::function<void()> fallback) {
    focusFallback_ = std::move(fallback);
}

void FormDialog::done(int result) {
    // 标题栏关闭和 Esc 也走 reject。排队的 accept 不能绕过撤销或结束判定。
    const bool allowed = result == Accepted ? !confirmationRevoked_ && confirm_->isEnabled()
                                            : result == Rejected && cancel_->isEnabled();
    if (finished_ || !allowed) {
        return;
    }
    if (result == Rejected && pendingCancel_) {
        auto request = std::exchange(pendingCancel_, {});
        setCanCancel(false);
        request();
        return;
    }
    if (result == Accepted && preview_) {
        setCanConfirm(false);
        auto preview = preview_;
        preview();
        return;
    }
    finished_ = true;
    // finished 可同步切页、销毁窗口或打开下一轮弹窗，返回后不能再访问 this。
    const QPointer<QWidget> owner(parentWidget());
    const auto trigger = trigger_;
    auto restoreAnchor = std::move(restoreAnchor_);
    auto fallback = std::move(focusFallback_);
    QDialog::done(result);
    const auto* modal = QApplication::activeModalWidget();
    if (!owner || (modal && modal != owner->window())) {
        return;
    }
    if (restoreAnchor) {
        if (restoreAnchor()) {
            return;
        }
    } else if (trigger && trigger->isVisible() && trigger->isEnabled() &&
               trigger->window() == owner->window() && trigger->focusPolicy() != Qt::NoFocus) {
        trigger->setFocus(Qt::OtherFocusReason);
        return;
    }
    if (owner && fallback) {
        fallback();
    }
}
} // namespace nuclearboat::ui::containers
