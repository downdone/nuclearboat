// M02 · ui/pages/config · CONF-01、CONF-02　分离导入、详情与启用意图，不读文件。
// 验证　tests/ui/pages/config/config.unit-tests.cpp
#include "config.hpp"
#include "desktop-text.hpp"
#include "desktop-theme.hpp"

#include "grouped-list.hpp"

#include <QApplication>
#include <QDateTime>
#include <QMenu>
#include <QPointer>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace nuclearboat::ui::pages {
namespace {
// 只在具备导入能力时展开加号。弹出菜单属于当前正文，不能越过切页派发。
std::function<void()> addAction(QWidget* body, ConfigActions actions) {
    if (!actions.importProfileFile && !actions.importProfileUrl)
        return std::move(actions.addProfile);
    return
        [owner = QPointer<QWidget>(body), create = std::move(actions.addProfile),
         file = std::move(actions.importProfileFile), url = std::move(actions.importProfileUrl)] {
            if (!owner || !owner->isVisible() || !owner->isEnabled() ||
                QApplication::activePopupWidget() || QApplication::activeModalWidget())
                return;
            auto* menu = new QMenu(owner);
            menu->setObjectName("profileAddMenu");
            menu->setAccessibleName(uiText("添加配置", "Add profile"));
            menu->setStyleSheet(
                QStringLiteral("QMenu{background:%1;color:%2;border:1px solid %3;}"
                               "QMenu::item{padding:6px 24px;}QMenu::item:selected{background:%4;}"
                               "QMenu::item:disabled{color:%5;}")
                    .arg(theme::surface(), theme::text(), theme::border(), theme::selection(),
                         theme::disabled()));
            auto* fresh = menu->addAction(uiText("新建配置", "New profile"));
            fresh->setObjectName("newProfile");
            fresh->setEnabled(bool(create));
            auto* local = file ? menu->addAction(uiText("从本地文件导入", "Import from local file"))
                               : nullptr;
            if (local)
                local->setObjectName("importProfileFile");
            if (url)
                menu->addAction(uiText("从网址导入", "Import from URL"))
                    ->setObjectName("importProfileUrl");
            QObject::connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
            QObject::connect(
                menu, &QMenu::triggered, menu,
                [=](QAction* item) {
                    auto action = item == fresh ? create : item == local ? file : url;
                    menu->hide();
                    if (action && owner && owner->isVisible() && owner->isEnabled() &&
                        !QApplication::activeModalWidget())
                        action();
                },
                Qt::SingleShotConnection);
            menu->popup(owner->mapToGlobal(QPoint(owner->width() - menu->sizeHint().width(), -14)));
        };
}
} // namespace

PageContent ConfigPage::build(ConfigActions actions, const std::vector<ConfigProfile>& profiles) {
    using containers::ItemSymbol;
    using containers::RowIndicator;
    const auto active = std::ranges::find(profiles, true, &ConfigProfile::active);
    if (active == profiles.end() || !active->id ||
        std::ranges::count(profiles, true, &ConfigProfile::active) != 1 ||
        std::ranges::count(profiles, active->id, &ConfigProfile::id) != 1)
        actions.testRules = {};
    // 恢复只适用于明确且尚未启用的默认文件。其余文件仍可从详情查看。
    const auto target = std::ranges::find(profiles, true, &ConfigProfile::isDefault);
    if (target == profiles.end() || !target->id || target->active ||
        std::ranges::count(profiles, true, &ConfigProfile::isDefault) != 1 ||
        std::ranges::count(profiles, target->id, &ConfigProfile::id) != 1)
        actions.restoreDefault = {};
    std::vector<containers::ActionGroup> groups{
        {{},
         {{uiText("恢复默认配置", "Restore default profile"), ItemSymbol::History,
           actions.restoreDefault},
          {uiText("导入…", "Import…"), ItemSymbol::Cloud,
           actions.importProfileUrl ? actions.importProfileUrl : actions.import},
          {uiText("测试规则", "Test rules"), ItemSymbol::Flask, actions.testRules}}}};
    if (!profiles.empty()) {
        containers::ActionGroup local{uiText("本地配置", "Local profiles"), {}};
        for (const auto& profile : profiles) {
            QString detail = QString(uiText("%1 字节", "%1 bytes")).arg(profile.sizeBytes);
            if (profile.updatedAtUtc) {
                const auto localTime = QDateTime::fromSecsSinceEpoch(profile.updatedAtUtc);
                detail += QString(uiText(" · 更新于 %1", " · Updated %1"))
                              .arg(localTime.toString("yyyy-MM-dd HH:mm"));
            }
            auto status = detail;
            if (profile.isDefault)
                status += uiText(" · 默认", " · Default");
            if (profile.active)
                status += uiText(" · 已启用", " · Active");
            local.rows.push_back(
                {profile.name,
                 ItemSymbol::None,
                 {},
                 detail,
                 {},
                 profile.active ? RowIndicator::Selected : RowIndicator::Unselected,
                 status,
                 profile.id,
                 profile.isDefault});
            auto& row = local.rows.back();
            if (!profile.active && profile.id && actions.activate)
                row.activate = [activate = actions.activate, id = profile.id] { activate(id); };
            if (profile.id && actions.showDetails) {
                row.detailsName = profile.name + uiText("，配置详情", ", profile details");
                if (actions.detailsEnabled)
                    row.showDetails = [show = actions.showDetails, id = profile.id] { show(id); };
            }
        }
        groups.push_back(std::move(local));
    }
    auto list = std::make_unique<containers::GroupedList>(std::move(groups));
    list->setObjectName("profileList");
    list->setAccessibleName(uiText("配置", "Profiles"));
    auto add = addAction(list.get(), std::move(actions));
    return {RootPage::Config, uiText("配置", "Profiles"), std::move(list), std::move(add)};
}
} // namespace nuclearboat::ui::pages
