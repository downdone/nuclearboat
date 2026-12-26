// M09 · ui/components/list-row · SYS-02　按逻辑像素保留尾部插槽，文本只在剩余宽度内绘制。
// 验证　tests/ui/components/list-row/list-row.unit-tests.cpp
#pragma once

#include <QRect>
#include <QString>

class QPainter;

namespace nuclearboat::ui::components {
struct ListRowLayout {
    static constexpr int height = 38;
    QRect icon;
    QRect title;
    QRect subtitle;
    QRect trailing;
    QRect focus;

    [[nodiscard]] static ListRowLayout measure(int width, int trailingWidth, bool hasSubtitle);
    // 尾部放独立控件时，名称负责前导图标、两行文字及尾部前的留白。
    [[nodiscard]] QRect leadingArea() const { return {0, 0, trailing.left(), height}; }
    // drawText 使用纯文本路径，外部名称含 &、尖括号时仍按原文显示。
    void drawText(QPainter& painter, const QString& name, const QString& detail,
                  bool enabled) const;
};
} // namespace nuclearboat::ui::components
