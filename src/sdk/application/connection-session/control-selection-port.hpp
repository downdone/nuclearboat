// M15 → M20 · 仅用于无数据端口的内核选择核查。所有键在本模块内映射，不接受任意控制路径。
// 验证 U15、B07、E2E-18。确认状态必须来自写后回读；仅有 HTTP 响应不能提交。
#pragma once
#include "control-service-port.hpp"
#include "ports/control-mode.hpp"
#include <variant>

namespace nuclearboat::sdk::application {
enum class ControlMember { Reject, Drop, Pass };
struct ControlSelection {
    ControlMode mode{};
    ControlMember selected{};
    ControlMember first{};
    bool globalBound{};
    int clientHalfCloseSeconds{};
    bool operator==(const ControlSelection&) const = default;
};
struct ControlReload {
    ControlMember selected;
    int clientHalfCloseSeconds{};
};
using ControlChange = std::variant<ControlMode, ControlMember, ControlReload>;
enum class WriteResponse { Accepted, Rejected, Unknown };
enum class ReadbackResult { Confirmed, RejectedUnchanged, Unconfirmed };
class ControlSelectionPort {
public:
    virtual ~ControlSelectionPort() = default;
    [[nodiscard]] virtual std::optional<ControlSelection> readSelection(ControlIdentity target) = 0;
    [[nodiscard]] virtual WriteResponse changeSelection(ControlIdentity target,
                                                        const ControlChange& change) = 0;
};
} // namespace nuclearboat::sdk::application
