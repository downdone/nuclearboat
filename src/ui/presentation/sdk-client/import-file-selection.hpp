// M12 · D10.4 只把宿主的一次性读授权交付给原窗口的预览查询。未交付时撤销。
// 验证　sdk-client.unit-tests.cpp、desktop-file-selection.e2e-tests.cpp
#pragma once

#include "desktop-queries.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace nuclearboat::ui::presentation {

enum class ImportFileKind { NodeList, RoutingProfile };
using ChooseImportFile =
    std::function<std::optional<contract::FileToken>(contract::SdkInstanceId, ImportFileKind)>;
using RevokeImportFile = std::function<void(contract::FileToken)>;

class ImportFileSelection final {
    struct Picker {
        ChooseImportFile pick;
        RevokeImportFile revoke;
    };
    std::shared_ptr<const Picker> picker_;

public:
    ImportFileSelection(ChooseImportFile pick, RevokeImportFile revoke)
        : picker_(std::make_shared<Picker>(Picker{std::move(pick), std::move(revoke)})) {}

    void revoke(contract::FileToken token) const noexcept {
        try {
            if (picker_ && picker_->revoke)
                picker_->revoke(token);
        } catch (...) {
            // 过期失效仍由宿主保证。
        }
    }
    // isCurrent 核对窗口代次和 SDK 实例。仅 deliver 接手授权时返回 true。
    [[nodiscard]] bool choose(contract::SdkInstanceId instance, ImportFileKind kind,
                              contract::QueryId query, std::function<bool()> isCurrent,
                              std::function<bool(contract::PreviewImport)> deliver,
                              bool* pickerCancelled = nullptr) const noexcept {
        // 选择器可能重入并销毁窗口。保留本次回调，返回后不再访问成员。
        const auto picker = picker_;
        if (!picker || !picker->pick || !picker->revoke || !isCurrent || !deliver ||
            !instance.valid() || !query.valid() ||
            (kind != ImportFileKind::NodeList && kind != ImportFileKind::RoutingProfile))
            return false;

        std::optional<contract::FileToken> token;
        try {
            if (!isCurrent())
                return false;
            token = picker->pick(instance, kind);
            if (!token) {
                if (pickerCancelled)
                    *pickerCancelled = true;
                return false;
            }
            contract::PreviewImport request{query, instance};
            if (kind == ImportFileKind::NodeList)
                request.source = contract::NodeListFile{*token};
            else
                request.source = contract::RoutingProfileFile{*token};
            if (request.validPayload() && isCurrent() && deliver(std::move(request)))
                return true;
        } catch (...) {
            // 宿主异常可能含文件路径，不传给窗口。已签发的授权仍需撤销。
        }
        if (token) {
            try {
                picker->revoke(*token);
            } catch (...) {
                // 撤销失败时由宿主的到期机制兜底，不再交付或重试。
            }
        }
        return false;
    }
};

} // namespace nuclearboat::ui::presentation
