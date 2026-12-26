// M07 · ui/containers/grouped-list ·
// SYS-02　静态分组入口使用单一视口，回调绑定展示项，不按位置派发。
// 验证　tests/ui/containers/grouped-list/grouped-list.unit-tests.cpp
#include "grouped-list.hpp"
#include "desktop-theme.hpp"

#include "input-controls.hpp"
#include "list-row.hpp"

#include <QHeaderView>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStandardItemModel>
#include <QStyledItemDelegate>

#include <algorithm>
#include <utility>

namespace nuclearboat::ui::containers {
namespace {
using components::InputControls;
using components::ListRowLayout;

enum RowRole {
    Heading = GroupedList::HeadingRole,
    Indicator = GroupedList::IndicatorRole,
    First,
    Last,
    Gap,
    Detail,
    Value,
    HasAction
};

// V5 的静态图标轮廓。图标在创建展示项时栅格化，不在滚动重绘时解析。
QByteArray iconPath(ItemSymbol symbol) {
    switch (symbol) {
    case ItemSymbol::Database:
        return "M4 6a8 3 0 1 0 16 0 8 3 0 1 0-16 0M4 6v12a8 3 0 0 0 16 0V6M4 12a8 3 0 0 0 16 0";
    case ItemSymbol::None:
        return {};
    case ItemSymbol::Link:
        return "M10 14a5 5 0 0 0 7 0l3-3a5 5 0 0 0-7-7l-2 2m3 4a5 5 0 0 0-7 0l-3 3a5 5 0 0 0 7 "
               "7l2-2";
    case ItemSymbol::Server:
        return "M3 4h18v6H3zm0 10h18v6H3zM6 7h.5M6 17h.5";
    case ItemSymbol::Scan:
        return "M3 8V5q0-2 2-2h3m8 0h3q2 0 2 2v3m0 8v3q0 2-2 2h-3m-8 0H5q-2 0-2-2v-3M4 12h16";
    case ItemSymbol::Download:
        return "M12 4v16m-6-6 6 6 6-6";
    case ItemSymbol::History:
        return "M3 10a9 9 0 1 1 .8 6M3 5v5h5m4-3v6l3 2";
    case ItemSymbol::Cloud:
        return "M7 18a5 5 0 1 1 0-10 6 6 0 0 1 11.5 2A4 4 0 1 1 18 18z";
    case ItemSymbol::Flask:
        return "M8 3h8m-6 0v7l-7 10q0 1 1 1h16q1 0 1-1l-7-10V3M7 15h10";
    case ItemSymbol::File:
        return "M5 3h9l5 5v13H5ZM14 3v6h5m-11 4h8m-8 4h5";
    case ItemSymbol::Layers:
        return "m12 3 10 5-10 5L2 8ZM2 12l10 5 10-5M2 16l10 5 10-5";
    case ItemSymbol::Flag:
        return "M5 22V3h14l-3 5 3 5H5";
    case ItemSymbol::Copy:
        return "M8 8h12v13H8ZM15 5V3H4v13h1";
    case ItemSymbol::Upload:
        return "M12 20V4m-6 6 6-6 6 6";
    case ItemSymbol::Trash:
        return "M3 6h18M10 3h4M6 6l1 15h10l1-15m-8 4v7m4-7v7";
    case ItemSymbol::Chart:
        return "M2 19 8 8l5 6 5-10 4 4";
    case ItemSymbol::Monitor:
        return "M2 5q0-1 1-1h18q1 0 1 1v11q0 1-1 1H3q-1 0-1-1ZM8 21h8m-4-4v4";
    case ItemSymbol::Sun:
        return "M17 12a5 5 0 1 1-10 0 5 5 0 1 1 10 0M12 2v2m0 16v2M2 12h2m16 0h2"
               "M5 5l1.5 1.5m11 11L19 19M5 19l1.5-1.5m11-11L19 5";
    case ItemSymbol::Globe:
        return "M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0M2 12h20M12 2C6 5 6 19 12 22 18 19 18 5 12 "
               "2Z";
    case ItemSymbol::Folder:
        return "M3 7V6q0-2 2-2h5l2 2h7q2 0 2 2v10q0 2-2 2H5q-2 0-2-2ZM3 9h18";
    case ItemSymbol::Bell:
        return "M3 18q3-3 3-9a6 6 0 1 1 12 0q0 6 3 9H3ZM10 21h4";
    case ItemSymbol::Route:
        return "M3 6h3q2 0 4 4l2 4q2 4 5 4h4m-3-3 3 3-3 3M3 18h3q2 0 3.4-3M13 9q1.4-3 4-3h4m-3-3 3 "
               "3-3 3";
    case ItemSymbol::Compass:
        return "M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0M16.4 7.6l-2.6 6.2-6.2 2.6 2.6-6.2Z";
    case ItemSymbol::Info:
        return "M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0M12 11v5M12 8v.3";
    }
    return {};
}

class ActionItem final : public QStandardItem {
public:
    explicit ActionItem(ActionRow row)
        : QStandardItem(row.symbol == ItemSymbol::None
                            ? QIcon{}
                            : InputControls::icon(iconPath(row.symbol), theme::icon()),
                        row.name),
          activate(std::move(row.activate)) {
        setFlags(activate || row.objectId ? Qt::ItemIsEnabled | Qt::ItemIsSelectable
                                          : Qt::NoItemFlags);
        setData(bool(activate), HasAction);
        setData(row.objectId, GroupedList::ObjectIdRole);
        setData(row.defaultMark, GroupedList::DefaultMarkRole);
        setData(row.detail, Detail);
        setAccessibleText(row.objectId ? row.name + " " + row.status : row.name);
        setData(row.value, Value);
        setData(static_cast<int>(row.indicator), Indicator);
        setAccessibleDescription(!row.status.isEmpty() ? row.status
                                 : row.value.isEmpty() ? row.detail
                                                       : row.value);
    }

    std::function<void()> activate;
};

int topInset(const QModelIndex& index) {
    if (index.column())
        return topInset(index.siblingAtColumn(0));
    return index.data(Gap).toInt() + (index.data(Heading).toString().isEmpty() ? 0 : 24);
}

class ActionDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override {
        return {0, topInset(index) + ListRowLayout::height};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const int width = option.rect.width();
        const int inset = topInset(index);
        painter->translate(option.rect.topLeft() + QPoint(0, inset));
        const auto heading = index.data(Heading).toString();
        if (!heading.isEmpty()) {
            painter->save();
            auto font = painter->font();
            font.setPixelSize(13);
            painter->setFont(font);
            painter->setPen(QColor(theme::secondary()));
            painter->drawText(QRect(13, -24, width - 26, 20), Qt::AlignVCenter, heading);
            painter->restore();
        }
        const auto detail = index.data(Detail).toString();
        const auto indicator = static_cast<RowIndicator>(index.data(Indicator).toInt());
        const bool isSwitch =
            indicator == RowIndicator::SwitchOn || indicator == RowIndicator::SwitchOff;
        const auto value = isSwitch ? QString{} : index.data(Value).toString();
        const bool enabled = index.flags().testFlag(Qt::ItemIsEnabled);
        const bool actionable = enabled && index.data(HasAction).toBool();
        // 已选行即使禁止重复提交，值文字右侧仍需给勾选留位。
        const int valueInset = enabled || indicator == RowIndicator::Selected ? 34 : 14;
        auto valueFont = painter->font();
        valueFont.setPixelSize(14);
        const QFontMetrics metrics(valueFont);
        // 开关占 40 像素，右侧留 11 像素；行名省略点必须落在开关左侧。
        constexpr int switchSpan = 51;
        const auto span = isSwitch ? switchSpan
                          : value.isEmpty()
                              ? 34
                              : qMin(width / 2, valueInset + metrics.horizontalAdvance(value) + 3);
        auto row = ListRowLayout::measure(width, span, !detail.isEmpty());
        const auto icon = index.data(Qt::DecorationRole).value<QIcon>();
        if (icon.isNull()) {
            // 配置名称与事实副行共用左边距。无论是否默认，都保留圆点的位置。
            const int left = index.data(GroupedList::ObjectIdRole).toULongLong() ? 20 : 13;
            row.title.setLeft(left);
            if (!detail.isEmpty())
                row.subtitle.setLeft(left);
        }
        const auto main = index.siblingAtColumn(0);
        const bool first = main.data(First).toBool();
        const bool last = main.data(Last).toBool();
        const bool split = main.siblingAtColumn(1).data(HasAction).isValid();
        const bool hover = actionable && option.state.testFlag(QStyle::State_MouseOver);
        painter->setClipRect(0, 0, width, ListRowLayout::height);
        painter->setPen(Qt::NoPen);
        painter->setBrush(hover ? QColor(theme::hover()) : QColor(theme::surface()));
        painter->drawRoundedRect(QRect(0, 0, width, ListRowLayout::height)
                                     .adjusted(index.column() ? -8 : 0, first ? 0 : -8,
                                               split && !index.column() ? 8 : 0, last ? 0 : 8),
                                 8, 8);
        if (!first) {
            painter->setPen(QColor(theme::border()));
            painter->drawLine(index.column() ? 0 : row.title.x(), 0, width, 0);
        }
        if (index.column()) {
            icon.paint(painter, QRect((width - 20) / 2, 9, 20, 20), Qt::AlignCenter,
                       enabled ? QIcon::Normal : QIcon::Disabled);
            if (enabled && option.state.testFlag(QStyle::State_HasFocus)) {
                painter->setBrush(Qt::NoBrush);
                painter->setPen(QPen(QColor(theme::accent()), 2));
                painter->drawRoundedRect(row.focus, 7, 7);
            }
            painter->restore();
            return;
        }
        if (!icon.isNull())
            icon.paint(painter, row.icon);
        if (index.data(GroupedList::DefaultMarkRole).toBool()) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(theme::marker()));
            painter->drawEllipse(QPoint(11, 19), 4, 4);
        }
        if (indicator == RowIndicator::Selected) {
            painter->setPen(QPen(QColor(theme::accent()), 2, Qt::SolidLine, Qt::RoundCap));
            painter->drawLine(width - 26, 19, width - 22, 23);
            painter->drawLine(width - 22, 23, width - 14, 14);
        } else if (isSwitch) {
            const bool on = indicator == RowIndicator::SwitchOn;
            painter->setPen(Qt::NoPen);
            painter->setBrush(on ? QColor(theme::switchOn()) : QColor(theme::track()));
            painter->drawRoundedRect(QRect(width - switchSpan, 7, 40, 24), 12, 12);
            painter->setBrush(Qt::white);
            painter->drawEllipse(QRect(width - (on ? 33 : 49), 9, 20, 20));
        }
        row.drawText(*painter, index.data().toString(), detail,
                     enabled || indicator == RowIndicator::Selected);
        if (!value.isEmpty()) {
            const auto box = row.trailing.adjusted(0, 0, -valueInset, 0);
            painter->setFont(valueFont);
            painter->setPen(enabled ? QColor(theme::value()) : QColor(theme::secondary()));
            painter->drawText(box, Qt::AlignVCenter | Qt::AlignRight,
                              metrics.elidedText(value, Qt::ElideRight, box.width()));
        }
        if (actionable && indicator == RowIndicator::Default) {
            painter->setPen(QPen(QColor(theme::secondary()), 1.2));
            const QPoint center(width - 18, row.trailing.center().y());
            painter->drawLine(center + QPoint(-2, -4), center + QPoint(2, 0));
            painter->drawLine(center + QPoint(2, 0), center + QPoint(-2, 4));
        }
        if (enabled && option.state.testFlag(QStyle::State_HasFocus)) {
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(QColor(theme::accent()), 2));
            painter->drawRoundedRect(row.focus, 7, 7);
        }
        painter->restore();
    }
};
} // namespace

GroupedList::GroupedList(std::vector<ActionGroup> groups, QWidget* parent) : QTreeView(parent) {
    setFrameShape(QFrame::NoFrame);
    setHeaderHidden(true);
    setRootIsDecorated(false);
    setIndentation(0);
    setUniformRowHeights(false);
    setSelectionMode(QAbstractItemView::NoSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setMouseTracking(true);
    setTabKeyNavigation(true);
    setStyleSheet(
        QStringLiteral("QTreeView{background:%1;border:0;outline:0;}"
                       "QScrollBar:vertical{background:%1;width:7px;}"
                       "QScrollBar::handle:vertical{background:%2;border-radius:3px;}"
                       "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:%1;}"
                       "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}")
            .arg(theme::canvas(), theme::thumb()));
    const bool split = std::ranges::any_of(groups, [](const auto& group) {
        return std::ranges::any_of(group.rows,
                                   [](const auto& row) { return !row.detailsName.isEmpty(); });
    });
    auto* model = new QStandardItemModel(0, split ? 2 : 1, this);
    bool hasFocusableRows = false;
    for (auto& group : groups) {
        for (auto& row : group.rows) {
            ActionItem* details = nullptr;
            if (!row.detailsName.isEmpty()) {
                details = new ActionItem(
                    {std::move(row.detailsName), ItemSymbol::Info, std::move(row.showDetails)});
                details->setData(row.objectId, ObjectIdRole);
            }
            auto* item = new ActionItem(std::move(row));
            const bool first = &row == &group.rows.front();
            item->setData(first, First);
            item->setData(&row == &group.rows.back(), Last);
            if (first) {
                item->setData(group.heading, Heading);
                item->setData(model->rowCount() > 0 ? 13 : 0, Gap);
            }
            hasFocusableRows |= item->isEnabled();
            if (details)
                model->appendRow({item, details});
            else
                model->appendRow(item);
        }
    }
    setModel(model);
    if (split) {
        // 标题行和普通入口仍横跨整个视口。详情单独占一列，允许键盘独立聚焦。
        header()->setStretchLastSection(false);
        header()->setSectionResizeMode(0, QHeaderView::Stretch);
        header()->setSectionResizeMode(1, QHeaderView::Fixed);
        header()->resizeSection(1, 38);
        for (int row = 0; row < model->rowCount(); ++row)
            if (!model->item(row, 1))
                setFirstColumnSpanned(row, {}, true);
    }
    setFocusPolicy(hasFocusableRows ? Qt::StrongFocus : Qt::NoFocus);
    setItemDelegate(new ActionDelegate(this));
}

void GroupedList::triggerAction(const QModelIndex& index) {
    if (!isEnabled() || !index.isValid() || !index.flags().testFlag(Qt::ItemIsEnabled) ||
        !index.data(HasAction).toBool()) {
        return;
    }
    auto* item = static_cast<QStandardItemModel*>(model())->itemFromIndex(index);
    auto action = static_cast<ActionItem*>(item)->activate;
    if (action) {
        action();
    }
}

void GroupedList::mouseReleaseEvent(QMouseEvent* event) {
    const auto index = indexAt(event->pos());
    const bool activate = event->button() == Qt::LeftButton && index == currentIndex() &&
                          event->pos().y() >= visualRect(index).top() + topInset(index);
    QTreeView::mouseReleaseEvent(event);
    if (activate) {
        triggerAction(index);
    }
}

void GroupedList::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
        event->key() == Qt::Key_Space) {
        if (InputControls::acceptsActivationKey(*event)) {
            triggerAction(currentIndex());
        }
        return;
    }
    QTreeView::keyPressEvent(event);
}
} // namespace nuclearboat::ui::containers
