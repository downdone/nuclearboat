// M15 · 一个核查对象只关联一次控制服务，旧服务的写后回读不允许迁移到新服务。
// 验证 U15、B07、E2E-18。每次写入最多发一次，失败后不自动执行逆操作。
#pragma once
#include "ports/control-selection-port.hpp"
namespace nuclearboat::sdk::application {
class ControlSelectionCheck final {
public:
    ControlSelectionCheck(ControlSelectionPort& port, ControlIdentity target)
        : port_(port), target_(target) {}
    [[nodiscard]] std::optional<ControlSelection> read() const;
    [[nodiscard]] ReadbackResult apply(const ControlChange& change);

private:
    ControlSelectionPort& port_;
    const ControlIdentity target_;
};
} // namespace nuclearboat::sdk::application
