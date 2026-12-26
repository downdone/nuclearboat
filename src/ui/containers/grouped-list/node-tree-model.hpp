// M07 · ui/containers/grouped-list · SYS-02、HOME-03、HOME-05 至 HOME-08
// GUI 线程只保存可见投影，不以行号代替回调 ID。验证见 grouped-list.unit-tests.cpp。
#pragma once

#include "node-list.hpp"

#include <QAbstractItemModel>

namespace nuclearboat::ui::containers {
class NodeTreeModel final : public QAbstractItemModel {
public:
    enum Column { Name, Latency, Details, ColumnCount };
    enum Role {
        Id = Qt::UserRole,
        Subtitle,
        Favorite,
        Expanded,
        LatencyText,
        RegionCode,
        Editing,
        RefreshPending,
        RetryRefresh
    };

    NodeTreeModel(NodeListActions actions, QObject* parent);
    QModelIndex index(int row, int column, const QModelIndex& parent = {}) const override;
    QModelIndex parent(const QModelIndex& child) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

    void present(NodeListView state);
    void activate(const QModelIndex& index, bool foldGroup = false);
    [[nodiscard]] QModelIndex findGroup(std::uint64_t id) const;
    [[nodiscard]] QModelIndex findNode(std::uint64_t id, int column) const;

private:
    void updateGroup(int row, NodeGroupView group, bool selectionChanged);
    NodeListActions actions_;
    std::vector<NodeGroupView> groups_;
    bool editing_{};
    std::set<std::uint64_t> markedNodes_;
    bool localOnly_ = false;
    bool canSelect_ = false;
    bool canMeasure_ = false;
    bool canRefreshGroup_ = false;
    bool canRenameSubscription_ = false;
};
} // namespace nuclearboat::ui::containers
