// M04 · ui/pages/settings · SET-01 至 SET-04　按范围装配偏好入口，未确认时不臆测默认值。
// 验证　tests/ui/pages/settings/settings.unit-tests.cpp
#include "settings.hpp"
#include "desktop-text.hpp"

#include "desktop-references.hpp"
#include "grouped-list.hpp"
#include "reference-reader.hpp"
#include "single-choice-page.hpp"
#include <array>

#include <memory>
#include <utility>
#include <vector>

namespace nuclearboat::ui::pages {
namespace {
struct EmbeddedReference {
    ReferenceTopic topic;
    const char* label;
    containers::ItemSymbol icon;
    const char* markdown;
};
auto documents() {
    return std::array{
        EmbeddedReference{
            ReferenceTopic::Features, uiText("功能定义", "Features"), containers::ItemSymbol::File,
            usesEnglish() ? references::featureBaselineEnglish : references::featureBaseline},
        EmbeddedReference{ReferenceTopic::VisualGuide, uiText("视觉规范", "Visual guide"),
                          containers::ItemSymbol::Monitor,
                          usesEnglish() ? references::visualGuideEnglish : references::visualGuide},
        EmbeddedReference{ReferenceTopic::Analysis, uiText("原型分析", "Design notes"),
                          containers::ItemSymbol::Chart,
                          usesEnglish() ? references::referenceAnalysisEnglish
                                        : references::referenceAnalysis}};
}
} // namespace

PageContent SettingsPage::build(SettingsActions actions, std::optional<SettingsEntry> restore) {
    using containers::ItemSymbol;
    const auto& values = actions.values;
    auto switchRow = [](const QString& name, ItemSymbol icon, std::optional<bool> value,
                        const std::function<void(bool)>& change) {
        containers::ActionRow row{name, icon};
        if (!value)
            return row;
        // 视觉状态与读屏值共用已确认投影，点击只提交相反值。
        row.indicator =
            *value ? containers::RowIndicator::SwitchOn : containers::RowIndicator::SwitchOff;
        row.status = *value ? uiText("开启", "On") : uiText("关闭", "Off");
        if (change)
            row.activate = [change, next = !*value] { change(next); };
        return row;
    };
    // 组只负责排列。新增动作须有明确回调，不能按行号推测设置类型。
    std::vector<containers::ActionGroup> sections{
        {uiText("通用", "General"),
         {{uiText("语言", "Language"), ItemSymbol::Globe, actions.language, {}, values.language},
          {uiText("延迟测试方法", "Latency test method"),
           ItemSymbol::Flag,
           actions.latencyMethod,
           {},
           values.latencyMethod}}},
        {uiText("更新", "Updates"),
         {{uiText("配置", "Profiles"),
           ItemSymbol::Folder,
           actions.profileUpdate,
           {},
           values.profileUpdate},
          {uiText("订阅", "Subscriptions"),
           ItemSymbol::Link,
           actions.subscriptionUpdate,
           {},
           values.subscriptionUpdate},
          {uiText("GeoLite2 数据库", "GeoLite2 database"),
           ItemSymbol::Database,
           actions.regionDatabaseUpdate,
           {},
           values.regionDatabaseUpdate}}},
        {uiText("其他", "Other"),
         {switchRow(uiText("VPN 提醒", "VPN reminders"), ItemSymbol::Bell, values.vpnReminder,
                    actions.vpnReminder),
          switchRow(uiText("温和策略机制", "Graceful switching"), ItemSymbol::Route,
                    values.gentlePolicy, actions.gentlePolicy),
          switchRow(uiText("排除路由 0.0.0.0/31", "Exclude 0.0.0.0/31"), ItemSymbol::Compass,
                    values.excludeRoute, actions.excludeRoute),
          switchRow(uiText("浅色模式", "Light mode"), ItemSymbol::Sun, values.lightMode,
                    actions.lightMode),
          {uiText("关于 nuclearboat", "About nuclearboat"), ItemSymbol::Info, actions.about}}}};
    auto list = std::make_unique<containers::GroupedList>(std::move(sections));
    list->setAccessibleName(uiText("设置", "Settings"));
    list->setObjectName("settingsActions");
    // 入口的显示位置只在页面内解析，业务操作始终绑定具体回调。
    if (restore) {
        int row = 0;
        switch (*restore) {
        case SettingsEntry::Language:
            break;
        case SettingsEntry::LatencyMethod:
            row = 1;
            break;
        case SettingsEntry::ProfileUpdate:
            row = 2;
            break;
        case SettingsEntry::SubscriptionUpdate:
            row = 3;
            break;
        case SettingsEntry::RegionDatabaseUpdate:
            row = 4;
            break;
        case SettingsEntry::VpnReminder:
            row = 5;
            break;
        case SettingsEntry::GentlePolicy:
            row = 6;
            break;
        case SettingsEntry::ExcludeRoute:
            row = 7;
            break;
        case SettingsEntry::LightMode:
            row = 8;
            break;
        case SettingsEntry::About:
            row = list->model()->rowCount() - 1;
            break;
        }
        // 保存期间原行暂不可操作，仍须保留键盘位置，避免连按跳到别的入口。
        list->selectionModel()->setCurrentIndex(list->model()->index(row, 0),
                                                QItemSelectionModel::NoUpdate);
    }
    PageContent page{RootPage::Settings, uiText("设置", "Settings"), std::move(list)};
    page.focusBody = restore.has_value();
    return page;
}

QString SettingsPage::languageName(DisplayLanguage choice) {
    switch (choice) {
    case DisplayLanguage::System:
        return uiText("跟随系统", "System default");
    case DisplayLanguage::Chinese:
        return uiText("简体中文", "Simplified Chinese");
    case DisplayLanguage::English:
        return QStringLiteral("English");
    }
    return {};
}

PageContent SettingsPage::languages(DisplayLanguage current, std::function<void()> back,
                                    std::function<void(DisplayLanguage)> choose) {
    return singleChoicePage(
        RootPage::Settings, uiText("语言", "Language"), "languageActions", current,
        {DisplayLanguage::System, DisplayLanguage::Chinese, DisplayLanguage::English}, languageName,
        std::move(back), std::move(choose));
}

QString SettingsPage::methodName(LatencyMethod choice) {
    switch (choice) {
    case LatencyMethod::Tcp:
        return QStringLiteral("TCP");
    case LatencyMethod::Http:
        return QStringLiteral("HTTP");
    case LatencyMethod::Icmp:
        return QStringLiteral("ICMP");
    }
    return {};
}

PageContent SettingsPage::probeMethods(RootPage source, LatencyMethod current,
                                       std::function<void()> back,
                                       std::function<void(LatencyMethod)> choose) {
    return singleChoicePage(source, uiText("延迟测试方法", "Latency test method"),
                            "probeMethodActions", current,
                            {LatencyMethod::Tcp, LatencyMethod::Http, LatencyMethod::Icmp},
                            methodName, std::move(back), std::move(choose));
}

QString SettingsPage::frequencyName(UpdateInterval choice) {
    switch (choice) {
    case UpdateInterval::Manual:
        return uiText("手动", "Manual");
    case UpdateInterval::Hours6:
        return uiText("每 6 小时", "Every 6 hours");
    case UpdateInterval::Daily:
        return uiText("每天", "Daily");
    case UpdateInterval::Weekly:
        return uiText("每周", "Weekly");
    }
    return {};
}

PageContent SettingsPage::frequencies(SettingsEntry entry, UpdateInterval current,
                                      std::function<void()> back,
                                      std::function<void(UpdateInterval)> choose) {
    QString title;
    switch (entry) {
    case SettingsEntry::ProfileUpdate:
        title = uiText("配置更新", "Profile updates");
        break;
    case SettingsEntry::SubscriptionUpdate:
        title = uiText("订阅更新", "Subscription updates");
        break;
    case SettingsEntry::RegionDatabaseUpdate:
        title = uiText("GeoLite2 数据库更新", "GeoLite2 updates");
        break;
    default:
        return build();
    }
    return singleChoicePage(RootPage::Settings, title, "updateFrequencyActions", current,
                            {UpdateInterval::Manual, UpdateInterval::Hours6, UpdateInterval::Daily,
                             UpdateInterval::Weekly},
                            frequencyName, std::move(back), std::move(choose));
}

PageContent SettingsPage::about(std::function<void()> back,
                                std::function<void(ReferenceTopic)> open,
                                std::optional<ReferenceTopic> restore) {
    containers::ActionGroup group{};
    int row = 0;
    for (const auto& entry : documents()) {
        if (restore == entry.topic)
            row = static_cast<int>(group.rows.size());
        group.rows.push_back(
            {QString::fromUtf8(entry.label), entry.icon, [open, topic = entry.topic] {
                 if (open)
                     open(topic);
             }});
    }
    auto list = std::make_unique<containers::GroupedList>(
        std::vector<containers::ActionGroup>{std::move(group)});
    list->setAccessibleName(uiText("关于 nuclearboat", "About nuclearboat"));
    list->setObjectName("aboutDocuments");
    list->setCurrentIndex(list->model()->index(row, 0));
    PageContent page{RootPage::Settings,
                     uiText("关于 nuclearboat", "About nuclearboat"),
                     std::move(list),
                     {},
                     std::move(back)};
    page.focusBody = true;
    return page;
}

PageContent SettingsPage::reference(ReferenceTopic topic, std::function<void()> back) {
    for (const auto& item : documents()) {
        if (item.topic != topic)
            continue;
        auto label = QString::fromUtf8(item.label);
        auto reader =
            std::make_unique<containers::ReferenceReader>(label, QString::fromUtf8(item.markdown));
        PageContent page{RootPage::Settings, label, std::move(reader), {}, std::move(back)};
        page.focusBody = true;
        return page;
    }
    return build();
}
} // namespace nuclearboat::ui::pages
