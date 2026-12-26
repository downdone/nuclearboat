// M22 · DATA-03 · 核销宿主确认的单次写授权，仅写入脱敏清单，不依赖业务数据库。
// 验证　tests/sdk/adapters/local-storage/local-storage.unit-tests.cpp、B13、E2E-22
#pragma once

#include "ports/export-node-list-port.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>

namespace nuclearboat::sdk::adapters {

enum class ExportFileStage { BeforeReplace, Replaced };
struct ExportFileOptions {
    // 可选的单次写入配额，用于确定性地模拟部分写入后空间不足。
    std::optional<std::uint64_t> writableBytes;
    std::function<void(ExportFileStage)> observe;
};

class SelectedExportFiles final : public application::NodeListExportWriter {
public:
    SelectedExportFiles();
    explicit SelectedExportFiles(ExportFileOptions options);
    ~SelectedExportFiles() override;

    // 路径只来自宿主保存选择器，调用方仅转交令牌。撤销仅影响尚未核销的授权。
    [[nodiscard]] std::optional<application::WriteToken>
    authorize(const std::filesystem::path& path, std::uint64_t instance,
              std::chrono::steady_clock::time_point expires);
    void revoke(application::WriteToken token) noexcept;
    [[nodiscard]] application::ExportOutcome
    writeNodeList(application::AuthorizedExport request,
                  std::span<const application::PublicExportNode> nodes,
                  std::stop_token stop) override;

private:
    struct Registry;
    std::unique_ptr<Registry> registry_;
};

} // namespace nuclearboat::sdk::adapters
