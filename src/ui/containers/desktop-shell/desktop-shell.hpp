// M05 · ui/containers/desktop-shell · SYS-01、SYS-03　单窗承载四页，关闭意图必须经宿主确认。
// 验证　tests/ui/containers/desktop-shell/desktop-shell.unit-tests.cpp
#pragma once

#include <QMainWindow>
#include <QString>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>

class QLabel;
class QStackedWidget;
class QToolButton;

namespace nuclearboat::ui::containers {
// 仅在 GUI 线程转交纯值。页面按正文种类解释动作列和逻辑像素偏移。
struct BodyPosition {
    std::uint64_t groupId{}, nodeId{};
    int column{}, offset{};
};

struct PageActions {
    std::function<void()> back;
    std::function<void()> add;
    std::function<void()> connect;
    std::function<void()> search;
    std::function<void()> testAll;
    std::function<void()> save{};
    std::function<void()> escape{};
    std::function<BodyPosition()> capturePosition{};
    std::function<void(BodyPosition)> restorePosition{};
    bool showSave = false;
};

class WindowFrame;
class DesktopShell final : public QMainWindow {
public:
    enum class Section { Home, Config, Data, Settings };
    DesktopShell(std::function<void(Section)> navigate, std::function<void()> requestClose);
    // 转移正文所有权，旧页不可操作。仅带节点列表的正文缩小右留白。
    void mount(Section section, const QString& title, std::unique_ptr<QWidget> body,
               PageActions actions = {}, bool hasNodeList = false);
    // 离开前采集，新正文收到投影后恢复。导航栈始终由呈现层持有。
    [[nodiscard]] BodyPosition position() const;
    void restorePosition(BodyPosition position);
    void focusBody();
    // 编辑器已恢复保存资格时才交还焦点，失败由页面请求同区入口。
    [[nodiscard]] bool focusSave();
    // 持久控件仅换文案。正文和页面标题由 M11 用同一语言重新投影。
    void retranslate();
    void allowClose();
    void setCloseRetry(std::function<void()> retry);
    void setCloseFailure(bool failed);
    void setCanSave(bool enabled);
    void setCanAdd(bool enabled);
    // 复用正文时只替换当前意图。空回调仍由窗口接收按键，防止回车误激活列表行。
    void setConnectionActions(std::function<void()> toggleConnection,
                              std::function<void()> testAll);
    void setListEditing(std::function<void()> finish, std::function<void()> fold = {},
                        bool expanded = true);
    enum class FeedbackTone { Error, Progress };
    void setFeedback(const QString& text, FeedbackTone tone = FeedbackTone::Error);

private:
    void closeEvent(QCloseEvent* event) override;
    void retryClose();
    void resizeEvent(QResizeEvent* event) override;
    void refreshAppearance();
    WindowFrame* frame_;
    QWidget* sidebar_;
    std::array<QToolButton*, 4> navigation_{};
    QLabel* title_;
    QLabel* feedback_;
    QWidget* shutdownStatus_;
    QLabel* shutdownMessage_;
    QToolButton* retryRelease_;
    QToolButton* back_;
    QToolButton* add_;
    QToolButton* save_;
    QStackedWidget* stack_;
    QWidget* editBar_;
    QToolButton* remove_;
    QToolButton* copy_;
    QToolButton* fold_;
    QToolButton* done_;
    bool groupsExpanded_ = true;
    bool addingProfile_ = false;
    std::function<void()> finishEditing_, foldGroups_;
    PageActions actions_;
    std::function<void()> requestClose_;
    std::function<void()> retryClose_;
    bool closeRequested_ = false;
    bool closeAllowed_ = false;
    bool closeFailed_ = false;
};
} // namespace nuclearboat::ui::containers
