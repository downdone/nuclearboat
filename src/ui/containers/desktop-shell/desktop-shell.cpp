// M05 · ui/containers/desktop-shell · SYS-01、SYS-03　单窗承载四页，关闭意图必须经宿主确认。
// 验证　tests/ui/containers/desktop-shell/desktop-shell.unit-tests.cpp
#include "desktop-shell.hpp"
#include "desktop-theme.hpp"
#include "window-frame.hpp"

#include "desktop-text.hpp"
#include "input-controls.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <QResource>
#include <QShortcut>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <utility>

namespace nuclearboat::ui::containers {
using components::InputControls;
namespace {
struct NavigationItem {
    DesktopShell::Section section;
    const char* chinese;
    const char* english;
    const char* path;
};

// 图形采用 V5 图标轮廓，资源与运行时均不依赖网页。
constexpr NavigationItem items[]{
    {DesktopShell::Section::Home, "首页", "Home",
     "M3 11 11 4q1-1 2 0l8 7m-16-1v9q0 1.5 1.5 1.5H10V14h4v6.5h3.5Q19 20.5 19 19v-9"},
    {DesktopShell::Section::Config, "配置", "Profiles",
     "M3 7V6q0-2 2-2h5l2 2h7q2 0 2 2v10q0 2-2 2H5q-2 0-2-2ZM3 9h18"},
    {DesktopShell::Section::Data, "数据", "Data", "M2 12h5l3-8 4 16 3-8h5"},
    {DesktopShell::Section::Settings, "设置", "Settings",
     "M10 3h4l.6 2.2 2.1 1.2 2.2-.6 2 3.4-1.7 1.7v2.2l1.7 1.7-2 3.4-2.2-.6-2.1 1.2"
     "L14 21h-4l-.6-2.2-2.1-1.2-2.2.6-2-3.4 1.7-1.7v-2.2L3.1 9.2l2-3.4 2.2.6 2.1-1.2Z"
     "M15 12a3 3 0 1 1-6 0 3 3 0 1 1 6 0"}};

void label(QToolButton* button, const char* text) {
    button->setText(QString::fromUtf8(text));
    button->setAccessibleName(button->text());
}

void invokeAction(std::function<void()> action) {
    // 切页会替换动作表，保留本次回调直到返回。
    if (action && !QApplication::activeModalWidget()) {
        action();
    }
}
} // namespace

DesktopShell::DesktopShell(std::function<void(Section)> navigate,
                           std::function<void()> requestClose)
    : requestClose_(std::move(requestClose)) {
    setWindowFlag(Qt::FramelessWindowHint);
    setWindowTitle("nuclearboat");
    setMinimumSize(660, 360);
    resize(996, 662);
    auto font = this->font();
    font.setFamilies({"Segoe UI", "Microsoft YaHei UI", "Microsoft YaHei"});
    font.setPixelSize(14);
    setFont(font);
    auto* central = new QWidget(this);
    setCentralWidget(central);
    central->setObjectName("desktop");

    auto* frame = new QHBoxLayout(central);
    frame->setContentsMargins(0, 0, 0, 0);
    frame->setSpacing(0);
    sidebar_ = new QWidget(central);
    sidebar_->setObjectName("sidebar");

    sidebar_->setFixedWidth(246);
    frame->addWidget(sidebar_);
    auto* nav = new QVBoxLayout(sidebar_);
    nav->setContentsMargins(10, 12, 9, 10);
    nav->setSpacing(2);
    auto* group = new QButtonGroup(this);
    for (int i = 0; i < 4; ++i) {
        const auto item = items[i];
        auto* button = InputControls::button(sidebar_, {}, [navigate, item] {
            if (navigate && !QApplication::activeModalWidget()) {
                navigate(item.section);
            }
        });
        navigation_[i] = button;
        button->setCheckable(true);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setIconSize({19, 19});
        button->setFixedHeight(32);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        group->addButton(button);
        nav->addWidget(button);
        auto* key = new QShortcut(QKeySequence(QString("Alt+%1").arg(i + 1)), this);
        key->setAutoRepeat(false);
        connect(key, &QShortcut::activated, button, [button] {
            if (button->isEnabled() && !QApplication::activeModalWidget()) {
                // 切页后正文可能已恢复焦点，不再把它拉回侧栏。
                button->setFocus(Qt::ShortcutFocusReason);
                button->click();
            }
        });
    }
    nav->addStretch();

    auto* right = new QVBoxLayout;
    right->setContentsMargins(0, 0, 0, 0);
    right->setSpacing(0);
    frame->addLayout(right, 1);
    auto* bar = new QWidget(central);
    bar->setObjectName("titleBar");

    bar->setFixedHeight(56);
    right->addWidget(bar);
    auto* header = new QGridLayout(bar);
    header->setContentsMargins(13, 0, 7, 0);
    header->setSpacing(0);
    back_ = InputControls::button(bar, {}, [this] { invokeAction(actions_.back); });

    back_->setIconSize({20, 20});
    title_ = new QLabel(bar);
    title_->setTextFormat(Qt::PlainText);
    title_->setObjectName("pageTitle");
    title_->setAttribute(Qt::WA_TransparentForMouseEvents);
    title_->setMinimumWidth(0);
    title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    title_->setAlignment(Qt::AlignCenter);
    add_ = InputControls::button(bar, {}, [this] { invokeAction(actions_.add); });
    add_->setObjectName("titleAdd");

    add_->setIconSize({25, 25});
    save_ = InputControls::button(bar, {}, [this] { invokeAction(actions_.save); });
    // 标题两侧留等宽槽位，隐藏动作不改变标题中心。
    // 3 个 32 px 窗口按钮和 8 px 隔离区纳入右槽。左右内边距分别 13、7。
    header->setColumnMinimumWidth(0, 48 + 96 + 8 + 7 - 13);
    header->setColumnMinimumWidth(3, 8);
    header->setColumnMinimumWidth(2, 48);
    header->setColumnStretch(1, 1);
    back_->setFixedSize(40, 32);
    add_->setFixedSize(40, 32);
    save_->setFixedSize(48, 32);
    header->addWidget(back_, 0, 0, Qt::AlignLeft);
    header->addWidget(title_, 0, 1);
    header->addWidget(add_, 0, 2, Qt::AlignRight);
    header->addWidget(save_, 0, 2, Qt::AlignRight);
    // 编辑标题整行替换。保留原左右等宽槽，退出时品牌与加号位置完全不变。
    editBar_ = new QWidget(bar);
    editBar_->setObjectName("listEditBar");
    auto* editTools = new QHBoxLayout(editBar_);
    editTools->setContentsMargins(0, 0, 0, 0);
    editTools->setSpacing(3);
    auto editAction = [&](const QByteArray& path, std::function<void()> action) {
        auto* button = InputControls::button(editBar_, {}, std::move(action));
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setProperty("glyphPath", path);
        button->setIconSize({16, 16});
        button->setFixedSize(76, 32);
        editTools->addWidget(button);
        return button;
    };
    remove_ = editAction("M3 6h18M10 3h4M6 6l1 15h10l1-15m-8 4v7m4-7v7", {});
    copy_ = editAction("M8 8h12v13H8ZM15 5V3H4v13h1", {});
    fold_ = editAction("M2 8l10-5 10 5-10 5ZM2 12l10 5 10-5M2 16l10 5 10-5",
                       [this] { invokeAction(foldGroups_); });
    editTools->addStretch();
    done_ = InputControls::button(editBar_, {}, [this] { invokeAction(finishEditing_); });
    done_->setFixedSize(52, 32);
    editTools->addWidget(done_);
    header->addWidget(editBar_, 0, 0, 1, 3);
    editBar_->hide();
    frame_ = new WindowFrame(this, bar, editBar_, header);
    feedback_ = new QLabel(central);
    feedback_->setObjectName("catalogFeedback");
    feedback_->setTextFormat(Qt::PlainText);
    feedback_->setWordWrap(true);
    feedback_->setStyleSheet("padding:10px 14px 0;");
    feedback_->hide();
    right->addWidget(feedback_);
    // 状态与正文分开。等待时撤销普通操作，仍允许归还重试和读屏。
    shutdownStatus_ = new QWidget(central);
    shutdownStatus_->setObjectName("shutdownStatus");
    shutdownStatus_->hide();
    auto* status = new QHBoxLayout(shutdownStatus_);
    status->setContentsMargins(14, 10, 14, 0);
    status->setSpacing(10);
    shutdownMessage_ = new QLabel(shutdownStatus_);
    shutdownMessage_->setObjectName("shutdownMessage");
    shutdownMessage_->setTextFormat(Qt::PlainText);
    shutdownMessage_->setWordWrap(true);
    shutdownMessage_->setMinimumHeight(32);
    status->addWidget(shutdownMessage_, 1);
    retryRelease_ = InputControls::button(shutdownStatus_, {}, [this] {
        if (closeFailed_ && !QApplication::activeModalWidget())
            retryClose();
    });
    retryRelease_->setObjectName("retryProxyRelease");
    retryRelease_->setFixedSize(72, 32);
    retryRelease_->setEnabled(false);
    retryRelease_->hide();
    status->addWidget(retryRelease_);
    right->addWidget(shutdownStatus_);
    stack_ = new QStackedWidget(central);
    right->addWidget(stack_, 1);
    stack_->setContentsMargins(14, 14, 14, 0);
    auto shortcut = [this](const QKeySequence& sequence, auto member) {
        auto* key = new QShortcut(sequence, this);
        key->setAutoRepeat(false);
        connect(key, &QShortcut::activated, this, [this, member] {
            if (closeRequested_)
                return;
            if (finishEditing_) {
                if (member == &PageActions::escape)
                    invokeAction(finishEditing_);
                return;
            }
            invokeAction(actions_.*member);
        });
    };
    shortcut(Qt::CTRL | Qt::Key_Return, &PageActions::connect);
    shortcut(Qt::CTRL | Qt::Key_Enter, &PageActions::connect);
    shortcut(Qt::CTRL | Qt::Key_F, &PageActions::search);
    auto* addShortcut = new QShortcut(Qt::ALT | Qt::Key_N, this);
    addShortcut->setAutoRepeat(false);
    connect(addShortcut, &QShortcut::activated, add_, &QToolButton::click);
    shortcut(Qt::ALT | Qt::Key_T, &PageActions::testAll);
    shortcut(Qt::Key_Escape, &PageActions::escape);
    retranslate();
}

void DesktopShell::refreshAppearance() {
    centralWidget()->setStyleSheet(QStringLiteral("#desktop{background:%1;}").arg(theme::canvas()));
    sidebar_->setStyleSheet(QStringLiteral("#sidebar{background:%1;border-right:1px solid %2;}")
                                .arg(theme::sidebar(), theme::border()));
    title_->parentWidget()->setStyleSheet(
        QStringLiteral("#titleBar{background:%1;border-bottom:1px solid %2;}")
            .arg(theme::surface(), theme::border()));
    title_->setStyleSheet(QStringLiteral("color:%1;font-weight:600;").arg(theme::text()));
    back_->setIcon(InputControls::icon("M15 4l-8 8 8 8", theme::control()));
    add_->setIcon(InputControls::icon("M12 5v14M5 12h14", theme::control()));
    for (std::size_t i = 0; i < navigation_.size(); ++i) {
        auto icon = InputControls::icon(items[i].path, theme::secondary());
        const auto active = InputControls::icon(items[i].path, theme::accent());
        icon.addPixmap(active.pixmap(76, 76), QIcon::Normal, QIcon::On);
        navigation_[i]->setIcon(icon);
        InputControls::refreshButton(navigation_[i]);
    }
    for (auto* button : {back_, add_, save_, remove_, copy_, fold_, done_, retryRelease_}) {
        InputControls::refreshButton(button);
        auto path = button->property("glyphPath").toByteArray();
        if (!path.isEmpty())
            button->setIcon(InputControls::icon(path, theme::icon()));
    }
    frame_->refresh();
}

void DesktopShell::retranslate() {
    refreshAppearance();
    if (closeRequested_)
        setCloseFailure(closeFailed_);
    for (std::size_t i = 0; i < navigation_.size(); ++i)
        label(navigation_[i], uiText(items[i].chinese, items[i].english));
    label(back_, uiText("返回", "Back"));
    label(add_,
          addingProfile_ ? uiText("添加配置", "Add profile") : uiText("添加节点", "Add node"));
    label(save_, uiText("保存", "Save"));
    label(remove_, uiText("删除", "Delete"));
    label(copy_, uiText("复制", "Copy"));
    label(fold_, groupsExpanded_ ? uiText("折叠", "Collapse") : uiText("展开", "Expand"));
    label(done_, uiText("完成", "Done"));
    // 文本和图标共用一行。按较长的折叠动作预留宽度，展开时不会推动相邻按钮。
    remove_->setFixedWidth(usesEnglish() ? 90 : 76);
    copy_->setFixedWidth(usesEnglish() ? 84 : 76);
    fold_->setFixedWidth(usesEnglish() ? 106 : 76);
    done_->setFixedWidth(usesEnglish() ? 60 : 52);
}

void DesktopShell::mount(Section section, const QString& title, std::unique_ptr<QWidget> body,
                         PageActions actions, bool hasNodeList) {
    setListEditing({});
    actions_ = std::move(actions);
    const bool subpage = bool(actions_.back);
    if (subpage) {
        // 与标题返回走同一路径，根页的退出搜索动作不能越过子页。
        actions_.escape = actions_.back;
    }
    setFeedback({});
    for (int i = 0; i < 4; ++i) {
        if (items[i].section == section) {
            navigation_[i]->setChecked(true);
        }
    }
    title_->setAccessibleName(title);
    title_->setText(title);
    const auto mark = theme::isLight() ? ":/brand/lockup.svg" : ":/brand/lockup-dark.svg";
    if (title == "nuclearboat" && QResource(mark).isValid()) {
        const auto logo = QIcon(mark).pixmap({122, 19}, devicePixelRatioF());
        if (!logo.isNull()) {
            title_->setPixmap(logo);
        }
    }
    back_->setVisible(subpage);
    save_->setVisible(subpage && (actions_.showSave || actions_.save));
    add_->setVisible(!subpage && (section == Section::Home || section == Section::Config));
    addingProfile_ = section == Section::Config;
    label(add_,
          addingProfile_ ? uiText("添加配置", "Add profile") : uiText("添加节点", "Add node"));
    setCanAdd(true);
    setCanSave(true);
    // 空目录与节点列表同属首页，只有节点列表为右侧滚动条收窄留白。
    stack_->setContentsMargins(14, 14, hasNodeList ? 9 : 14, 0);
    if (auto* previous = stack_->currentWidget()) {
        // 导航可能由旧正文中的按钮发起，返回事件循环后再析构发送方。
        previous->setEnabled(false);
        stack_->removeWidget(previous);
        previous->deleteLater();
    }
    stack_->addWidget(body.release());
}

BodyPosition DesktopShell::position() const {
    return actions_.capturePosition ? actions_.capturePosition() : BodyPosition{};
}

void DesktopShell::restorePosition(BodyPosition position) {
    if (QApplication::activeModalWidget()) {
        return;
    }
    if (const auto restore = actions_.restorePosition) {
        restore(position);
    } else {
        focusBody();
    }
}

void DesktopShell::focusBody() {
    auto* body = stack_->currentWidget();
    if (!body || QApplication::activeModalWidget()) {
        return;
    }
    // 按 Tab 顺序寻找本次正文的入口，跳过已卸载的正文和当前隐藏、禁用的操作。
    auto* entry = body;
    do {
        if ((entry == body || body->isAncestorOf(entry)) && entry->isVisibleTo(this) &&
            entry->isEnabled() && (entry->focusPolicy() & Qt::TabFocus)) {
            entry->setFocus(Qt::OtherFocusReason);
            return;
        }
        entry = entry->nextInFocusChain();
    } while (entry != body);
    for (auto* action : {back_, add_, save_}) {
        if (action->isVisibleTo(this) && action->isEnabled()) {
            action->setFocus(Qt::OtherFocusReason);
            return;
        }
    }
}

bool DesktopShell::focusSave() {
    if (QApplication::activeModalWidget() || !save_->isVisible() || !save_->isEnabled()) {
        return false;
    }
    save_->setFocus(Qt::OtherFocusReason);
    return true;
}

void DesktopShell::setCanAdd(bool enabled) {
    // Alt+N 也经按钮派发，隐藏的标题动作不得接收快捷键。
    add_->setEnabled(enabled && !add_->isHidden() && bool(actions_.add));
}

void DesktopShell::setCanSave(bool enabled) {
    save_->setEnabled(enabled && !save_->isHidden() && bool(actions_.save));
}

void DesktopShell::setConnectionActions(std::function<void()> toggleConnection,
                                        std::function<void()> testAll) {
    actions_.connect = std::move(toggleConnection);
    actions_.testAll = std::move(testAll);
}

void DesktopShell::setListEditing(std::function<void()> finish, std::function<void()> fold,
                                  bool expanded) {
    if (!finish && !finishEditing_)
        return;
    finishEditing_ = std::move(finish);
    foldGroups_ = std::move(fold);
    groupsExpanded_ = expanded;
    label(fold_, expanded ? uiText("折叠", "Collapse") : uiText("展开", "Expand"));
    fold_->setEnabled(bool(foldGroups_));
    title_->setVisible(!finishEditing_);
    add_->setVisible(!finishEditing_);
    editBar_->setVisible(bool(finishEditing_));
}

void DesktopShell::setFeedback(const QString& text, FeedbackTone tone) {
    auto colors = feedback_->palette();
    colors.setColor(QPalette::WindowText, tone == FeedbackTone::Progress ? QColor(theme::progress())
                                                                         : QColor(theme::error()));
    feedback_->setPalette(colors);
    feedback_->setText(text);
    feedback_->setVisible(!closeRequested_ && !text.isEmpty());
}

void DesktopShell::resizeEvent(QResizeEvent* event) {
    sidebar_->setFixedWidth(qBound(174, qRound(event->size().width() * .247), 246));
    QMainWindow::resizeEvent(event);
}

void DesktopShell::closeEvent(QCloseEvent* event) {
    if (closeAllowed_) {
        event->accept();
        return;
    }
    event->ignore();
    if (!closeRequested_ && requestClose_) {
        closeRequested_ = true;
        sidebar_->setEnabled(false);
        title_->parentWidget()->setEnabled(false);
        stack_->setEnabled(false);
        feedback_->hide();
        shutdownStatus_->show();
        setCloseFailure(false);
        requestClose_();
    } else {
        retryClose();
    }
}

void DesktopShell::retryClose() {
    if (closeRequested_ && !closeAllowed_ && retryClose_) {
        setCloseFailure(false);
        const auto retry = retryClose_;
        retry();
    }
}

void DesktopShell::setCloseRetry(std::function<void()> retry) {
    retryClose_ = std::move(retry);
    if (closeRequested_)
        setCloseFailure(closeFailed_);
}

void DesktopShell::setCloseFailure(bool failed) {
    if (!closeRequested_ || closeAllowed_)
        return;
    closeFailed_ = failed;
    shutdownMessage_->setText(
        failed ? uiText("系统代理恢复未确认", "System proxy restoration unconfirmed.")
               : uiText("正在安全退出", "Closing safely"));
    shutdownMessage_->setAccessibleName(shutdownMessage_->text());
    shutdownMessage_->setStyleSheet(
        QStringLiteral("color:%1;").arg(failed ? theme::error() : theme::text()));
    label(retryRelease_, uiText("重试", "Retry"));
    const bool enabled = failed && retryClose_;
    retryRelease_->setEnabled(enabled);
    retryRelease_->setVisible(enabled);
    if (enabled)
        retryRelease_->setFocus(Qt::OtherFocusReason);
}

void DesktopShell::allowClose() {
    if (closeRequested_ && !closeAllowed_) {
        closeAllowed_ = true;
        close();
    }
}
} // namespace nuclearboat::ui::containers
