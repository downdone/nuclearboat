// M25 · D28.2 仅对验证过的独立预览包整目录换名。迁移失败不动原包。验证 U25-2、U25-5。
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "portable-maintenance.hpp"

#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace nuclearboat::bootstrap {
namespace {
namespace fs = std::filesystem;
using Path = fs::path;
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
constexpr auto relationship = L".portable-rollback";

Path sibling(Path path, const wchar_t* suffix) {
    return path += suffix;
}

bool absent(const Path& path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
        return false;
    const auto error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

bool ordinary(const Path& path) {
    const auto attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

// 拒绝设备路径、盘根、别名分量和经过目录连接的上级路径。
bool localDirectory(const Path& root) {
    const auto drive = root.root_name().native();
    if (!root.is_absolute() || !root.has_filename() || drive.size() != 2 || drive[1] != L':' ||
        root.native().find(L'\0') != std::wstring::npos)
        return false;
    auto path = root.root_path();
    for (const auto& component : root.relative_path()) {
        const auto& name = component.native();
        if (name.empty() || name.back() == L'.' || name.back() == L' ' ||
            name.find(L':') != std::wstring::npos)
            return false;
        path /= component;
        if (!ordinary(path) || !fs::is_directory(path))
            return false;
    }
    return true;
}

bool independent(Path first, const Path& second) {
    for (; first.has_filename(); first = first.parent_path())
        if (fs::equivalent(first, second))
            return false;
    return true;
}

bool plainTree(const Path& root) {
    if (!localDirectory(root))
        return false;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!ordinary(entry.path()) ||
            (!entry.is_directory() && (!entry.is_regular_file() || entry.hard_link_count() != 1)))
            return false;
    }
    return true;
}

bool previewPackage(const Path& root) {
    if (!plainTree(root) || !absent(root / L"Data/preview.lock") ||
        (!absent(root / L"Data") && !fs::is_directory(root / L"Data")))
        return false;
    for (auto name : {L"nuclearboat.exe", L"SHA256SUMS", L"runtime/nuclearboat-preview.exe",
                      L"runtime/nuclearboat-proxy-guard.exe"})
        if (!fs::is_regular_file(root / name) || !fs::file_size(root / name))
            return false;
    return true;
}

std::string identity(const Path& path) {
    const auto raw = CreateFileW(
        path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Package identity unavailable");
    Handle handle(raw, CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(raw, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        throw std::runtime_error("Invalid package directory");
    return std::to_string(info.dwVolumeSerialNumber) + "-" + std::to_string(info.nFileIndexHigh) +
           "-" + std::to_string(info.nFileIndexLow);
}

Handle maintenanceLock(const Path& installed) {
    auto raw =
        CreateFileW(sibling(installed, L".maintenance.lock").c_str(), DELETE, 0, nullptr,
                    CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    return Handle(raw == INVALID_HANDLE_VALUE ? nullptr : raw, CloseHandle);
}

// 仅删除本轮创建或整包移交至隔离位置的目录。回调若换掉目录或引入重定向，保留现场。
bool discard(const Path& path, const std::string& expected) noexcept {
    try {
        if (!plainTree(path) || identity(path) != expected)
            return false;
        return fs::remove_all(path) != 0;
    } catch (...) {
        return false;
    }
}

struct Stage {
    Path path;
    std::string id;
    ~Stage() {
        if (!id.empty())
            discard(path, id);
    }
};

bool move(const Path& from, const Path& to) noexcept {
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
}

// 只在同一父目录内改名，不允许覆盖。第二步失败时立即归位，若外部占位则保留第一份完整包。
bool replace(const Path& current, const Path& retired, const Path& incoming) noexcept {
    if (!move(current, retired))
        return false;
    if (move(incoming, current))
        return true;
    move(retired, current);
    return false;
}

std::string packageId(const Path& root) {
    const auto data = root / L"Data";
    return identity(root) + "/" + (absent(data) ? "empty" : identity(data));
}

std::string pairId(const Path& current, const Path& backup) {
    return "nuclearboat-preview " + packageId(current) + " " + packageId(backup);
}

bool recordPair(const Path& root, const std::string& pair) {
    const auto raw = CreateFileW((root / relationship).c_str(), GENERIC_WRITE, 0, nullptr,
                                 CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return false;
    Handle marker(raw, CloseHandle);
    DWORD written{};
    return WriteFile(raw, pair.data(), DWORD(pair.size()), &written, nullptr) &&
           written == pair.size() && FlushFileBuffers(raw);
}

bool paired(const Path& current, const Path& backup) {
    const auto marker = current / relationship;
    if (!previewPackage(current) || !previewPackage(backup) || !absent(backup / relationship) ||
        !fs::is_regular_file(marker))
        return false;
    const auto expected = pairId(current, backup);
    if (fs::file_size(marker) != expected.size())
        return false;
    std::string found(expected.size(), '\0');
    return std::ifstream(marker, std::ios::binary).read(found.data(), found.size()) &&
           found == expected;
}
} // namespace

PortableMaintenance::PortableMaintenance(Path installed, std::function<LeaseProof()> inspect,
                                         std::function<bool(const Path&)> verify)
    : installed_(std::move(installed)), inspect_(std::move(inspect)), verify_(std::move(verify)) {
}

bool PortableMaintenance::upgrade(const Path& candidate, std::function<bool(const Path&)> migrate) {
    try {
        if (!inspect_ || !verify_ || !migrate || !localDirectory(installed_) ||
            !localDirectory(candidate) || !independent(installed_, candidate) ||
            !independent(candidate, installed_))
            return false;
        auto lock = maintenanceLock(installed_);
        const auto backup = sibling(installed_, L".rollback");
        if (!lock || inspect_() != LeaseProof::Safe || !absent(backup) ||
            !previewPackage(installed_) || !previewPackage(candidate) ||
            !absent(installed_ / relationship) || !absent(candidate / relationship) ||
            !absent(candidate / L"Data"))
            return false;
        const auto original = packageId(installed_);
        const auto source = identity(candidate);
        if (!verify_(installed_) || !verify_(candidate) || !previewPackage(installed_) ||
            !previewPackage(candidate) || original != packageId(installed_) ||
            source != identity(candidate))
            return false;
        Stage stage{sibling(installed_, L".upgrading"), {}};
        if (!fs::create_directory(stage.path))
            return false;
        stage.id = identity(stage.path);
        fs::copy(candidate, stage.path, fs::copy_options::recursive);
        const auto data = stage.path / L"Data";
        if (!fs::create_directory(data))
            return false;
        if (!absent(installed_ / L"Data"))
            fs::copy(installed_ / L"Data", data, fs::copy_options::recursive);
        if (!migrate(data) || !previewPackage(stage.path) || !fs::is_directory(data) ||
            stage.id != identity(stage.path) || !absent(stage.path / relationship))
            return false;
        const auto migrated = packageId(stage.path);
        if (!verify_(stage.path) || !previewPackage(stage.path) || !previewPackage(installed_) ||
            migrated != packageId(stage.path) || original != packageId(installed_) ||
            !recordPair(stage.path, pairId(stage.path, installed_)))
            return false;
        if (inspect_() != LeaseProof::Safe || !absent(backup) || !paired(stage.path, installed_) ||
            original != packageId(installed_) || migrated != packageId(stage.path))
            return false;
        if (!replace(installed_, backup, stage.path))
            return false;
        stage.id.clear();
        return true;
    } catch (...) {
        return false;
    }
}

bool PortableMaintenance::rollback() {
    try {
        if (!inspect_ || !verify_ || !localDirectory(installed_))
            return false;
        auto lock = maintenanceLock(installed_);
        const auto backup = sibling(installed_, L".rollback");
        const auto retired = sibling(installed_, L".retired");
        if (!lock || inspect_() != LeaseProof::Safe || !absent(retired) ||
            !paired(installed_, backup))
            return false;
        const auto current = identity(installed_);
        const auto pair = pairId(installed_, backup);
        if (!verify_(backup) || inspect_() != LeaseProof::Safe || !paired(installed_, backup) ||
            pair != pairId(installed_, backup) || !replace(installed_, retired, backup))
            return false;
        return discard(retired, current);
    } catch (...) {
        return false;
    }
}

bool PortableMaintenance::uninstall() {
    try {
        if (!inspect_ || !verify_ || !localDirectory(installed_))
            return false;
        auto lock = maintenanceLock(installed_);
        const auto backup = sibling(installed_, L".rollback");
        const auto retired = sibling(installed_, L".retired");
        if (!lock || inspect_() != LeaseProof::Safe || !absent(retired) ||
            !previewPackage(installed_))
            return false;
        const bool withBackup = !absent(backup);
        if (withBackup ? !paired(installed_, backup) : !absent(installed_ / relationship))
            return false;
        const auto current = identity(installed_);
        const auto original = packageId(installed_);
        const auto previous = withBackup ? identity(backup) : std::string{};
        if (!verify_(installed_) || (withBackup && !verify_(backup)) ||
            inspect_() != LeaseProof::Safe || !previewPackage(installed_) ||
            original != packageId(installed_) ||
            (withBackup ? !paired(installed_, backup) || previous != identity(backup)
                        : !absent(backup) || !absent(installed_ / relationship)))
            return false;
        if (!move(installed_, retired))
            return false;
        if (withBackup && !discard(backup, previous)) {
            move(retired, installed_);
            return false;
        }
        return discard(retired, current);
    } catch (...) {
        return false;
    }
}
} // namespace nuclearboat::bootstrap
