// M07 · ui/containers/grouped-list · SYS-02、HOME-03、HOME-06
// 按稳定 ID 和列语义派发，不按显示名称查找。验证见 grouped-list.unit-tests.cpp。
#include "node-list.hpp"
#include "desktop-text.hpp"
#include "desktop-theme.hpp"

#include "input-controls.hpp"
#include "list-row.hpp"
#include "node-accessibility.hpp"
#include "node-tree-model.hpp"

#include <QAction>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMap>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResource>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace nuclearboat::ui::containers {
namespace {
using components::InputControls;
using components::ListRowLayout;

using enum NodeTreeModel::Column;
using enum NodeTreeModel::Role;

const QByteArray refreshIcon = "M21 11a9 9 0 1 0-2 7M21 4v7h-7";

int groupInset(const QModelIndex& index) {
    return !index.parent().isValid() && index.row() > 0 ? 13 : 0;
}

class NodeDelegate final : public QStyledItemDelegate {
public:
    explicit NodeDelegate(QObject* parent) : QStyledItemDelegate(parent) {}
    bool pointerInput{};

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override {
        return {0, ListRowLayout::height + groupInset(index)};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override {
        const int width = option.rect.width();
        const bool group = !index.parent().isValid();
        const auto name = index.siblingAtColumn(Name);
        const bool editing = name.data(Editing).toBool();
        const auto checked = name.data(Qt::CheckStateRole).toInt();
        const bool selected = !editing && checked == Qt::Checked;
        const auto detail = name.data(Subtitle).toString();
        auto row = ListRowLayout::measure(
            width, group || editing || !name.data(Favorite).toBool() ? 0 : 22, !detail.isEmpty());
        if (editing) {
            row.icon.translate(30, 0);
            row.title.setLeft(row.title.x() + 30);
            if (!detail.isEmpty())
                row.subtitle.setLeft(row.subtitle.x() + 30);
        }
        const bool open = group && name.data(Expanded).toBool();
        const bool last = group ? !open || !index.model()->rowCount(name)
                                : index.row() + 1 == index.model()->rowCount(index.parent());
        painter->save();
        painter->translate(option.rect.topLeft() + QPoint(0, groupInset(index)));
        painter->setRenderHint(QPainter::Antialiasing);
        const QRect cell(0, 0, width, ListRowLayout::height);
        painter->setClipRect(cell);
        painter->setPen(Qt::NoPen);
        painter->setBrush(selected ? QColor(theme::activeRow()) : QColor(theme::surface()));
        painter->drawRoundedRect(cell.adjusted(index.column() == Name ? 0 : -8, group ? 0 : -8,
                                               index.column() == Details ? 0 : 8, last ? 0 : 8),
                                 8, 8);
        if (!group) {
            painter->setPen(QColor(theme::border()));
            painter->drawLine(index.column() == Name ? row.title.x() : 0, 0, width, 0);
        }
        if (index.column() == Name) {
            if (editing) {
                const bool marked = checked != Qt::Unchecked;
                painter->setBrush(marked ? QBrush(QColor(theme::checked())) : QBrush(Qt::NoBrush));
                painter->setPen(
                    QPen(marked ? QColor(theme::checked()) : QColor(theme::outline()), 1.3));
                painter->drawEllipse(QRect(12, 11, 16, 16));
                if (marked) {
                    painter->setPen(QPen(Qt::white, 1.6, Qt::SolidLine, Qt::RoundCap));
                    if (checked == Qt::Checked) {
                        painter->drawLine(16, 19, 19, 22);
                        painter->drawLine(19, 22, 24, 16);
                    } else
                        painter->drawLine(16, 19, 24, 19);
                }
            }
            if (group) {
                (open ? expanded_ : collapsed_).paint(painter, row.icon);
            } else {
                drawRegion(*painter, row.icon, index.data(RegionCode).toString());
            }
            row.drawText(*painter, index.data().toString(), detail, true);
            if (selected) {
                painter->setPen(Qt::NoPen);
                painter->setBrush(QColor(theme::marker()));
                painter->drawEllipse(QPointF(5.8, 19), 3.5, 3.5);
            }
            if (!editing && index.data(Favorite).toBool()) {
                star_.paint(painter, row.trailing);
            }
        } else if (editing && index.column() == Details) {
            painter->setPen(QPen(QColor(theme::handle()), 1.2));
            for (const int y : {15, 19, 23})
                painter->drawLine(10, y, 25, y);
        } else if (group) {
            if (index.column() == Latency &&
                (index.flags().testFlag(Qt::ItemIsEnabled) ||
                 (index.data(RefreshPending).toBool() && index.data(RetryRefresh).toBool()))) {
                (index.data(RetryRefresh).toBool() ? retry_ : refresh_)
                    .paint(painter, QRect((width - 18) / 2, 10, 18, 18));
            } else if (index.column() == Details && index.flags().testFlag(Qt::ItemIsEnabled)) {
                info_.paint(painter, QRect(8, 10, 18, 18));
            }
        } else if (index.column() == Latency) {
            const auto latency = index.data(LatencyText).toString();
            auto font = painter->font();
            font.setPixelSize(13);
            painter->setFont(font);
            painter->setPen(latency == uiText("超时", "Timeout") ? QColor(theme::timeout())
                            : latency.endsWith(" ms")            ? QColor(theme::success())
                                                                 : QColor(theme::secondary()));
            painter->drawText(
                cell, Qt::AlignCenter | Qt::TextSingleLine,
                painter->fontMetrics().elidedText(latency, Qt::ElideRight, width - 4));
        } else {
            info_.paint(painter, QRect(8, 10, 18, 18));
        }
        if (!pointerInput && option.state.testFlag(QStyle::State_HasFocus)) {
            painter->setBrush(Qt::NoBrush);
            painter->setPen(QPen(QColor(theme::accent()), 2));
            painter->drawRoundedRect(row.focus, 6, 6);
        }
        painter->restore();
    }

private:
    const QIcon refresh_ = InputControls::icon(refreshIcon, theme::secondary());
    const QIcon retry_ = InputControls::icon(refreshIcon, theme::error());
    const QIcon expanded_ = InputControls::icon("M6 9l6 6 6-6", theme::secondary());
    const QIcon collapsed_ = InputControls::icon("M9 6l6 6-6 6", theme::secondary());
    const QIcon server_ =
        InputControls::icon("M3 4h18v6H3zm0 10h18v6H3zM6 7h.5M6 17h.5", theme::icon());
    // 只解析随应用分发的图标，不接受任何来自订阅的资源路径。
    const QMap<QString, QIcon> regions_ = [] {
        QMap<QString, QIcon> result;
        for (const QString code : {"JP", "HK", "SG", "US", "DE", "UK", "NL", "FR"}) {
            const QString path = ":/regions/" + code + ".svg";
            if (QResource(path).isValid()) {
                result.insert(code, QIcon(path));
            }
        }
        return result;
    }();
    void drawRegion(QPainter& painter, const QRect& box, const QString& code) const {
        const auto it = regions_.constFind(code);
        if (it == regions_.cend()) {
            server_.paint(&painter, box);
            return;
        }
        painter.save();
        QPainterPath mask;
        mask.addEllipse(QRectF(box));
        painter.setClipPath(mask, Qt::IntersectClip);
        it->paint(&painter, box);
        painter.restore();
    }
    const QIcon info_ = InputControls::icon(
        "M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0M12 11v5M12 8v.3", theme::secondary());
    const QIcon star_ =
        InputControls::icon("M12 3l3 6 6 1-4 5 1 6-6-3-6 3 1-6-4-5 6-1Z", theme::star());
};

QToolButton* toolbarAction(QWidget* parent, const QString& name, const QByteArray& icon,
                           std::function<void()> action) {
    auto* button = InputControls::button(parent, name, std::move(action));
    button->setFixedSize(30, 30);
    button->setIcon(InputControls::icon(icon, theme::secondary()));
    button->setIconSize({18, 18});
    button->setToolTip(name);
    return button;
}

QMenu* actionMenu(QWidget* parent) {
    auto* menu = new QMenu(parent);
    menu->setStyleSheet(
        QStringLiteral("QMenu{background:%1;color:%2;border:1px solid %3;}"
                       "QMenu::item{padding:6px 24px;}QMenu::item:selected{background:%4;}"
                       "QMenu::item:disabled{color:%5;}")
            .arg(theme::surface(), theme::text(), theme::border(), theme::selection(),
                 theme::disabled()));
    return menu;
}

void showMenu(QMenu* menu, QWidget* button) {
    menu->popup(
        button->mapToGlobal(QPoint(button->width() - menu->sizeHint().width(), button->height())));
}
} // namespace

class NodeList::Tree final : public QTreeView {
public:
    Tree(NodeListActions actions, QWidget* parent)
        : QTreeView(parent), model_(new NodeTreeModel(std::move(actions), this)) {
        installNodeListAccessibility(this, [this](const QModelIndex& index) { trigger(index); });
        setObjectName("nodeList");
        setAccessibleName(uiText("节点列表", "Node list"));
        setFrameShape(QFrame::NoFrame);
        setHeaderHidden(true);
        setRootIsDecorated(false);
        setIndentation(0);
        setUniformRowHeights(false);
        setSelectionMode(QAbstractItemView::NoSelection);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        setItemsExpandable(false);
        setExpandsOnDoubleClick(false);
        setStyleSheet(
            QStringLiteral(
                "QTreeView{background:%1;border:0;outline:0;}"
                "QScrollBar:vertical{background:%1;width:7px;}"
                "QScrollBar::handle:vertical{background:%2;border-radius:3px;}"
                "QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical{background:%1;}"
                "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}")
                .arg(theme::canvas(), theme::thumb()));
        setModel(model_);
        header()->setStretchLastSection(false);
        header()->setMinimumSectionSize(28);
        header()->setSectionResizeMode(Name, QHeaderView::Stretch);
        header()->setSectionResizeMode(Latency, QHeaderView::Fixed);
        header()->setSectionResizeMode(Details, QHeaderView::Fixed);
        setColumnWidth(Latency, usesEnglish() ? 84 : 62);
        setColumnWidth(Details, 38);
        setItemDelegate(delegate_);
        connect(this, &QTreeView::clicked, this, [this](const QModelIndex& index) {
            // 按下至松开之间若目录被重排，旧单元格已失效，不能触发覆盖原位置的新对象。
            if (index == pressed_) {
                trigger(index, foldHit_);
            }
        });
    }

    void present(NodeListView state) {
        const auto previous = anchorFor(currentIndex());
        // 测量中的短暂禁用不能把焦点推进详情列，否则再次按回车会打开编辑页。
        const bool measuring =
            state.measurementPending && previous.nodeId && previous.column == Latency;
        model_->present(std::move(state));
        for (int i = 0; i < model_->rowCount(); ++i) {
            const auto group = model_->index(i, Name);
            const bool open = group.data(Expanded).toBool();
            if (isExpanded(group) != open) {
                setExpanded(group, open);
            }
        }
        if (!previous.groupId && !previous.nodeId) {
            return;
        }
        // 局部回填不扫描整树，也不从搜索框或弹窗抢走焦点。
        const auto current = anchorFor(currentIndex());
        if (previous.groupId != current.groupId || previous.nodeId != current.nodeId ||
            previous.column != current.column ||
            (!measuring && !currentIndex().data(RefreshPending).toBool() &&
             !currentIndex().flags().testFlag(Qt::ItemIsEnabled)) ||
            (current.nodeId && !isExpanded(currentIndex().parent()))) {
            setCurrentIndex(resolve(previous));
        }
    }

    [[nodiscard]] NodePosition position() const {
        const auto cell = currentIndex();
        const auto rect = visualRect(cell);
        if (rect.intersects(viewport()->rect())) {
            return anchorFor(cell, rect.top());
        }
        // 纯滚动可能已让旧焦点离屏。此时只恢复滚动值，不跳回旧焦点。
        return {0, 0, Name, verticalScrollBar()->value()};
    }

    bool restorePosition(NodePosition position) {
        // 重挂后先完成树的待决布局，再使用本次投影的滚动范围。
        executeDelayedItemsLayout();
        auto* scroll = verticalScrollBar();
        const bool anchored = position.groupId || position.nodeId;
        if (!anchored) {
            scroll->setValue(position.offset);
            position = anchorFor(QTreeView::indexAt({0, 0}), scroll->value());
        }
        const auto target = resolve(position);
        if (target.isValid()) {
            setFocus(Qt::OtherFocusReason);
            setCurrentIndex(target);
            if (anchored) {
                // 排序和缩放会改变行的文档坐标，保留的是相对视口的逻辑位置。
                const auto rect = visualRect(target);
                const int bottom = std::max(0, viewport()->height() - rect.height());
                const int top = std::clamp(position.offset, 0, bottom);
                scroll->setValue(scroll->value() + rect.top() - top);
            } else {
                scroll->setValue(position.offset);
            }
        }
        return target.isValid();
    }

    void locate(std::uint64_t id) {
        const auto target = model_->findNode(id, Name);
        if (target.isValid() && isExpanded(target.parent())) {
            setFocus(Qt::OtherFocusReason);
            setCurrentIndex(target);
            scrollTo(target, QAbstractItemView::PositionAtCenter);
        }
    }

    QModelIndex indexAt(const QPoint& point) const override {
        const auto cell = QTreeView::indexAt(point);
        if (groupInset(cell) && point.y() < visualRect(cell).top() + groupInset(cell)) {
            return {};
        }
        return cell;
    }

private:
    static NodePosition anchorFor(const QModelIndex& cell, int offset = 0) {
        const bool node = cell.parent().isValid();
        return {(node ? cell.parent() : cell).data(Id).toULongLong(),
                node ? cell.data(Id).toULongLong() : 0, cell.isValid() ? cell.column() : int(Name),
                offset};
    }

    QModelIndex firstEnabled(const QModelIndex& row) const {
        for (int column = Name; column < ColumnCount; ++column) {
            const auto cell = row.siblingAtColumn(column);
            if (cell.flags().testFlag(Qt::ItemIsEnabled)) {
                return cell;
            }
        }
        return {};
    }

    QModelIndex groupEntry(const QModelIndex& group) const {
        if (auto cell = firstEnabled(group); cell.isValid()) {
            return cell;
        }
        if (isExpanded(group)) {
            for (int row = 0; row < model_->rowCount(group); ++row) {
                if (auto cell = firstEnabled(model_->index(row, Name, group)); cell.isValid()) {
                    return cell;
                }
            }
        }
        return {};
    }

    QModelIndex resolve(NodePosition anchor) const {
        const auto group = model_->findGroup(anchor.groupId);
        const auto row = anchor.nodeId ? model_->findNode(anchor.nodeId, Name) : group;
        if (row.isValid() && (!anchor.nodeId || isExpanded(row.parent()))) {
            const auto target = row.siblingAtColumn(anchor.column);
            if (target.flags().testFlag(Qt::ItemIsEnabled)) {
                return target;
            }
            if (auto cell = firstEnabled(row); cell.isValid()) {
                return cell;
            }
        }
        // 删除、折叠或撤权后先回原组，再找列表中的可用入口，绝不使用旧行号。
        if (group.isValid()) {
            if (auto cell = groupEntry(group); cell.isValid()) {
                return cell;
            }
        }
        for (int i = 0; i < model_->rowCount(); ++i) {
            if (auto cell = groupEntry(model_->index(i, Name)); cell.isValid()) {
                return cell;
            }
        }
        return {};
    }

    void trigger(const QModelIndex& index, bool fold = false) {
        // 辅助技术可能在弹窗打开前已经取得单元格操作。派发时再检查所属窗口。
        if (InputControls::acceptsInput(this) && index.model() == model_ &&
            (!index.parent().isValid() || isExpanded(index.parent()))) {
            model_->activate(index, fold);
        }
    }

    // 鼠标用行底色和圆框反馈，只有键盘/辅助技术需要额外的单元格焦点轮廓。
    void focusInEvent(QFocusEvent* event) override {
        delegate_->pointerInput = event->reason() == Qt::MouseFocusReason;
        QTreeView::focusInEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override {
        delegate_->pointerInput = true;
        viewport()->update();
        pressed_ = event->button() == Qt::LeftButton ? indexAt(event->pos()) : QModelIndex{};
        foldHit_ = event->pos().x() >= 36 && event->pos().x() < 66 && !pressed_.parent().isValid();
        QTreeView::mousePressEvent(event);
    }

    bool event(QEvent* event) override {
        if (event->type() == QEvent::KeyPress) {
            if (delegate_->pointerInput) {
                delegate_->pointerInput = false;
                viewport()->update();
            }
            auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab) {
                const bool reverse =
                    key->key() == Qt::Key_Backtab || key->modifiers().testFlag(Qt::ShiftModifier);
                auto row = currentIndex();
                int column = row.column() + (reverse ? -1 : 1);
                if (!row.isValid() && !reverse) {
                    row = model_->index(0, Name);
                }
                while (row.isValid()) {
                    while (column >= 0 && column < ColumnCount) {
                        const auto target = row.siblingAtColumn(column);
                        if (target.flags().testFlag(Qt::ItemIsEnabled)) {
                            setCurrentIndex(target);
                            return true;
                        }
                        column += reverse ? -1 : 1;
                    }
                    row = reverse ? indexAbove(row) : indexBelow(row);
                    column = reverse ? Details : Name;
                }
                return QWidget::focusNextPrevChild(!reverse);
            }
        }
        return QTreeView::event(event);
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
            event->key() == Qt::Key_Space) {
            if (InputControls::acceptsActivationKey(*event)) {
                trigger(currentIndex());
            }
            return;
        }
        QTreeView::keyPressEvent(event);
    }

    NodeTreeModel* model_;
    NodeDelegate* delegate_ = new NodeDelegate(this);
    bool foldHit_{};
    QPersistentModelIndex pressed_;
};

NodeList::NodeList(NodeListActions actions, QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    toolbar_ = new QWidget(this);
    auto* bar = toolbar_;
    bar->setObjectName("nodeToolbar");
    bar->setFixedHeight(40);
    auto* tools = new QHBoxLayout(bar);
    tools->setContentsMargins(0, 0, 8, 0);
    tools->setSpacing(1);
    tools->addStretch();
    query_ = InputControls::editor(bar, uiText("搜索节点", "Search nodes"), false);
    query_->setObjectName("nodeSearch");
    query_->setPlaceholderText(uiText("搜索节点", "Search nodes"));
    query_->setFixedSize(220, 30);
    query_->setClearButtonEnabled(true);
    if (auto* clear = query_->findChild<QToolButton*>()) {
        clear->setAccessibleName(uiText("清空搜索", "Clear search"));
        clear->setToolTip(clear->accessibleName());
    }
    query_->hide();
    tools->addWidget(query_);
    if (actions.search) {
        connect(query_, &QLineEdit::textEdited, this, actions.search);
    }
    auto* order = actionMenu(bar);
    originalOrder_ = order->addAction(uiText("添加顺序", "Order added"));
    originalOrder_->setCheckable(true);
    byName_ = order->addAction(uiText("名称排序", "Name"));
    byName_->setCheckable(true);
    byLatency_ = order->addAction(uiText("延迟升序", "Lowest latency first"));
    byLatency_->setCheckable(true);
    sort_ = toolbarAction(bar, uiText("排序", "Sort"), "M8 3v18l-4-4m4 4 4-4M16 21V3l-4 4m4-4 4 4",
                          [this, order] { showMenu(order, sort_); });
    tools->addWidget(sort_);
    connect(order, &QMenu::triggered, this, [this, sort = actions.sort](QAction* action) {
        if (sort)
            sort(action == byName_      ? NodeOrder::Name
                 : action == byLatency_ ? NodeOrder::Latency
                                        : NodeOrder::Source);
    });
    search_ =
        toolbarAction(bar, uiText("搜索", "Search"),
                      "M18 10a8 8 0 1 1-16 0 8 8 0 1 1 16 0m-2 6 5 5", [this] { focusSearch(); });
    tools->addWidget(search_);
    refreshAll_ =
        toolbarAction(bar, uiText("全部更新", "Refresh all"), refreshIcon, actions.refreshAll);
    refreshBound_ = bool(actions.refreshAll);
    refreshAll_->setObjectName("refreshAll");
    tools->addWidget(refreshAll_);
    auto* more = actionMenu(bar);
    locate_ = more->addAction(uiText("定位当前节点", "Locate current node"));
    favorites_ = more->addAction(uiText("只看收藏", "Favorites only"));
    favorites_->setCheckable(true);
    expand_ = more->addAction(uiText("全部折叠", "Collapse all"));
    edit_ = more->addAction(uiText("编辑节点列表", "Edit node list"));
    edit_->setVisible(bool(actions.editList));
    more_ =
        toolbarAction(bar, uiText("更多", "More"), "M5 11h.2v.2H5zM12 11h.2v.2H12zM19 11h.2v.2H19z",
                      [this, more] { showMenu(more, more_); });
    tools->addWidget(more_);
    finish_ = toolbarAction(bar, uiText("退出编辑", "Exit edit mode"), "M5 5l14 14M19 5 5 19",
                            [edit = actions.editList] {
                                if (edit)
                                    edit(false);
                            });
    finish_->hide();
    tools->addWidget(finish_);
    connect(more, &QMenu::triggered, this, [this, actions](QAction* action) {
        if (editing_)
            return;
        if (action == edit_ && actions.editList)
            actions.editList(true);
        else if (action == locate_ && actions.locate) {
            actions.locate();
        } else if (action == favorites_ && actions.filterFavorites) {
            actions.filterFavorites(favorites_->isChecked());
        } else if (action == expand_ && actions.expand) {
            actions.expand(!expand_->data().toBool());
        }
    });
    layout->addWidget(bar);
    tree_ = new Tree(std::move(actions), this);
    layout->addWidget(tree_, 1);
}

void NodeList::present(NodeListView state) {
    const bool changed = editing_ != state.editing;
    editing_ = state.editing;
    toolbar_->setVisible(state.showToolbar);
    more_->setVisible(!editing_);
    finish_->setVisible(editing_);
    sort_->setEnabled(!editing_);
    search_->setEnabled(!editing_);
    query_->setEnabled(!editing_);
    edit_->setEnabled(state.canEditList && !state.measurementPending && state.total > 0);
    const bool hasSubscriptions = std::ranges::any_of(state.groups, &NodeGroupView::subscription);
    const auto label = state.batchAction.isEmpty()
                           ? QString::fromUtf8(uiText("全部更新", "Refresh all"))
                           : state.batchAction;
    if (refreshAll_->accessibleName() != label) {
        refreshAll_->setAccessibleName(label);
        refreshAll_->setToolTip(label);
        refreshAll_->setIcon(InputControls::icon(
            state.batchAction.isEmpty() ? refreshIcon : QByteArray("M6 6l12 12M18 6L6 18"),
            theme::secondary()));
    }
    refreshAll_->setVisible(hasSubscriptions && refreshBound_);
    refreshAll_->setEnabled(!editing_ && hasSubscriptions && refreshBound_ && state.canRefreshAll);
    if (query_->text() != state.query) {
        query_->setText(state.query);
    }
    if (!state.query.isEmpty()) {
        query_->show();
    }
    locate_->setEnabled(state.canLocate);
    favorites_->setChecked(state.favoritesOnly);
    const bool expanded = state.groups.empty()
                              ? state.expanded
                              : std::ranges::any_of(state.groups, &NodeGroupView::expanded);
    expand_->setText(expanded ? uiText("全部折叠", "Collapse all")
                              : uiText("全部展开", "Expand all"));
    expand_->setData(expanded);
    originalOrder_->setText(hasSubscriptions ? uiText("订阅顺序", "Subscription order")
                                             : uiText("添加顺序", "Order added"));
    originalOrder_->setChecked(state.order == NodeOrder::Source);
    byName_->setChecked(state.order == NodeOrder::Name);
    byLatency_->setChecked(state.order == NodeOrder::Latency);
    tree_->present(std::move(state));
    if (changed && isVisible()) {
        if (editing_)
            tree_->setFocus(Qt::MouseFocusReason);
        else
            more_->setFocus(Qt::OtherFocusReason);
    }
}

void NodeList::focusSearch() {
    if (editing_)
        return;
    query_->show();
    query_->setFocus(Qt::ShortcutFocusReason);
    query_->selectAll();
}

NodePosition NodeList::position() const {
    return tree_->position();
}

void NodeList::restorePosition(NodePosition position) {
    if (isEnabled() && !tree_->restorePosition(position) && !toolbar_->isHidden()) {
        search_->setFocus(Qt::OtherFocusReason);
    }
}

void NodeList::exitSearch() {
    if (!query_->isHidden()) {
        query_->hide();
        search_->setFocus(Qt::ShortcutFocusReason);
    }
}

void NodeList::locate(std::uint64_t id) {
    exitSearch();
    tree_->locate(id);
}
} // namespace nuclearboat::ui::containers
