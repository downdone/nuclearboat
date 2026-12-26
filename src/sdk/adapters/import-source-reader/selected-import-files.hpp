// M32 · 宿主授权本地普通文件。实例和用途限定一次性消费，路径只在适配器内部保留。
// 验证 U32、B13。外部调用方只向 M16 注入 LocalFileReader。
#pragma once
#include "ports/import-source-port.hpp"
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>

namespace nuclearboat::sdk::adapters {
class SelectedImportFiles final : public application::LocalFileReader {
public:
    SelectedImportFiles();
    ~SelectedImportFiles() override;
    [[nodiscard]] std::optional<application::FileToken>
    authorize(const std::filesystem::path& path, std::uint64_t instance,
              application::ImportFilePurpose purpose,
              std::chrono::steady_clock::time_point expires);
    void revoke(application::FileToken token) noexcept;
    [[nodiscard]] application::SourceContent readFile(application::AuthorizedFileRead request,
                                                      std::stop_token stop) override;
    [[nodiscard]] application::ProfileFileResult
    readProfileFile(application::AuthorizedFileRead request, std::stop_token stop) override;

private:
    // 仅配置读取传入名称接收端。名称和内容必须来自同一次核销。
    [[nodiscard]] application::SourceContent readSelected(application::AuthorizedFileRead request,
                                                          std::stop_token stop,
                                                          std::string* profileName);
    struct Registry;
    std::unique_ptr<Registry> registry_;
};
} // namespace nuclearboat::sdk::adapters
