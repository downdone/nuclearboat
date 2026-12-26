// M01–M04 · SYS-01　四页交付正文所有权，呈现层不接触容器类型。
// 验证　tests/ui/pages/pages.integration-tests.cpp
#pragma once

#include <QString>
#include <QWidget>

#include <functional>
#include <memory>

namespace nuclearboat::ui::pages {
enum class RootPage { Home, Config, Data, Settings };

struct PageContent {
    RootPage root;
    QString title;
    std::unique_ptr<QWidget> body;
    std::function<void()> add{};
    std::function<void()> back{};
    std::function<void()> save{};
    std::function<void()> search{};
    std::function<void()> escape{};
    bool hasNodeList = false;
    bool showSave = false;
    bool focusBody = false;
};
} // namespace nuclearboat::ui::pages
