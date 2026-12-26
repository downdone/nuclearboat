// M25 · 选择器只在宿主传递路径，M12 只能发起限用途选择。验证 desktop-file-selection。
// 文件选择过程中窗口可能解绑，返回后由 M12 复查身份并撤销失效的令牌。
#pragma once
#include "import-file-grants.hpp"
#include "import-file-selection.hpp"
#include <functional>
#include <optional>
#include <utility>

namespace nuclearboat::bootstrap {
using PickLocalFile = std::function<std::filesystem::path(ui::presentation::ImportFileKind)>;

inline ui::presentation::ChooseImportFile bindImportPicker(ImportFileGrants grants,
                                                           PickLocalFile pick) {
    using Kind = ui::presentation::ImportFileKind;
    return [grants = std::move(grants), pick = std::move(pick)](
               contract::SdkInstanceId instance, Kind kind) -> std::optional<contract::FileToken> {
        if (!instance.valid() || !pick || (kind != Kind::NodeList && kind != Kind::RoutingProfile))
            return {};
        const auto path = pick(kind);
        if (path.empty())
            return {};
        // 空选择才是用户取消。授权失败交付无效标识，供呈现层显示受限错误。
        return grants.grant(path, instance, kind == Kind::RoutingProfile)
            .value_or(contract::FileToken{});
    };
}
} // namespace nuclearboat::bootstrap
