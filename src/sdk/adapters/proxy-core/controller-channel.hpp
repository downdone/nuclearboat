// M20 内部 · 服务端口线索解析和鉴权。仅允许核实后的本代回环端点。
// 验证 U20、B09、managed_control。Qt 类型、密钥和响应原文仅在本模块内部使用。
#pragma once
#include "ports/control-selection-port.hpp"
#include "ports/managed-route-plan.hpp"
#include "ports/node-latency-probe.hpp"
#include <QByteArray>
#include <cstdint>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

namespace nuclearboat::sdk::adapters::control {
[[nodiscard]] std::optional<std::uint16_t> advertisedPort(std::string_view text) noexcept;
struct ExpectedRouting {
    std::uint64_t selected{};
    std::vector<std::uint64_t> members;
    bool selectedTcpFastOpen{}; // 与本代选中成员的控制回读核对，不能推断握手结果。
    std::string routingRules{"MATCH,PROXY\n"};
    application::ControlMode mode{application::ControlMode::Rule};
};
struct Channel {
    std::uint16_t port{};
    const QByteArray& secret;
    std::function<bool()> verified;
    std::uint16_t httpPort{};
};
[[nodiscard]] QByteArray candidatePlan(const QByteArray& secret,
                                       application::ControlReload profile);
[[nodiscard]] std::optional<application::ControlSelection> selection(const Channel& channel);
[[nodiscard]] application::WriteResponse change(const Channel& channel,
                                                const application::ControlChange& change);
[[nodiscard]] QByteArray compilePlan(const QByteArray& secret,
                                     const application::ManagedRoutePlan& plan,
                                     const application::ReadMemberCredentials& read,
                                     std::uint16_t httpPort = 0);
[[nodiscard]] bool verifyRouting(const Channel& channel, const ExpectedRouting& expected);
using Totals = std::pair<std::uint64_t, std::uint64_t>;
[[nodiscard]] std::optional<Totals> traffic(const Channel& channel, std::stop_token stop);
[[nodiscard]] bool install(const Channel& channel, QByteArray payload);
[[nodiscard]] bool select(const Channel& channel, std::uint64_t node);
[[nodiscard]] application::LatencyResult
desktopDelay(const Channel& channel, const application::ProbeTask& task, std::stop_token stop);
[[nodiscard]] bool authenticate(const Channel& channel);
// 仅在已核实本代成员的工作者上调用。测试 URL 必须由本模块从受控回环端口构造。
[[nodiscard]] application::LatencyResult
measureHttpDelay(const Channel& channel, const application::ProbeTask& task,
                 std::uint16_t targetPort, std::stop_token stop, std::uint64_t activeGeneration = 0,
                 std::uint64_t fallbackTarget = 0);
} // namespace nuclearboat::sdk::adapters::control
