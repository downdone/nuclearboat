// M15、M16 共用已支持的运行模式。直连保留本机入口与所选目标。验证 U15、U16、U20、U22、I6。
#pragma once

namespace nuclearboat::sdk::application {
enum class ControlMode { Rule, Global, Direct };

[[nodiscard]] constexpr bool validControlMode(ControlMode mode) noexcept {
    return mode == ControlMode::Rule || mode == ControlMode::Global || mode == ControlMode::Direct;
}
} // namespace nuclearboat::sdk::application
