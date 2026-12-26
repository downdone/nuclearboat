// M15 · 成员写入不改变模式，模式写入不改变成员，整份候选重载会恢复规则模式。
// 验证 U15、B07、E2E-18。拒绝且保持不变和写后不明必须分开处理。
#include "control-selection.hpp"

namespace nuclearboat::sdk::application {
std::optional<ControlSelection> ControlSelectionCheck::read() const {
    if (!target_.generation || !target_.controlPort)
        return {};
    auto observed = port_.readSelection(target_);
    if (!observed || !observed->globalBound)
        return {};
    return observed;
}
ReadbackResult ControlSelectionCheck::apply(const ControlChange& change) {
    const auto before = read();
    if (!before)
        return ReadbackResult::Unconfirmed;
    auto expected = *before;
    if (const auto* mode = std::get_if<ControlMode>(&change))
        expected.mode = *mode;
    else if (const auto* member = std::get_if<ControlMember>(&change))
        expected.selected = *member;
    else {
        expected.mode = ControlMode::Rule;
        expected.selected = std::get<ControlReload>(change).selected;
        expected.clientHalfCloseSeconds = std::get<ControlReload>(change).clientHalfCloseSeconds;
    }
    const auto response = port_.changeSelection(target_, change);
    if (response == WriteResponse::Unknown)
        return ReadbackResult::Unconfirmed;
    const auto observed = read();
    if (!observed)
        return ReadbackResult::Unconfirmed;
    if (response == WriteResponse::Rejected)
        return *observed == *before ? ReadbackResult::RejectedUnchanged
                                    : ReadbackResult::Unconfirmed;
    return *observed == expected ? ReadbackResult::Confirmed : ReadbackResult::Unconfirmed;
}
} // namespace nuclearboat::sdk::application
