// M25 · 文件选择器唯一持有签发能力。只把无路径的结果传给 M12，M16 只接收读取接口。
// 验证 B13、desktop-file-selection。令牌用途和当前实例在这里绑定，目录格式另行校验。
#pragma once
#include "desktop-events.hpp"
#include "selected-import-files.hpp"
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

namespace nuclearboat::bootstrap {
class ImportFileGrants final {
public:
    explicit ImportFileGrants(std::shared_ptr<sdk::adapters::SelectedImportFiles> files)
        : files_(std::move(files)) {}
    [[nodiscard]] std::optional<contract::FileToken> grant(const std::filesystem::path& selected,
                                                           contract::SdkInstanceId instance,
                                                           bool routingProfile) const {
        using namespace std::chrono;
        using Purpose = sdk::application::ImportFilePurpose;
        if (!files_ || !instance.valid() || selected.empty())
            return {};
        const auto token = files_->authorize(
            selected, instance.value, routingProfile ? Purpose::RoutingProfile : Purpose::NodeList,
            steady_clock::now() + seconds(60));
        if (!token || !token->value)
            return {};
        return contract::FileToken{token->value};
    }
    void revoke(contract::FileToken token) const noexcept {
        if (files_ && token.valid())
            files_->revoke({token.value});
    }

private:
    std::shared_ptr<sdk::adapters::SelectedImportFiles> files_;
};
} // namespace nuclearboat::bootstrap
