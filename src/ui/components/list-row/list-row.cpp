// M09 · ui/components/list-row · SYS-02　按逻辑像素保留尾部插槽，文本只在剩余宽度内绘制。
// 验证　tests/ui/components/list-row/list-row.unit-tests.cpp
#include "list-row.hpp"
#include "desktop-theme.hpp"

#include <QColor>
#include <QFontMetrics>
#include <QPainter>

#include <algorithm>

namespace nuclearboat::ui::components {
ListRowLayout ListRowLayout::measure(int width, int trailingWidth, bool hasSubtitle) {
    constexpr int titleHeight = 17;
    constexpr int subtitleHeight = 14;
    const int textHeight = titleHeight + (hasSubtitle ? subtitleHeight : 0);
    const int top = (height - textHeight) / 2;
    const int end = std::max(0, width - trailingWidth);
    const int available = std::max(0, end - 41 - 6);
    return {{11, 9, 19, 19},
            {41, top, available, titleHeight},
            hasSubtitle ? QRect(41, top + titleHeight, available, subtitleHeight) : QRect(),
            {end, 0, width - end, height},
            {1, 1, std::max(0, width - 2), height - 2}};
}

void ListRowLayout::drawText(QPainter& painter, const QString& name, const QString& detail,
                             bool enabled) const {
    painter.save();
    auto draw = [&](const QRect& box, const QString& text, int size, const QColor& color) {
        auto font = painter.font();
        font.setPixelSize(size);
        painter.setFont(font);
        painter.setPen(color);
        const auto clipped = painter.fontMetrics().elidedText(text, Qt::ElideRight, box.width());
        painter.drawText(box, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, clipped);
    };
    draw(title, name, 14, enabled ? QColor(theme::text()) : QColor(theme::secondary()));
    if (!subtitle.isEmpty()) {
        draw(subtitle, detail, 11, QColor(theme::secondary()));
    }
    painter.restore();
}
} // namespace nuclearboat::ui::components
