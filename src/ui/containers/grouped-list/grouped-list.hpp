// M07 · ui/containers/grouped-list ·
// SYS-02　静态分组入口使用单一视口，回调绑定展示项，不按位置派发。
// 验证　tests/ui/containers/grouped-list/grouped-list.unit-tests.cpp
#pragma once

#include <QString>
#include <QTreeView>

#include <functional>
#include <vector>

namespace nuclearboat::ui::containers {
enum class ItemSymbol {
    Link,
    Server,
    Scan,
    Download,
    History,
    Cloud,
    Flask,
    File,
    Layers,
    Flag,
    Copy,
    Upload,
    Trash,
    Chart,
    Monitor,
    Globe,
    Folder,
    Bell,
    Route,
    Compass,
    Info,
    Database,
    Sun,
    None
};

enum class RowIndicator { Default, Selected, SwitchOn, SwitchOff, Unselected };

struct ActionRow {
    QString name;
    ItemSymbol symbol;
    std::function<void()> activate{};
    QString detail{};
    QString value{};
    RowIndicator indicator{};
    QString status{};
    // 只读对象也可用方向键浏览。默认标记与当前勾选分别来自投影。
    quint64 objectId{};
    bool defaultMark{};
    QString detailsName{};
    std::function<void()> showDetails{};
};

struct ActionGroup {
    QString heading;
    std::vector<ActionRow> rows;
};

// 固定入口与只读列表共用视口。没有操作的行不可激活，不构造业务数据。
class GroupedList final : public QTreeView {
public:
    static constexpr int HeadingRole = Qt::UserRole + 1;
    static constexpr int ObjectIdRole = HeadingRole + 1;
    static constexpr int DefaultMarkRole = ObjectIdRole + 1;
    static constexpr int IndicatorRole = DefaultMarkRole + 1;
    explicit GroupedList(std::vector<ActionGroup> groups, QWidget* parent = nullptr);

private:
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void triggerAction(const QModelIndex& index);
};
} // namespace nuclearboat::ui::containers
