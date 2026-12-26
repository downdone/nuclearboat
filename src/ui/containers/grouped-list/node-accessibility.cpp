// M07 · SYS-02　为自绘树格提供读屏名称、状态和操作，不创建逐行控件。
// 只读当前展示投影，所有激活复用 Tree 的意图分派。验证见 B03-1。
#include "node-accessibility.hpp"

#include "input-controls.hpp"
#include "list-row.hpp"
#include "node-tree-model.hpp"

#include <QAccessibleWidget>
#include <QPersistentModelIndex>
#include <QTreeView>

#include <map>
#include <tuple>
#include <utility>

namespace nuclearboat::ui::containers {
namespace {
using Trigger = std::function<void(const QModelIndex&)>;
enum class CellKind { Header, Group, Node };

// QTreeView 的焦点事件使用展开后的一维序号，隐藏表头仍占第一排。
// 只遍历分组，根据行数跳过整组，不按节点数量预建可访问对象。
int rowsBefore(const QTreeView* tree, int group) {
    const auto* model = tree->model();
    int count = group;
    for (int i = 0; i < group; ++i) {
        const auto parent = model->index(i, 0);
        if (tree->isExpanded(parent)) {
            count += model->rowCount(parent);
        }
    }
    return count;
}

QModelIndex visibleIndex(const QTreeView* tree, int row, int column) {
    const auto* model = tree->model();
    for (int i = 0; i < model->rowCount(); ++i) {
        if (row == 0) {
            return model->index(i, column);
        }
        const auto parent = model->index(i, 0);
        const int count = tree->isExpanded(parent) ? model->rowCount(parent) : 0;
        --row;
        if (row < count) {
            return model->index(row, column, parent);
        }
        row -= count;
    }
    return {};
}

class NodeCell final : public QAccessibleInterface,
                       public QAccessibleActionInterface,
                       public QAccessibleTableCellInterface {
public:
    NodeCell(QTreeView* tree, const Trigger& trigger, int column, const QModelIndex& index)
        : tree_(tree), trigger_(trigger), column_(column), header_(!index.isValid()),
          id_(index.data(NodeTreeModel::Id)), index_(index) {}

    void bind(const QModelIndex& index) { index_ = index; }
    bool isValid() const override {
        // 排序可能仅更新同一位置的数据。凭旧索引激活前必须再次比对身份。
        return header_ || (index_.isValid() && index_.data(NodeTreeModel::Id) == id_ &&
                           (!index_.parent().isValid() || tree_->isExpanded(index_.parent())));
    }

    QObject* object() const override { return nullptr; }
    QAccessibleInterface* parent() const override {
        return QAccessible::queryAccessibleInterface(tree_);
    }
    QAccessibleInterface* childAt(int, int) const override { return nullptr; }
    QAccessibleInterface* child(int) const override { return nullptr; }
    int childCount() const override { return 0; }
    int indexOfChild(const QAccessibleInterface*) const override { return -1; }
    void setText(QAccessible::Text, const QString&) override {}

    QString text(QAccessible::Text type) const override {
        if (header_ || !isValid()) {
            return {};
        }
        if (type == QAccessible::Name) {
            return index_.data(Qt::AccessibleTextRole).toString();
        }
        if (type == QAccessible::Description) {
            return index_.data(Qt::AccessibleDescriptionRole).toString();
        }
        if (type == QAccessible::Value && column_ == NodeTreeModel::Latency &&
            index_.parent().isValid()) {
            return index_.data(NodeTreeModel::LatencyText).toString();
        }
        return {};
    }

    QRect rect() const override {
        if (header_ || !isValid()) {
            return {};
        }
        auto cell = tree_->visualRect(index_);
        if (cell.isEmpty()) {
            return {};
        }
        // 分组间留白包含在 Qt 的行高里，但不可被点击。
        cell.setTop(cell.bottom() + 1 - components::ListRowLayout::height);
        cell.moveTopLeft(tree_->viewport()->mapToGlobal(cell.topLeft()));
        return cell;
    }

    QAccessible::Role role() const override {
        if (header_) {
            return QAccessible::ColumnHeader;
        }
        return column_ == NodeTreeModel::Name ? QAccessible::TreeItem : QAccessible::Button;
    }

    QAccessible::State state() const override {
        QAccessible::State result;
        result.invalid = !isValid();
        result.invisible =
            header_ || result.invalid || !tree_->isVisible() || text(QAccessible::Name).isEmpty();
        result.disabled = result.invisible || !components::InputControls::acceptsInput(tree_) ||
                          !index_.flags().testFlag(Qt::ItemIsEnabled);
        if (!result.invisible) {
            result.focusable = !result.disabled;
            result.focused = tree_->hasFocus() && tree_->currentIndex() == index_;
            result.offscreen = !tree_->viewport()->rect().intersects(tree_->visualRect(index_));
            result.checkable =
                column_ == NodeTreeModel::Name && index_.data(NodeTreeModel::Editing).toBool();
            result.checked =
                result.checkable && index_.data(Qt::CheckStateRole).toInt() == Qt::Checked;
            result.checkStateMixed =
                result.checkable && index_.data(Qt::CheckStateRole).toInt() == Qt::PartiallyChecked;
            result.expandable = isGroupName() && !result.checkable;
            result.expanded = result.expandable && tree_->isExpanded(index_);
            result.collapsed = result.expandable && !result.expanded;
            result.selectable =
                column_ == NodeTreeModel::Name && !result.expandable && !result.disabled;
            result.selected = isSelected();
        }
        return result;
    }

    void* interface_cast(QAccessible::InterfaceType type) override {
        if (!header_ && type == QAccessible::ActionInterface) {
            return static_cast<QAccessibleActionInterface*>(this);
        }
        if (!header_ && type == QAccessible::TableCellInterface) {
            return static_cast<QAccessibleTableCellInterface*>(this);
        }
        return nullptr;
    }

    QStringList actionNames() const override {
        if (state().disabled) {
            return {};
        }
        return {isGroupName() ? toggleAction() : pressAction(), setFocusAction()};
    }
    void doAction(const QString& action) override {
        // Qt Windows 的 ExpandCollapse 会派发 Show Menu。仅分组名称接受这一平台别名，
        // 可读操作仍只有展开/折叠与移焦，且每次都重新检查激活资格。
        const auto& requested =
            isGroupName() && action == showMenuAction() ? toggleAction() : action;
        if (!actionNames().contains(requested)) {
            return;
        }
        if (action == setFocusAction()) {
            tree_->setCurrentIndex(index_);
            tree_->setFocus(Qt::OtherFocusReason);
            return;
        }
        trigger_(index_);
    }
    QStringList keyBindingsForAction(const QString& action) const override {
        if (action != setFocusAction() && actionNames().contains(action)) {
            return {"Enter", "Space"};
        }
        return {};
    }

    bool isSelected() const override {
        return column_ == NodeTreeModel::Name && isValid() && index_.parent().isValid() &&
               index_.data(Qt::CheckStateRole).toInt() == Qt::Checked;
    }
    int columnIndex() const override { return column_; }
    int rowIndex() const override {
        if (header_ || !isValid()) {
            return -1;
        }
        const auto group = index_.parent();
        return group.isValid() ? rowsBefore(tree_, group.row()) + 1 + index_.row()
                               : rowsBefore(tree_, index_.row());
    }
    int columnExtent() const override { return 1; }
    int rowExtent() const override { return 1; }
    QList<QAccessibleInterface*> columnHeaderCells() const override { return {}; }
    QList<QAccessibleInterface*> rowHeaderCells() const override { return {}; }
    QAccessibleInterface* table() const override { return parent(); }

private:
    bool isGroupName() const {
        return column_ == NodeTreeModel::Name && !index_.parent().isValid() &&
               !index_.data(NodeTreeModel::Editing).toBool();
    }
    QTreeView* tree_;
    const Trigger& trigger_;
    int column_;
    bool header_;
    QVariant id_;
    QPersistentModelIndex index_;
};

class NodeTreeAccessibility final : public QAccessibleWidget, public QAccessibleTableInterface {
public:
    NodeTreeAccessibility(QTreeView* tree, Trigger trigger)
        : QAccessibleWidget(tree, QAccessible::Tree), tree_(tree), trigger_(std::move(trigger)) {}

    ~NodeTreeAccessibility() override {
        for (const auto& [key, id] : cells_) {
            QAccessible::deleteAccessibleInterface(id);
        }
    }

    void* interface_cast(QAccessible::InterfaceType type) override {
        if (type == QAccessible::TableInterface) {
            return static_cast<QAccessibleTableInterface*>(this);
        }
        return QAccessibleWidget::interface_cast(type);
    }

    int childCount() const override { return (rowCount() + 1) * columnCount(); }
    QAccessibleInterface* child(int position) const override {
        const int columns = columnCount();
        if (position < 0 || !columns) {
            return nullptr;
        }
        if (position < columns) {
            return cell({}, position);
        }
        return cellAt(position / columns - 1, position % columns);
    }
    int indexOfChild(const QAccessibleInterface* child) const override {
        auto* item = dynamic_cast<const NodeCell*>(child);
        if (!item || item->parent() != this || !item->isValid()) {
            return -1;
        }
        return (item->rowIndex() + 1) * columnCount() + item->columnIndex();
    }
    QAccessibleInterface* childAt(int x, int y) const override {
        const auto index = tree_->indexAt(tree_->viewport()->mapFromGlobal(QPoint(x, y)));
        if (!index.isValid()) {
            return nullptr;
        }
        auto* item = cell(index, index.column());
        return item->rect().contains(x, y) && !item->state().invisible ? item : nullptr;
    }
    QAccessibleInterface* focusChild() const override {
        const auto index = tree_->currentIndex();
        return tree_->hasFocus() && index.isValid() ? cell(index, index.column()) : nullptr;
    }

    int columnCount() const override { return tree_->model() ? tree_->model()->columnCount() : 0; }
    int rowCount() const override {
        return tree_->model() ? rowsBefore(tree_, tree_->model()->rowCount()) : 0;
    }
    QAccessibleInterface* cellAt(int row, int column) const override {
        if (row < 0 || column < 0 || column >= columnCount()) {
            return nullptr;
        }
        const auto index = visibleIndex(tree_, row, column);
        return index.isValid() ? cell(index, column) : nullptr;
    }

    // 勾选来自 M11 回填，不允许绕过激活入口直接写入 Qt 的选择模型。
    QList<int> selectedRows() const override {
        QList<int> rows;
        const auto* model = tree_->model();
        int offset = 0;
        for (int i = 0; model && i < model->rowCount(); ++i) {
            const auto group = model->index(i, NodeTreeModel::Name);
            ++offset;
            if (!tree_->isExpanded(group)) {
                continue;
            }
            for (int j = 0; j < model->rowCount(group); ++j) {
                const auto name = model->index(j, NodeTreeModel::Name, group);
                if (name.data(Qt::CheckStateRole).toInt() == Qt::Checked) {
                    rows.append(offset + j);
                }
            }
            offset += model->rowCount(group);
        }
        return rows;
    }
    bool isRowSelected(int row) const override {
        return row >= 0 && tree_->model() &&
               visibleIndex(tree_, row, 0).data(Qt::CheckStateRole).toInt() == Qt::Checked;
    }
    int selectedRowCount() const override { return static_cast<int>(selectedRows().size()); }
    int selectedCellCount() const override { return selectedRowCount(); }
    QList<QAccessibleInterface*> selectedCells() const override {
        QList<QAccessibleInterface*> cells;
        for (int row : selectedRows()) {
            cells.append(cellAt(row, 0));
        }
        return cells;
    }
    QAccessibleInterface* caption() const override { return nullptr; }
    QAccessibleInterface* summary() const override { return nullptr; }
    QString columnDescription(int) const override { return {}; }
    QString rowDescription(int) const override { return {}; }
    int selectedColumnCount() const override { return 0; }
    QList<int> selectedColumns() const override { return {}; }
    bool isColumnSelected(int) const override { return false; }
    bool selectRow(int) override { return false; }
    bool selectColumn(int) override { return false; }
    bool unselectRow(int) override { return false; }
    bool unselectColumn(int) override { return false; }
    void modelChange(QAccessibleTableModelChangeEvent* event) override {
        if (event->modelChangeType() == QAccessibleTableModelChangeEvent::RowsRemoved ||
            event->modelChangeType() == QAccessibleTableModelChangeEvent::ModelReset) {
            std::erase_if(cells_, [](const auto& entry) {
                auto* item = QAccessible::accessibleInterface(entry.second);
                if (item && item->isValid()) {
                    return false;
                }
                QAccessible::deleteAccessibleInterface(entry.second);
                return true;
            });
        }
    }

private:
    NodeCell* cell(const QModelIndex& index, int column) const {
        const auto kind = !index.isValid()           ? CellKind::Header
                          : index.parent().isValid() ? CellKind::Node
                                                     : CellKind::Group;
        const auto key = std::make_tuple(kind, index.data(NodeTreeModel::Id).toULongLong(), column);
        auto& id = cells_[key];
        if (auto* item = dynamic_cast<NodeCell*>(QAccessible::accessibleInterface(id))) {
            item->bind(index);
            return item;
        }
        auto* item = new NodeCell(tree_, trigger_, column, index);
        id = QAccessible::registerAccessibleInterface(item);
        return item;
    }

    QTreeView* tree_;
    Trigger trigger_;
    mutable std::map<std::tuple<CellKind, qulonglong, int>, QAccessible::Id> cells_;
};
} // namespace

void installNodeListAccessibility(QTreeView* tree, Trigger trigger) {
    QAccessible::registerAccessibleInterface(new NodeTreeAccessibility(tree, std::move(trigger)));
}
} // namespace nuclearboat::ui::containers
