// M08 · ui/containers/form-dialog · SYS-03　异步模态外壳，拒绝重复交付结果。
// 验证　tests/ui/containers/form-dialog/form-dialog.unit-tests.cpp
#pragma once

#include <QDialog>
#include <QPointer>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

class QToolButton;
class QScrollArea;
class QHBoxLayout;

namespace nuclearboat::ui::containers {
class FormDialog final : public QDialog {
public:
    struct DetailRow {
        QString label;
        QString value;
    };
    // 窄窗详情共用两列，正文只接受纯文本。
    [[nodiscard]] static std::unique_ptr<QWidget> detailRows(const QString& name,
                                                             const std::vector<DetailRow>& rows);
    // 由窗口持有，调用 open 异步打开。默认禁止确认，待页面授权。
    FormDialog(QWidget& window, const QString& title, std::unique_ptr<QWidget> body);
    void setCanConfirm(bool enabled);
    void setCanCancel(bool enabled);
    // 已提交时只转交一次取消意图，保留弹窗等待原操作结果。
    void setPendingCancel(std::function<void()> request);
    // 确认对象失效后不可再授权。新对象需要独立的弹窗和结束回调。
    void revokeConfirmation();
    void setConfirmText(const QString& text);
    // 破坏性操作先聚焦取消，打开弹窗所用按键不能直接确认。
    void focusCancel();
    // 与确认互斥的独立操作。交付一次后由调用方撤下当前对话框。
    void setSecondaryAction(const QString& id, const QString& text, std::function<void()> action);
    // 首次确认只发起预览。失败可重新授权重试，成功替换正文后才允许结束并交付。
    void setPreviewAction(std::function<void()> preview);
    void setPreviewPending(const QString& status);
    // 传入 submit 时等待保存结果，由上层在取得目录投影后再关闭弹窗。
    void showPreview(const QString& title, std::unique_ptr<QWidget> body, const QString& action,
                     std::function<void()> submit = {});
    // 已完成的操作只允许关闭结果。关闭不会再次提交或撤销已完成的写入。
    void setCloseOnly();
    // 列表按稳定 ID 恢复，普通控件用弱引用。任一路径失败才请求同区入口。
    void setFocusAnchor(std::function<bool()> restore);
    void setFocusFallback(std::function<void()> fallback);
    void done(int result) override;

private:
    QPointer<QWidget> trigger_;
    std::function<bool()> restoreAnchor_;
    std::function<void()> focusFallback_;
    QToolButton* cancel_;
    QToolButton* confirm_;
    QHBoxLayout* footer_;
    QToolButton* secondary_{};
    QScrollArea* scroll_;
    std::function<void()> preview_;
    std::function<void()> pendingCancel_;
    bool confirmationRevoked_ = false;
    bool finished_ = false;
};
} // namespace nuclearboat::ui::containers
