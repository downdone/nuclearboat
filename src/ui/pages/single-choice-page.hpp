// M03、M04 · DATA-01、SET-01、SET-03　单选页只表达已确认选项，提交不改勾选。
// 验证　tests/ui/pages/data/data.unit-tests.cpp、tests/ui/pages/settings/settings.unit-tests.cpp
#pragma once

#include "desktop-text.hpp"
#include "grouped-list.hpp"
#include "page-content.hpp"

#include <QItemSelectionModel>

#include <functional>
#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

namespace nuclearboat::ui::pages {
template <typename Choice>
PageContent singleChoicePage(RootPage root, const QString& label, const QString& objectName,
                             Choice current, std::initializer_list<Choice> options,
                             QString (*name)(Choice), std::function<void()> back,
                             std::function<void(Choice)> choose) {
    containers::ActionGroup group{};
    int selected = 0;
    for (const auto choice : options) {
        containers::ActionRow item{name(choice), containers::ItemSymbol::None};
        item.indicator = containers::RowIndicator::Unselected;
        if (choice == current) {
            selected = static_cast<int>(group.rows.size());
            item.indicator = containers::RowIndicator::Selected;
            item.status = uiText("已选中", "Selected");
        }
        if (choose)
            item.activate = [choose, choice, current] {
                if (choice != current)
                    choose(choice);
            };
        group.rows.push_back(std::move(item));
    }
    auto list = std::make_unique<containers::GroupedList>(
        std::vector<containers::ActionGroup>{std::move(group)});
    list->setAccessibleName(label);
    list->setObjectName(objectName);
    list->selectionModel()->setCurrentIndex(list->model()->index(selected, 0),
                                            QItemSelectionModel::NoUpdate);
    PageContent page{root, label, std::move(list), {}, std::move(back)};
    page.focusBody = true;
    return page;
}
} // namespace nuclearboat::ui::pages
