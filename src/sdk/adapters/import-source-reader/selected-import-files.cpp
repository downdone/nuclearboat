// M32 · 选择和读取分别打开只读句柄。比较文件身份和变更时间，避免读到同名替换物。
// 验证 U32、B13。锁只用于令牌归属，不在读取文件时阻塞其他请求。
#include "selected-import-files.hpp"
#include <algorithm>
#include <iterator>
#include <map>
#include <mutex>
#include <utility>
#include <vector>
#include <windows.h>

// MinGW 的 bcrypt.h 依赖 Windows 基础类型，必须后置。
#include <bcrypt.h>

namespace nuclearboat::sdk::adapters {
namespace {
using namespace application;
using Clock = std::chrono::steady_clock;
struct CloseFile {
    void operator()(void* handle) const noexcept { CloseHandle(handle); }
};
using File = std::unique_ptr<void, CloseFile>;

struct Identity {
    DWORD volume;
    DWORD indexHigh;
    DWORD indexLow;
    std::uint64_t length;
    LONGLONG created;
    LONGLONG modified;
    LONGLONG changed;
    bool operator==(const Identity&) const = default;
};
std::optional<Identity> identity(HANDLE file) {
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO times{};
    if (!GetFileInformationByHandle(file, &info) ||
        !GetFileInformationByHandleEx(file, FileBasicInfo, &times, sizeof(times)) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY |
                                  FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_OFFLINE)) ||
        (!info.nFileIndexHigh && !info.nFileIndexLow))
        return {};
    return Identity{info.dwVolumeSerialNumber,
                    info.nFileIndexHigh,
                    info.nFileIndexLow,
                    (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
                    times.CreationTime.QuadPart,
                    times.LastWriteTime.QuadPart,
                    times.ChangeTime.QuadPart};
}

File openLocalFile(const std::filesystem::path& path) {
    const auto& name = path.native();
    if (!path.is_absolute() || path.root_name().native().size() != 2 || name[1] != L':' ||
        name.find(L'\0') != std::wstring::npos || name.find(L':', 2) != std::wstring::npos ||
        path.filename().empty())
        return {};
    const auto drive = GetDriveTypeW(path.root_path().c_str());
    if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE && drive != DRIVE_RAMDISK)
        return {};
    // 禁止 NT 设备前缀、备用数据流和目录重解析，逐级固定父目录直到拿到最终句柄。
    std::vector<File> parents;
    std::filesystem::path current = path.root_path();
    const auto relative = path.relative_path();
    for (auto it = relative.begin(); it != relative.end(); ++it) {
        const auto& part = it->native();
        if (part.empty() || part.back() == L'.' || part.back() == L' ')
            return {};
        current /= *it;
        const bool parent = std::next(it) != relative.end();
        const auto raw = CreateFileW(
            current.c_str(), parent ? FILE_READ_ATTRIBUTES : GENERIC_READ,
            parent ? (FILE_SHARE_READ | FILE_SHARE_WRITE) : FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT |
                (parent ? FILE_FLAG_BACKUP_SEMANTICS : FILE_FLAG_SEQUENTIAL_SCAN),
            nullptr);
        if (raw == INVALID_HANDLE_VALUE)
            return {};
        File opened(raw);
        BY_HANDLE_FILE_INFORMATION info{};
        if (GetFileType(raw) != FILE_TYPE_DISK || !GetFileInformationByHandle(raw, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != parent)
            return {};
        if (!parent)
            return opened;
        parents.push_back(std::move(opened));
    }
    return {};
}
struct Grant {
    std::uint64_t instance;
    ImportFilePurpose purpose;
    Clock::time_point expires;
    std::filesystem::path path;
    Identity selected;
};
} // namespace

struct SelectedImportFiles::Registry {
    std::mutex mutex;
    std::map<std::uint64_t, Grant> entries;
};
SelectedImportFiles::SelectedImportFiles() : registry_(std::make_unique<Registry>()) {
}
SelectedImportFiles::~SelectedImportFiles() = default;
std::optional<FileToken> SelectedImportFiles::authorize(const std::filesystem::path& path,
                                                        std::uint64_t instance,
                                                        ImportFilePurpose purpose,
                                                        Clock::time_point expires) {
    if (!AuthorizedFileRead{{1}, instance, purpose}.valid() || expires <= Clock::now())
        return {};
    auto file = openLocalFile(path);
    if (!file)
        return {};
    auto selected = identity(file.get());
    if (!selected)
        return {};
    std::lock_guard lock(registry_->mutex);
    auto& entries = registry_->entries;
    const auto now = Clock::now();
    std::erase_if(entries, [&](const auto& item) { return item.second.expires <= now; });
    if (entries.size() >= 64 || expires <= now)
        return {};
    FileToken token{};
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&token.value), sizeof(token.value),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0 ||
        !token.value ||
        !entries.emplace(token.value, Grant{instance, purpose, expires, path, *selected}).second)
        return {};
    return token;
}
void SelectedImportFiles::revoke(FileToken token) noexcept {
    std::lock_guard lock(registry_->mutex);
    registry_->entries.erase(token.value);
}
SourceContent SelectedImportFiles::readFile(AuthorizedFileRead request, std::stop_token stop) {
    return readSelected(request, stop, nullptr);
}

ProfileFileResult SelectedImportFiles::readProfileFile(AuthorizedFileRead request,
                                                       std::stop_token stop) {
    if (request.purpose != ImportFilePurpose::RoutingProfile)
        return ReadFailure::Unauthorized;
    std::string name;
    auto result = readSelected(request, stop, &name);
    if (auto* failure = std::get_if<ReadFailure>(&result))
        return *failure;
    return ProfileFileContent{std::move(name), std::move(std::get<std::string>(result))};
}

SourceContent SelectedImportFiles::readSelected(AuthorizedFileRead request, std::stop_token stop,
                                                std::string* profileName) {
    Grant grant{};
    {
        std::lock_guard lock(registry_->mutex);
        auto& entries = registry_->entries;
        auto item = entries.find(request.token.value);
        if (!request.valid() || item == entries.end() ||
            item->second.instance != request.instance || item->second.purpose != request.purpose)
            return ReadFailure::Unauthorized;
        grant = std::move(item->second);
        entries.erase(item);
    }
    auto interrupted = [&]() -> std::optional<ReadFailure> {
        if (stop.stop_requested())
            return ReadFailure::Cancelled;
        if (Clock::now() >= grant.expires)
            return ReadFailure::Expired;
        return {};
    };
    if (auto error = interrupted())
        return *error;
    if (grant.selected.length > (profileName ? maxProfileFileBytes : 1024 * 1024))
        return ReadFailure::TooLarge;
    if (profileName) {
        const auto filename = grant.path.filename();
        const auto extension = filename.extension().native();
        if (extension.size() != 5 ||
            CompareStringOrdinal(extension.c_str(), 5, L".conf", 5, TRUE) != CSTR_EQUAL)
            return ReadFailure::InvalidInput;
        const auto bytes = filename.u8string();
        if (bytes.size() > 128)
            return ReadFailure::InvalidInput;
        profileName->assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }
    auto file = openLocalFile(grant.path);
    if (!file || identity(file.get()) != grant.selected)
        return ReadFailure::Unavailable;
    std::string bytes(static_cast<std::size_t>(grant.selected.length), '\0');
    for (std::size_t offset = 0; offset < bytes.size();) {
        if (auto error = interrupted())
            return *error;
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(65536, bytes.size() - offset));
        DWORD count = 0;
        if (!ReadFile(file.get(), bytes.data() + offset, chunk, &count, nullptr) || count != chunk)
            return ReadFailure::Unavailable;
        offset += count;
    }
    if (identity(file.get()) != grant.selected)
        return ReadFailure::Unavailable;
    if (auto error = interrupted())
        return *error;
    return bytes;
}
} // namespace nuclearboat::sdk::adapters
