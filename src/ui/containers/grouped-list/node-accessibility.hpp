// M07 · SYS-02　让辅助技术通过树的同一激活入口操作节点。验证见 B03-1。
#pragma once

#include <functional>

class QModelIndex;
class QTreeView;

namespace nuclearboat::ui::containers {
void installNodeListAccessibility(QTreeView* tree, std::function<void(const QModelIndex&)> trigger);
} // namespace nuclearboat::ui::containers
