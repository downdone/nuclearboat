// M28 · sdk/application/desktop-preferences · 仅按已确认的偏好版本校验回读，不隐式改变运行计划。
// 验证　tests/sdk/application/desktop-preferences/desktop-preferences.unit-tests.cpp
#include "desktop-preferences.hpp"

#include <limits>

namespace nuclearboat::sdk::application {

std::optional<PreferenceSnapshot> preparePreferences(const PreferenceSnapshot& current,
                                                     std::uint64_t expectedRevision,
                                                     PreferenceValues proposed) noexcept {
    const auto validFrequency = [](UpdateFrequency value) {
        return value >= UpdateFrequency::Manual && value <= UpdateFrequency::Weekly;
    };
    if (expectedRevision == 0 || current.preferenceRevision != expectedRevision ||
        !validFrequency(proposed.profileUpdate) || !validFrequency(proposed.subscriptionUpdate) ||
        !validFrequency(proposed.regionDatabaseUpdate) ||
        expectedRevision == std::numeric_limits<std::uint64_t>::max() ||
        (proposed.language != Language::Default &&
         proposed.language != Language::SimplifiedChinese &&
         proposed.language != Language::English) ||
        (proposed.probeMethod != ProbeMethod::Tcp && proposed.probeMethod != ProbeMethod::Http &&
         proposed.probeMethod != ProbeMethod::Icmp) ||
        (proposed.logRetention != LogRetention::Off &&
         proposed.logRetention != LogRetention::Hours24 &&
         proposed.logRetention != LogRetention::Days7 &&
         proposed.logRetention != LogRetention::Days30)) {
        return std::nullopt;
    }
    return PreferenceSnapshot{expectedRevision + 1, proposed};
}

bool confirmPreferences(PreferenceSnapshot& current, const PreferenceSnapshot& pending,
                        const PreferenceSnapshot& readback) noexcept {
    const auto expected = preparePreferences(current, current.preferenceRevision, pending.values);
    if (!expected || pending.preferenceRevision != expected->preferenceRevision ||
        readback.preferenceRevision != pending.preferenceRevision ||
        readback.values != pending.values) {
        return false;
    }
    current = readback;
    return true;
}

} // namespace nuclearboat::sdk::application
