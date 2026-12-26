// 桌面节点实窗共用定位与只读偏好。只从当前窗口找可见按钮，重建后不缓存 Qt 指针。
// 验证 desktop_smoke_tests、desktop_tcp_fast_open_tests。
#pragma once
#include "ports/preference-store.hpp"
#include <QToolButton>
#include <QTreeView>
#include <memory>

namespace nuclearboat::tests::nodeEditor {
inline QToolButton* action(QWidget* window, const QString& text) {
    for (auto* button : window->findChildren<QToolButton*>()) {
        if (button->isVisible() && button->accessibleName() == text)
            return button;
    }
    return nullptr;
}

inline QModelIndex node(QWidget* window, int row, int column = 0) {
    auto* tree = window->findChild<QTreeView*>("nodeList");
    if (!tree || !tree->isVisible())
        return {};
    auto* model = tree->model();
    return model->index(row, column, model->index(0, 0));
}

inline auto endpointPreferences(bool english, sdk::application::ProbeMethod method) {
    using namespace sdk::application;
    struct Preferences final : PreferenceStore {
        PreferenceSnapshot initial{1};
        std::optional<PreferenceSnapshot> readPreferences() override { return initial; }
        std::optional<PreferenceSnapshot> savePreferences(std::uint64_t,
                                                          const PreferenceSnapshot&) override {
            return {};
        }
    };
    auto preferences = std::make_unique<Preferences>();
    preferences->initial.values.language =
        english ? Language::English : Language::SimplifiedChinese;
    preferences->initial.values.probeMethod = method;
    return preferences;
}

} // namespace nuclearboat::tests::nodeEditor
