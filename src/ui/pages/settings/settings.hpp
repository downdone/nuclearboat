// M04 · ui/pages/settings · SET-01 至 SET-04　按范围装配偏好入口，未确认时不臆测默认值。
// 验证　tests/ui/pages/settings/settings.unit-tests.cpp
#pragma once

#include "page-content.hpp"

#include <functional>
#include <optional>

namespace nuclearboat::ui::pages {
// 展示值可独立于修改能力到达。缺少确认时尾部留空，不显示推测的偏好。
struct SettingsValues {
    QString language{};
    QString latencyMethod{};
    QString profileUpdate{};
    QString subscriptionUpdate{};
    QString regionDatabaseUpdate{};
    std::optional<bool> vpnReminder{};
    std::optional<bool> gentlePolicy{};
    std::optional<bool> excludeRoute{};
    std::optional<bool> lightMode{};
};

struct SettingsActions {
    std::function<void()> language;
    std::function<void()> latencyMethod;
    std::function<void()> about;
    SettingsValues values{};
    std::function<void()> profileUpdate{};
    std::function<void()> subscriptionUpdate{};
    std::function<void()> regionDatabaseUpdate{};
    std::function<void(bool)> vpnReminder{};
    std::function<void(bool)> gentlePolicy{};
    std::function<void(bool)> excludeRoute{};
    std::function<void(bool)> lightMode{};
};

enum class SettingsEntry {
    Language,
    LatencyMethod,
    ProfileUpdate,
    SubscriptionUpdate,
    RegionDatabaseUpdate,
    VpnReminder,
    GentlePolicy,
    ExcludeRoute,
    LightMode,
    About
};
enum class DisplayLanguage { System, Chinese, English };
enum class LatencyMethod { Tcp, Http, Icmp };
enum class UpdateInterval { Manual, Hours6, Daily, Weekly };
enum class ReferenceTopic { Features, VisualGuide, Analysis };
class SettingsPage final {
public:
    [[nodiscard]] static PageContent build(SettingsActions actions = {},
                                           std::optional<SettingsEntry> restore = {});
    [[nodiscard]] static QString languageName(DisplayLanguage choice);
    [[nodiscard]] static PageContent languages(DisplayLanguage current, std::function<void()> back,
                                               std::function<void(DisplayLanguage)> choose);
    [[nodiscard]] static QString methodName(LatencyMethod choice);
    [[nodiscard]] static PageContent probeMethods(RootPage source, LatencyMethod current,
                                                  std::function<void()> back,
                                                  std::function<void(LatencyMethod)> choose);
    [[nodiscard]] static QString frequencyName(UpdateInterval choice);
    [[nodiscard]] static PageContent frequencies(SettingsEntry entry, UpdateInterval current,
                                                 std::function<void()> back,
                                                 std::function<void(UpdateInterval)> choose);
    [[nodiscard]] static PageContent about(std::function<void()> back,
                                           std::function<void(ReferenceTopic)> open,
                                           std::optional<ReferenceTopic> restore = {});
    [[nodiscard]] static PageContent reference(ReferenceTopic topic, std::function<void()> back);
};
} // namespace nuclearboat::ui::pages
