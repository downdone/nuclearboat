// M16 · 本地文件读取边界。仅从已核销的 M32 获取完整输入，取消在交付前再核对一次。
// 验证 U16、B07、B13。禁止将读取异常原文或部分输入投影到界面。
#include "ports/import-source-port.hpp"
#include "proxy-catalog.hpp"
#include "route-policy.hpp"

namespace nuclearboat::sdk::application {
SourceContent readImportFile(LocalFileReader& reader, AuthorizedFileRead request,
                             std::stop_token stop) {
    if (!request.valid())
        return ReadFailure::Unauthorized;
    try {
        // 即使调用前已取消，仍交给读取端核销，不能把本次令牌留到下次使用。
        auto result = reader.readFile(request, stop);
        if (stop.stop_requested())
            return ReadFailure::Cancelled;
        if (auto* bytes = std::get_if<std::string>(&result); bytes && bytes->size() > 1024 * 1024)
            return ReadFailure::TooLarge;
        return result;
    } catch (...) {
        return stop.stop_requested() ? ReadFailure::Cancelled : ReadFailure::Unavailable;
    }
}

ProfileFileResult readImportProfileFile(LocalFileReader& reader, AuthorizedFileRead request,
                                        std::stop_token stop) {
    if (!request.valid() || request.purpose != ImportFilePurpose::RoutingProfile)
        return ReadFailure::Unauthorized;
    try {
        // 预取消仍须核销。不能退回不含文件名的普通读取，也不能为名称再读一次。
        auto result = reader.readProfileFile(request, stop);
        if (stop.stop_requested())
            return ReadFailure::Cancelled;
        auto* file = std::get_if<ProfileFileContent>(&result);
        if (!file)
            return result;
        if (file->rules.size() > maxProfileFileBytes)
            return ReadFailure::TooLarge;
        constexpr std::string_view suffix = ".conf";
        const std::string_view name = file->name;
        if (name.size() <= suffix.size() ||
            !domain::sameProfileName(name.substr(name.size() - suffix.size()), suffix) ||
            !domain::newProfileName(name) || !domain::parseRoutingRules(file->rules))
            return ReadFailure::InvalidInput;
        if (stop.stop_requested())
            return ReadFailure::Cancelled;
        return result;
    } catch (...) {
        return stop.stop_requested() ? ReadFailure::Cancelled : ReadFailure::Unavailable;
    }
}
} // namespace nuclearboat::sdk::application
