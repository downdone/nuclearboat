// M28 · 偏好独立于目录和运行版本，保存结果必须是回读的完整值。验证 U28、B07。
#pragma once

#include "ports/node-latency-probe.hpp"
#include <cstdint>
#include <optional>

namespace nuclearboat::sdk::application {
enum class Language { Default, SimplifiedChinese, English };
enum class LogRetention { Off, Hours24, Days7, Days30 };
enum class UpdateFrequency { Manual, Hours6, Daily, Weekly };
struct PreferenceValues {
    Language language{Language::English};
    ProbeMethod probeMethod{ProbeMethod::Tcp};
    LogRetention logRetention{LogRetention::Off};
    UpdateFrequency profileUpdate{UpdateFrequency::Manual},
        subscriptionUpdate{UpdateFrequency::Manual}, regionDatabaseUpdate{UpdateFrequency::Manual};
    bool vpnReminder{false}, gentlePolicy{true}, excludeRoute{false};
    bool lightMode{};
    bool operator==(const PreferenceValues&) const = default;
};
struct PreferenceSnapshot {
    std::uint64_t preferenceRevision{};
    PreferenceValues values{};
    bool operator==(const PreferenceSnapshot&) const = default;
};
class PreferenceStore {
public:
    virtual ~PreferenceStore() = default;
    virtual std::optional<PreferenceSnapshot> readPreferences() = 0;
    virtual std::optional<PreferenceSnapshot>
    savePreferences(std::uint64_t expectedRevision, const PreferenceSnapshot& candidate) = 0;
};
} // namespace nuclearboat::sdk::application
