// M07 · ui/containers/grouped-list · SYS-02、HOME-03、HOME-05 至 HOME-08
// 批量通知结构变化，延迟只通知同一父项内的目标格。验证见 grouped-list.unit-tests.cpp。
#include "node-tree-model.hpp"
#include "desktop-text.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace nuclearboat::ui::containers {
namespace {
QString summary(const NodeGroupView& group) {
    if (group.subscription) {
        if (group.refreshStatus.isEmpty())
            return group.updatedAt;
        return group.updatedAt.isEmpty() ? group.refreshStatus
                                        : group.updatedAt + " · " + group.refreshStatus;
    }
    const int count = static_cast<int>(group.rows.size());
    if (usesEnglish() && group.total == 1)
        return count == 1 ? QStringLiteral("1 node") : QStringLiteral("0 of 1 node");
    return count == group.total
               ? QString(uiText("%1 个节点", "%1 nodes")).arg(count)
               : QString(uiText("%1 / %2 个节点", "%1 of %2 nodes")).arg(count).arg(group.total);
}
} // namespace

NodeTreeModel::NodeTreeModel(NodeListActions actions, QObject* parent)
    : QAbstractItemModel(parent), actions_(std::move(actions)) {
}

QModelIndex NodeTreeModel::index(int row, int column, const QModelIndex& parent) const {
    if (!hasIndex(row, column, parent)) {
        return {};
    }
    // 顶层索引的 internalId 为 0，子项只编码父行位置。业务身份始终从 Id 角色读取。
    return createIndex(row, column, static_cast<quintptr>(parent.row() + 1));
}

QModelIndex NodeTreeModel::parent(const QModelIndex& child) const {
    return child.internalId() ? index(static_cast<int>(child.internalId()) - 1, Name)
                              : QModelIndex{};
}

int NodeTreeModel::columnCount(const QModelIndex&) const {
    return ColumnCount;
}

int NodeTreeModel::rowCount(const QModelIndex& parent) const {
    if (!parent.isValid()) {
        return static_cast<int>(groups_.size());
    }
    if (parent.internalId() || parent.column() != Name) {
        return 0;
    }
    return static_cast<int>(groups_[parent.row()].rows.size());
}

QVariant NodeTreeModel::data(const QModelIndex& item, int role) const {
    if (!item.isValid()) {
        return {};
    }
    const int column = item.column();
    if (role == Editing)
        return editing_;
    if (editing_) {
        if (column != Name && role == Qt::AccessibleTextRole)
            return {};
        if (column == Name && (role == Qt::CheckStateRole || role == Qt::AccessibleTextRole ||
                               role == Qt::AccessibleDescriptionRole)) {
            const bool child = item.internalId() != 0;
            const auto& group = groups_[child ? item.internalId() - 1 : item.row()];
            const auto count = child ? int(markedNodes_.contains(group.rows[item.row()].id))
                                     : std::ranges::count_if(group.rows, [this](const auto& row) {
                                           return markedNodes_.contains(row.id);
                                       });
            const auto state = count == 0 ? Qt::Unchecked
                               : (child || count == static_cast<int>(group.rows.size()))
                                   ? Qt::Checked
                                   : Qt::PartiallyChecked;
            if (role == Qt::CheckStateRole)
                return state;
            if (role == Qt::AccessibleDescriptionRole)
                return child ? group.rows[item.row()].protocol : summary(group);
            return (child ? group.rows[item.row()].name : group.name) +
                   (state == Qt::Checked            ? uiText("，已勾选", ", checked")
                    : state == Qt::PartiallyChecked ? uiText("，部分勾选", ", partially checked")
                                                    : uiText("，未勾选", ", unchecked"));
        }
    }
    if (!item.internalId()) {
        const auto& group = groups_[item.row()];
        if (role == Id) {
            return QVariant::fromValue<qulonglong>(group.id);
        }
        if (role == Expanded) {
            return group.expanded;
        }
        if (column == Name) {
            if (role == Qt::DisplayRole || role == Qt::AccessibleTextRole) {
                return group.name;
            }
            if (role == Subtitle) {
                return summary(group);
            }
            if (role == Qt::AccessibleDescriptionRole) {
                const auto text = summary(group);
                return (text.isEmpty() ? QString{} : text + uiText("，", ", ")) +
                       (group.expanded ? uiText("已展开", "Expanded")
                                       : uiText("已折叠", "Collapsed"));
            }
        } else if (column == Latency && group.subscription) {
            if (role == RefreshPending)
                return group.refreshPending;
            if (role == RetryRefresh)
                return group.retryRefresh;
            if (role == Qt::AccessibleTextRole && group.refreshPending)
                return group.name + uiText("，", ", ") + group.refreshStatus;
            if ((role == Qt::AccessibleTextRole || role == Qt::ToolTipRole) &&
                flags(item).testFlag(Qt::ItemIsEnabled))
                return group.name + (group.retryRefresh
                                         ? uiText("，重试更新", ", retry refresh")
                                         : uiText("，更新订阅", ", refresh subscription"));
        } else if (column == Details && role == Qt::AccessibleTextRole &&
                   flags(item).testFlag(Qt::ItemIsEnabled)) {
            if (group.canReplaceSource || group.canDeleteSubscription)
                return group.name + uiText("，订阅详情", ", subscription details");
            return group.name + uiText("，重命名订阅", ", rename subscription");
        }
        return {};
    }

    const auto& node = groups_[item.internalId() - 1].rows[item.row()];
    if (role == Id) {
        return QVariant::fromValue<qulonglong>(node.id);
    }
    if (column == Name) {
        switch (role) {
        case Qt::DisplayRole:
            return node.name;
        case Qt::AccessibleTextRole:
            // Windows 的 Qt 树项不提供 SelectionItem 模式，选中事实不能仅靠视觉勾选。
            return node.selected ? node.name + uiText("，已选中", ", selected") : node.name;
        case Subtitle:
            return node.protocol;
        case Favorite:
            return node.favorite;
        case RegionCode:
            return node.regionCode;
        case Qt::CheckStateRole:
            return node.selected ? Qt::Checked : Qt::Unchecked;
        case Qt::AccessibleDescriptionRole:
            return node.protocol +
                   (node.selected ? uiText("，已选中", ", selected")
                                  : uiText("，选择节点", ", select node")) +
                   (node.favorite ? uiText("，已收藏", ", favorite") : "");
        }
    } else if (column == Latency) {
        if (role == Qt::DisplayRole || role == LatencyText) {
            return node.latency.isEmpty() ? QStringLiteral("—") : node.latency;
        }
        if (role == Qt::AccessibleTextRole) {
            return node.name + (canMeasure_ && actions_.testLatency
                                    ? uiText("，测速", ", test latency")
                                    : uiText("，测速不可用", ", latency test unavailable"));
        }
    } else if (role == Qt::AccessibleTextRole) {
        return node.name + uiText("，详情", ", details");
    }
    return {};
}

Qt::ItemFlags NodeTreeModel::flags(const QModelIndex& item) const {
    if (!item.isValid()) {
        return Qt::NoItemFlags;
    }
    if (editing_)
        return item.column() == Name && actions_.markNodes ? Qt::ItemIsEnabled : Qt::NoItemFlags;
    if (!item.internalId()) {
        const bool fold = localOnly_ ? bool(actions_.expand) : bool(actions_.expandGroup);
        const bool refresh = groups_[item.row()].subscription &&
                             !groups_[item.row()].refreshPending && canRefreshGroup_ &&
                             actions_.refreshGroup;
        const auto& group = groups_[item.row()];
        const bool details =
            group.subscription &&
            (canRenameSubscription_ || group.canReplaceSource || group.canDeleteSubscription) &&
            actions_.renameSubscription;
        return (item.column() == Name && fold) || (item.column() == Latency && refresh) ||
                       (item.column() == Details && details)
                   ? Qt::ItemIsEnabled
                   : Qt::NoItemFlags;
    }
    const bool enabled = (item.column() == Name && canSelect_ && actions_.select) ||
                         (item.column() == Latency && canMeasure_ && actions_.testLatency) ||
                         (item.column() == Details && actions_.details);
    return enabled ? Qt::ItemIsEnabled : Qt::NoItemFlags;
}

void NodeTreeModel::activate(const QModelIndex& item, bool foldGroup) {
    if (!flags(item).testFlag(Qt::ItemIsEnabled)) {
        return;
    }
    const auto id = item.data(Id).toULongLong();
    if (editing_) {
        if (foldGroup && !item.internalId()) {
            const auto open = !groups_[item.row()].expanded;
            if (localOnly_ && actions_.expand)
                actions_.expand(open);
            else if (!localOnly_ && actions_.expandGroup)
                actions_.expandGroup(id, open);
            return;
        }
        // 只批选当前筛选投影，折叠不改变已勾选集合。
        std::vector<std::uint64_t> ids;
        if (item.internalId())
            ids.push_back(id);
        else
            for (const auto& row : groups_[item.row()].rows)
                ids.push_back(row.id);
        if (!ids.empty())
            actions_.markNodes(std::move(ids),
                               item.data(Qt::CheckStateRole).toInt() != Qt::Checked);
        return;
    }
    if (!item.internalId()) {
        if (item.column() == Latency) {
            actions_.refreshGroup(id);
        } else if (item.column() == Details) {
            actions_.renameSubscription(id);
        } else if (localOnly_) {
            actions_.expand(!groups_[item.row()].expanded);
        } else {
            actions_.expandGroup(id, !groups_[item.row()].expanded);
        }
    } else if (item.column() == Name) {
        actions_.select(id);
    } else if (item.column() == Latency) {
        actions_.testLatency(id);
    } else {
        actions_.details(id);
    }
}

QModelIndex NodeTreeModel::findGroup(std::uint64_t id) const {
    for (int group = 0; group < rowCount(); ++group) {
        if (groups_[group].id == id) {
            return index(group, Name);
        }
    }
    return {};
}

QModelIndex NodeTreeModel::findNode(std::uint64_t id, int column) const {
    for (int group = 0; group < rowCount(); ++group) {
        const auto& nodes = groups_[group].rows;
        auto row = std::ranges::find(nodes, id, &NodeRow::id);
        if (row != nodes.end()) {
            return index(static_cast<int>(row - nodes.begin()), column, index(group, Name));
        }
    }
    return {};
}

void NodeTreeModel::present(NodeListView state) {
    const bool editChanged = state.editing != editing_ || markedNodes_ != state.markedNodes;
    editing_ = state.editing;
    markedNodes_ = std::move(state.markedNodes);
    const bool local = state.groups.empty();
    if (local) {
        // 兼容断开目录的单个本地组。这个展示 ID 不传给订阅操作。
        state.groups.push_back({1, uiText("本地节点", "Local nodes"), std::move(state.rows),
                                state.total, state.expanded});
    }
    const int count = static_cast<int>(state.groups.size());
    const bool selectionChanged = canSelect_ != state.canSelect;
    const bool measureChanged = canMeasure_ != state.canMeasure;
    const bool refreshChanged = canRefreshGroup_ != state.canRefreshGroup;
    const bool renameChanged = canRenameSubscription_ != state.canRenameSubscription;
    canSelect_ = state.canSelect;
    canMeasure_ = state.canMeasure;
    canRefreshGroup_ = state.canRefreshGroup;
    canRenameSubscription_ = state.canRenameSubscription;
    int keep = 0;
    while (local == localOnly_ && keep < count && keep < rowCount() &&
           groups_[keep].id == state.groups[keep].id) {
        updateGroup(keep, std::move(state.groups[keep]), selectionChanged);
        const auto group = index(keep, Name);
        if (measureChanged && rowCount(group)) {
            emit dataChanged(index(0, Latency, group), index(rowCount(group) - 1, Latency, group));
        }
        if (refreshChanged && groups_[keep].subscription) {
            emit dataChanged(index(keep, Latency), index(keep, Latency));
        }
        if (renameChanged && groups_[keep].subscription)
            emit dataChanged(index(keep, Details), index(keep, Details));
        ++keep;
    }
    // 父行位置参与子索引编码，组顺序改变时从首个变化的位置重建，避免旧索引指向邻组。
    if (keep < rowCount()) {
        beginRemoveRows({}, keep, rowCount() - 1);
        groups_.resize(keep);
        endRemoveRows();
    }
    localOnly_ = local;
    if (keep < count) {
        beginInsertRows({}, keep, count - 1);
        groups_.insert(groups_.end(), std::make_move_iterator(state.groups.begin() + keep),
                       std::make_move_iterator(state.groups.end()));
        endInsertRows();
    }
    if (editChanged) {
        for (int i = 0; i < count; ++i) {
            const auto group = index(i, Name);
            emit dataChanged(group, index(i, Details));
            if (rowCount(group))
                emit dataChanged(index(0, Name, group), index(rowCount(group) - 1, Details, group));
        }
    }
}

void NodeTreeModel::updateGroup(int row, NodeGroupView group, bool selectionChanged) {
    auto& old = groups_[row];
    const auto heading = index(row, Name);
    const bool headerChanged =
        old.name != group.name || old.total != group.total || old.expanded != group.expanded ||
        old.subscription != group.subscription || old.updatedAt != group.updatedAt ||
        old.canReplaceSource != group.canReplaceSource ||
        old.canDeleteSubscription != group.canDeleteSubscription ||
        old.refreshStatus != group.refreshStatus || old.refreshPending != group.refreshPending ||
        old.retryRefresh != group.retryRefresh || old.rows.size() != group.rows.size();
    auto& nodes = old.rows;
    const auto& next = group.rows;
    const int count = static_cast<int>(next.size());
    int first = 0;
    while (first < count && first < rowCount(heading) && nodes[first].id == next[first].id) {
        ++first;
    }
    int tail = 0;
    while (tail < count - first && tail < rowCount(heading) - first &&
           nodes[nodes.size() - tail - 1].id == next[next.size() - tail - 1].id) {
        ++tail;
    }
    if (first + tail < rowCount(heading)) {
        beginRemoveRows(heading, first, rowCount(heading) - tail - 1);
        nodes.erase(nodes.begin() + first, nodes.end() - tail);
        endRemoveRows();
    }
    if (first + tail < count) {
        beginInsertRows(heading, first, count - tail - 1);
        nodes.insert(nodes.begin() + first, next.begin() + first, next.end() - tail);
        endInsertRows();
    }
    // 连续回填按区间通知，避免全测时每行都触发一轮布局和辅助接口更新。
    int firstLatency = -1;
    const auto flushLatency = [&](int last) {
        if (firstLatency >= 0) {
            emit dataChanged(index(firstLatency, Latency, heading), index(last, Latency, heading),
                             {LatencyText});
            firstLatency = -1;
        }
    };
    for (int i = 0; i < count; ++i) {
        auto& node = nodes[i];
        if (node == next[i]) {
            flushLatency(i - 1);
            continue;
        }
        const bool renamed = node.name != next[i].name;
        const bool wholeRow = renamed || node.selected != next[i].selected;
        const bool nameChanged = wholeRow || node.favorite != next[i].favorite ||
                                 node.protocol != next[i].protocol ||
                                 node.regionCode != next[i].regionCode;
        const bool latencyChanged = node.latency != next[i].latency;
        node = next[i];
        if (nameChanged) {
            const auto cell = index(i, Name, heading);
            emit dataChanged(cell, wholeRow ? index(i, Details, heading) : cell);
        }
        if (latencyChanged && !wholeRow) {
            if (firstLatency < 0)
                firstLatency = i;
        } else
            flushLatency(i - 1);
    }
    flushLatency(count - 1);
    if (selectionChanged && count)
        emit dataChanged(index(0, Name, heading), index(count - 1, Name, heading));
    if (headerChanged) {
        group.rows = std::move(nodes);
        old = std::move(group);
        emit dataChanged(heading, index(row, Details));
    }
}
} // namespace nuclearboat::ui::containers
