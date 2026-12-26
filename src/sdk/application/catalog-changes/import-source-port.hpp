// M16 · 本地来源由实例、用途与一次性令牌共同授权。读取端无写权限、原始路径或签发能力。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp、B07
#pragma once

#include <cstddef>
#include <cstdint>
#include <stop_token>
#include <string>
#include <variant>

namespace nuclearboat::sdk::application {

struct FileToken {
    std::uint64_t value;
    bool operator==(const FileToken&) const = default;
};

enum class ReadFailure {
    Unauthorized,
    Expired,
    TooLarge,
    Cancelled,
    Unavailable,
    Unsupported,
    InvalidInput
};
using SourceContent = std::variant<std::string, ReadFailure>;

inline constexpr std::size_t maxProfileFileBytes = 32 * 1024;
struct ProfileFileContent {
    std::string name; // 仅文件名，含 .conf 扩展名。
    std::string rules;
    bool operator==(const ProfileFileContent&) const = default;
};
using ProfileFileResult = std::variant<ProfileFileContent, ReadFailure>;

enum class ImportFilePurpose { NodeList, RoutingProfile };
struct AuthorizedFileRead {
    FileToken token;
    std::uint64_t instance;
    ImportFilePurpose purpose;
    [[nodiscard]] bool valid() const noexcept {
        return token.value && instance &&
               (purpose == ImportFilePurpose::NodeList ||
                purpose == ImportFilePurpose::RoutingProfile);
    }
};
class LocalFileReader {
public:
    virtual ~LocalFileReader() = default;
    [[nodiscard]] virtual SourceContent readFile(AuthorizedFileRead request,
                                                 std::stop_token stop) = 0;
    [[nodiscard]] virtual ProfileFileResult readProfileFile(AuthorizedFileRead, std::stop_token) {
        return ReadFailure::Unsupported;
    }
};

[[nodiscard]] SourceContent readImportFile(LocalFileReader& reader, AuthorizedFileRead request,
                                           std::stop_token stop);
[[nodiscard]] ProfileFileResult
readImportProfileFile(LocalFileReader& reader, AuthorizedFileRead request, std::stop_token stop);

// 离线缓冲适配端口，兼容原有纯内存测试。
class ImportSourceReader {
public:
    virtual ~ImportSourceReader() = default;
    [[nodiscard]] virtual SourceContent readNodeList(FileToken token, std::uint64_t nowMs,
                                                     bool cancelled) = 0;
};

} // namespace nuclearboat::sdk::application
