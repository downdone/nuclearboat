// M22 · DATA-03 · 在已确认的本地目录写入临时清单，复核目标后按句柄原子改名。
// 验证 U22-6、B13、E2E-22。写授权只核销一次，写出不占用 SQLite 连接或目录事务。
#include "selected-export-files.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <windows.h>
#include <bcrypt.h>

namespace nuclearboat::sdk::adapters {
namespace {
using namespace application;
using Clock = std::chrono::steady_clock;
using Path = std::filesystem::path;
constexpr std::size_t maxBytes = 1024 * 1024;

struct CloseFile {
    void operator()(void* file) const noexcept { CloseHandle(file); }
};
using File = std::unique_ptr<void, CloseFile>;

struct Identity {
    DWORD volume;
    DWORD indexHigh;
    DWORD indexLow;
    LONGLONG created;
    bool operator==(const Identity&) const = default;
};

struct Target {
    bool exists{};
    Identity identity{};
    std::uint64_t length{};
    LONGLONG modified{};
    LONGLONG changed{};
    bool operator==(const Target&) const = default;
};

struct Grant {
    std::uint64_t instance;
    Clock::time_point expires;
    Path path;
    Identity parent;
    Target target;
};

bool randomValue(std::uint64_t& value) {
    return BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&value), sizeof(value),
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 && value;
}

bool validComponent(std::wstring_view part) {
    if (part.empty() || part.back() == L'.' || part.back() == L' ' ||
        part.find_first_of(L"<>:\"|?*") != part.npos)
        return false;
    // DOS 设备名加扩展名仍可解析到设备，须在调用文件 API 前排除。
    auto stem = part.substr(0, part.find(L'.'));
    while (stem.ends_with(L' '))
        stem.remove_suffix(1);
    const auto matches = [](std::wstring_view name, const wchar_t* reserved) {
        return CompareStringOrdinal(name.data(), static_cast<int>(name.size()), reserved, -1,
                                    TRUE) == CSTR_EQUAL;
    };
    for (const auto* device : {L"CON", L"AUX", L"NUL", L"PRN", L"CONIN$", L"CONOUT$"})
        if (matches(stem, device))
            return false;
    return !(stem.size() == 4 &&
             (matches(stem.substr(0, 3), L"COM") || matches(stem.substr(0, 3), L"LPT")) &&
             std::wstring_view(L"0123456789¹²³").find(stem.back()) != stem.npos);
}

bool validPath(const Path& path) {
    if (!path.is_absolute() || path.root_name().native().size() != 2 ||
        path.native()[1] != L':' || path.native().size() > 32767 ||
        path.native().find(L'\0') != std::wstring::npos ||
        _wcsicmp(path.extension().c_str(), L".json") != 0)
        return false;
    const auto type = GetDriveTypeW(path.root_path().c_str());
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK)
        return false;
    for (const auto& part : path.relative_path())
        if (!validComponent(part.native()))
            return false;
    return true;
}

std::optional<Identity> inspect(HANDLE file, bool directory, BY_HANDLE_FILE_INFORMATION& info,
                                FILE_BASIC_INFO& times) {
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info) ||
        !GetFileInformationByHandleEx(file, FileBasicInfo, &times, sizeof(times)) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE |
                                  FILE_ATTRIBUTE_OFFLINE)) ||
        bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory ||
        (!info.nFileIndexHigh && !info.nFileIndexLow))
        return {};
    return Identity{info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                    times.CreationTime.QuadPart};
}

// 逐级检查并保持目录句柄至改名完成。目录时间会随临时文件变化，只比较对象身份。
std::optional<Identity> pinParents(const Path& path, std::vector<File>& parents) {
    const auto parent = path.parent_path();
    auto current = parent.root_path();
    const auto relative = parent.relative_path();
    auto next = relative.begin();
    for (;;) {
        if (next != relative.end())
            current /= *next++;
        auto raw = CreateFileW(current.c_str(), FILE_READ_ATTRIBUTES,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (raw == INVALID_HANDLE_VALUE)
            return {};
        File file(raw);
        BY_HANDLE_FILE_INFORMATION info{};
        FILE_BASIC_INFO times{};
        const auto id = inspect(raw, true, info, times);
        if (!id)
            return {};
        parents.push_back(std::move(file));
        if (next == relative.end())
            return id;
    }
}

std::optional<Target> inspectTarget(const Path& path) {
    auto raw = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND)
            return Target{};
        return {};
    }
    File file(raw);
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO times{};
    const auto id = inspect(raw, false, info, times);
    if (!id || (info.dwFileAttributes & FILE_ATTRIBUTE_READONLY))
        return {};
    return Target{true, *id,
                  (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
                  times.LastWriteTime.QuadPart, times.ChangeTime.QuadPart};
}

std::optional<ExportFailure> appendString(std::string& output, std::string_view text) {
    if (text.size() > maxBytes || output.size() + text.size() + 2 > maxBytes)
        return ExportFailure::TooLarge;
    if (text.empty() || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                              static_cast<int>(text.size()), nullptr, 0))
        return ExportFailure::InvalidInput;
    constexpr char hex[] = "0123456789abcdef";
    output += '"';
    for (const unsigned char c : text) {
        if (c < 0x20) {
            output += "\\u00";
            output += hex[c >> 4];
            output += hex[c & 15];
        } else {
            if (c == '"' || c == '\\')
                output += '\\';
            output += static_cast<char>(c);
        }
        if (output.size() >= maxBytes)
            return ExportFailure::TooLarge;
    }
    output += '"';
    return {};
}

std::optional<ExportFailure> encode(std::span<const PublicExportNode> nodes, std::string& output,
                                    std::stop_token stop) {
    if (nodes.empty())
        return ExportFailure::InvalidInput;
    if (nodes.size() > 500)
        return ExportFailure::TooLarge;
    output = "[";
    for (const auto& node : nodes) {
        if (stop.stop_requested())
            return ExportFailure::Cancelled;
        if (output.size() > 1)
            output += ',';
        output += "{\"name\":";
        if (auto error = appendString(output, node.name))
            return error;
        output += ",\"protocol\":";
        if (auto error = appendString(output, node.protocol))
            return error;
        output += ",\"group\":";
        if (auto error = appendString(output, node.group))
            return error;
        output += '}';
    }
    output += ']';
    if (output.size() > maxBytes)
        return ExportFailure::TooLarge;
    return {};
}

struct PendingFile {
    File file;
    ~PendingFile() {
        // 临时文件独占打开，失败时只能删除本次句柄指向的对象，不能按同名路径删除。
        if (file) {
            FILE_DISPOSITION_INFO remove{TRUE};
            SetFileInformationByHandle(file.get(), FileDispositionInfo, &remove, sizeof(remove));
        }
    }
    bool create(const Path& parent) {
        std::uint64_t nonce{};
        if (!randomValue(nonce))
            return false;
        const auto path = parent / (L".nuclearboat-" + std::to_wstring(nonce) + L".tmp");
        const auto raw = CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (raw == INVALID_HANDLE_VALUE)
            return false;
        file.reset(raw);
        return true;
    }
};

ExportOutcome replace(const Grant& grant, const std::string& bytes, std::uint32_t count,
                      const ExportFileOptions& options, std::stop_token stop) {
    const auto interrupted = [&]() -> std::optional<ExportFailure> {
        if (stop.stop_requested())
            return ExportFailure::Cancelled;
        if (Clock::now() >= grant.expires)
            return ExportFailure::Expired;
        return {};
    };
    std::vector<File> parents;
    if (pinParents(grant.path, parents) != grant.parent ||
        inspectTarget(grant.path) != grant.target)
        return ExportFailure::Unavailable;
    PendingFile pending;
    if (!pending.create(grant.path.parent_path()))
        return ExportFailure::Unavailable;
    const auto capacity = options.writableBytes.value_or(maxBytes);
    std::size_t offset{};
    while (offset < bytes.size()) {
        if (auto failure = interrupted())
            return *failure;
        if (offset >= capacity)
            return ExportFailure::Unavailable;
        const auto chunk = static_cast<DWORD>(
            std::min<std::size_t>({65536, bytes.size() - offset, capacity - offset}));
        DWORD written{};
        if (!WriteFile(pending.file.get(), bytes.data() + offset, chunk, &written, nullptr) ||
            written != chunk)
            return ExportFailure::Unavailable;
        offset += written;
    }
    if (!FlushFileBuffers(pending.file.get()))
        return ExportFailure::Unavailable;

    const auto nameBytes = static_cast<DWORD>(grant.path.native().size() * sizeof(wchar_t));
    const auto size = static_cast<DWORD>(sizeof(FILE_RENAME_INFO) + nameBytes);
    auto buffer = std::make_unique<std::byte[]>(size);
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.get());
    // 用户选择时尚不存在的目标即使在最后一次检查后才出现，也禁止覆盖。
    rename->ReplaceIfExists = grant.target.exists;
    rename->FileNameLength = nameBytes;
    std::memcpy(rename->FileName, grant.path.c_str(), nameBytes);
    if (options.observe)
        options.observe(ExportFileStage::BeforeReplace);
    if (inspectTarget(grant.path) != grant.target)
        return ExportFailure::Unavailable;
    if (auto failure = interrupted())
        return *failure;
    if (!SetFileInformationByHandle(pending.file.get(), FileRenameInfo, rename, size))
        return ExportFailure::Unavailable;
    // 成功改名即确认，先解除临时文件清理，再交付回执。迟到取消不能更改事实。
    pending.file.reset();
    if (options.observe) {
        try {
            options.observe(ExportFileStage::Replaced);
        } catch (...) {
            // 已提交，观察者失败不能诱发二次写出。
        }
    }
    return ExportReceipt{count, bytes.size()};
}
} // namespace

struct SelectedExportFiles::Registry {
    std::mutex mutex;
    std::map<std::uint64_t, Grant> entries;
    ExportFileOptions options;
};

SelectedExportFiles::SelectedExportFiles() : SelectedExportFiles(ExportFileOptions{}) {
}
SelectedExportFiles::SelectedExportFiles(ExportFileOptions options)
    : registry_(std::make_unique<Registry>()) {
    registry_->options = std::move(options);
}
SelectedExportFiles::~SelectedExportFiles() = default;

std::optional<WriteToken> SelectedExportFiles::authorize(const Path& selected,
                                                        std::uint64_t instance,
                                                        Clock::time_point expires) {
    auto path = selected;
    path.make_preferred();
    if (!instance || expires <= Clock::now() || !validPath(path))
        return {};
    std::vector<File> parents;
    const auto parent = pinParents(path, parents);
    if (!parent)
        return {};
    const auto target = inspectTarget(path);
    WriteToken token{};
    if (!target || !randomValue(token.value))
        return {};
    std::lock_guard lock(registry_->mutex);
    auto& entries = registry_->entries;
    const auto now = Clock::now();
    std::erase_if(entries, [now](const auto& item) { return item.second.expires <= now; });
    if (entries.size() >= 64 || expires <= now ||
        !entries.emplace(token.value, Grant{instance, expires, path, *parent, *target}).second)
        return {};
    return token;
}

void SelectedExportFiles::revoke(WriteToken token) noexcept {
    std::lock_guard lock(registry_->mutex);
    registry_->entries.erase(token.value);
}

ExportOutcome SelectedExportFiles::writeNodeList(AuthorizedExport request,
                                                std::span<const PublicExportNode> nodes,
                                                std::stop_token stop) {
    try {
        Grant grant{};
        {
            std::lock_guard lock(registry_->mutex);
            auto& entries = registry_->entries;
            const auto item = entries.find(request.token.value);
            if (!request.valid() || item == entries.end() ||
                item->second.instance != request.instance)
                return ExportFailure::Unauthorized;
            grant = std::move(item->second);
            entries.erase(item);
        }
        if (stop.stop_requested())
            return ExportFailure::Cancelled;
        if (Clock::now() >= grant.expires)
            return ExportFailure::Expired;
        std::string bytes;
        if (const auto error = encode(nodes, bytes, stop))
            return *error;
        return replace(grant, bytes, static_cast<std::uint32_t>(nodes.size()), registry_->options,
                       stop);
    } catch (...) {
        return ExportFailure::Unavailable;
    }
}

} // namespace nuclearboat::sdk::adapters
