// M07 · ui/containers/grouped-list · SYS-02、HOME-03、HOME-06
// 只显示收到的排序和筛选投影，焦点与逻辑选中分离。验证见 grouped-list.unit-tests.cpp。
#pragma once

#include <QString>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <set>
#include <vector>

class QAction;
class QLineEdit;
class QToolButton;

namespace nuclearboat::ui::containers {
struct NodePosition {
    std::uint64_t groupId{}, nodeId{};
    int column{}, offset{};
};

struct NodeRow {
    std::uint64_t id;
    QString name;
    QString protocol;
    bool favorite;
    bool selected;
    QString latency{};
    QString regionCode{};
    bool operator==(const NodeRow&) const = default;
};

struct NodeGroupView {
    std::uint64_t id;
    QString name;
    std::vector<NodeRow> rows;
    int total = 0;
    bool expanded = true;
    bool subscription = false;
    QString updatedAt{};
    QString refreshStatus{};
    bool refreshPending{}, retryRefresh{};
    bool canReplaceSource{};
    bool canDeleteSubscription{};
};

enum class NodeOrder { Source, Name, Latency };

struct NodeListView {
    std::vector<NodeRow> rows;
    int total = 0;
    QString query;
    bool expanded = true;
    bool favoritesOnly = false;
    NodeOrder order{NodeOrder::Source};
    bool canSelect = false;
    bool canLocate = false;
    std::vector<NodeGroupView> groups{};
    bool showToolbar = true;
    bool canMeasure = true;
    bool measurementPending{};
    bool canRefreshGroup = true;
    bool canRefreshAll = true;
    bool editing{};
    bool canEditList{};
    std::set<std::uint64_t> markedNodes{};
    bool canRenameSubscription{};
    QString batchAction{};
};

struct NodeListActions {
    std::function<void(std::uint64_t)> select;
    std::function<void(std::uint64_t)> details;
    std::function<void(QString)> search;
    std::function<void(NodeOrder)> sort;
    std::function<void(bool)> filterFavorites;
    std::function<void(bool)> expand;
    std::function<void()> locate;
    std::function<void(std::uint64_t)> testLatency{};
    std::function<void(std::uint64_t)> refreshGroup{};
    std::function<void()> refreshAll{};
    std::function<void(std::uint64_t, bool)> expandGroup{};
    std::function<void(bool)> editList{};
    std::function<void(std::vector<std::uint64_t>, bool)> markNodes{};
    std::function<void(std::uint64_t)> renameSubscription{};
};

class NodeList final : public QWidget {
public:
    explicit NodeList(NodeListActions actions, QWidget* parent = nullptr);
    void present(NodeListView state);
    // 离页前读取，重挂并 present 后按稳定 ID 恢复，不触发任何行内操作。
    [[nodiscard]] NodePosition position() const;
    void restorePosition(NodePosition position);
    void focusSearch();
    void exitSearch();
    void locate(std::uint64_t id);

private:
    class Tree;
    Tree* tree_;
    QWidget* toolbar_;
    QToolButton* refreshAll_;
    bool refreshBound_ = false;
    QLineEdit* query_;
    QToolButton* sort_;
    QToolButton* search_;
    QToolButton* more_;
    QToolButton* finish_;
    QAction* edit_;
    bool editing_{};
    QAction* locate_;
    QAction* favorites_;
    QAction* expand_;
    QAction* originalOrder_;
    QAction* byName_;
    QAction* byLatency_;
};
} // namespace nuclearboat::ui::containers
