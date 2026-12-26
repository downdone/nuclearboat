// M28 · sdk/application/desktop-preferences · 仅按已确认的偏好版本校验回读，不隐式改变运行计划。
// 验证　tests/sdk/application/desktop-preferences/desktop-preferences.unit-tests.cpp
#pragma once

#include "ports/preference-store.hpp"

namespace nuclearboat::sdk::application {

// 仅生成待写入值。保存和回读由调用方分步执行，未取得匹配回执不能更新最后确认值。
[[nodiscard]] std::optional<PreferenceSnapshot>
preparePreferences(const PreferenceSnapshot& current, std::uint64_t expectedRevision,
                   PreferenceValues proposed) noexcept;

[[nodiscard]] bool confirmPreferences(PreferenceSnapshot& current,
                                      const PreferenceSnapshot& pending,
                                      const PreferenceSnapshot& readback) noexcept;

} // namespace nuclearboat::sdk::application
