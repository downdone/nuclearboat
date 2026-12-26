// M02 · ui/pages/config · CONF-01、CONF-02　分离导入、详情与启用意图，不读文件。
// 验证　tests/ui/pages/config/config.unit-tests.cpp
#pragma once

#include "page-content.hpp"

#include <functional>
#include <vector>

namespace nuclearboat::ui::pages {
struct ConfigProfile {
    quint64 id;
    QString name;
    quint64 updatedAtUtc;
    quint64 sizeBytes;
    bool isDefault;
    bool active;
};

struct ConfigActions {
    std::function<void()> restoreDefault;
    std::function<void()> import;
    std::function<void()> testRules;
    std::function<void()> addProfile{};
    std::function<void()> importProfileFile{};
    std::function<void()> importProfileUrl{};
    std::function<void(quint64)> showDetails{};
    std::function<void(quint64)> activate{};
    bool detailsEnabled{true};
};

class ConfigPage final {
public:
    [[nodiscard]] static PageContent build(ConfigActions actions = {},
                                           const std::vector<ConfigProfile>& profiles = {});
};
} // namespace nuclearboat::ui::pages
