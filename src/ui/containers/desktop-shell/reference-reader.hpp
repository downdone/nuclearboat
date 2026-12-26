// M05 · 在窗口正文展示内置 Markdown。无浏览历史、地址栏和写入动作。
// 验证　desktop-shell.unit-tests.cpp、I2
#pragma once
#include <QTextEdit>
namespace nuclearboat::ui::containers {
class ReferenceReader final : public QTextEdit {
public:
    ReferenceReader(const QString& title, QString markdown);

protected:
    QVariant loadResource(int, const QUrl&) override;
};
} // namespace nuclearboat::ui::containers
