// M25 · 文件保存对话框与独立写授权的装配。仅宿主和写端能看到目标路径。
// 验证 B13、desktop-node-export。目录读取和业务存储没有签发权限。
#pragma once
#include "export-file-selection.hpp"
#include "selected-export-files.hpp"
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
namespace nuclearboat::bootstrap {
inline std::shared_ptr<ui::presentation::ExportFileSelection>
bindExportPicker(std::shared_ptr<sdk::adapters::SelectedExportFiles> files,
                 std::function<std::filesystem::path()> select) {
    if (!files || !select)
        return {};
    auto result = std::make_shared<ui::presentation::ExportFileSelection>();
    result->choose = [files, select = std::move(select)](
                         contract::SdkInstanceId instance) -> std::optional<contract::WriteToken> {
        if (!instance.valid())
            return contract::WriteToken{};
        const auto target = select();
        if (target.empty())
            return {};
        const auto token = files->authorize(
            target, instance.value, std::chrono::steady_clock::now() + std::chrono::seconds(60));
        return contract::WriteToken{token ? token->value : 0};
    };
    result->revoke = [files](contract::WriteToken token) { files->revoke({token.value}); };
    return result;
}
} // namespace nuclearboat::bootstrap
