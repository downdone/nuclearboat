// M12 · 只请求和释放宿主写授权。选取取消为空值，拒绝授权为无效值。
// 验证 U12、B13、desktop-node-export。不得向页面暴露路径或复用读取令牌。
#pragma once
#include "desktop-events.hpp"
#include <functional>
#include <optional>
namespace nuclearboat::ui::presentation {
struct ExportFileSelection {
    std::function<std::optional<contract::WriteToken>(contract::SdkInstanceId)> choose;
    std::function<void(contract::WriteToken)> revoke;
};
} // namespace nuclearboat::ui::presentation
