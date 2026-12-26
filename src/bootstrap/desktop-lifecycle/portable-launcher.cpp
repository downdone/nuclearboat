// M25 · D28.1、D28.2 Windows 便携预览入口。先核验完整运行目录，再启动唯一宿主。验证 U25-2、U25-5。
// 独立于 Qt 和守护入口。摘要用于核对包内一致性，不能替代发行签名。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <bcrypt.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
using FileLocks = std::vector<Handle>;
using Manifest = std::map<std::wstring, std::wstring>;
#ifdef NUCLEARBOAT_LIVE
constexpr auto preview = L"nuclearboat-desktop.exe";
constexpr auto requiredHost = L"runtime/nuclearboat-desktop.exe";
#else
constexpr auto preview = L"nuclearboat-preview.exe";
constexpr auto requiredHost = L"runtime/nuclearboat-preview.exe";
#endif
constexpr int invalidArguments = 2;
constexpr int invalidPackage = 3;
constexpr int launchFailed = 4;

fs::path packageRoot() {
    std::wstring path(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!size || size >= path.size())
        return {};
    path.resize(size);
    return fs::path(path).parent_path();
}

// 直接打开对象，禁止经链接跳出发布目录。已核验文件在子进程退出前不允许写入或替换。
HANDLE keepOpen(const fs::path& path, bool directory, FileLocks& locks) {
    const DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT |
                        (directory ? FILE_FLAG_BACKUP_SEMANTICS : FILE_FLAG_SEQUENTIAL_SCAN);
    // 仅要求属性访问不能建立目录共享约束。持有可列目录句柄且不共享删除，直至子进程退出。
    const DWORD access = directory ? FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES : GENERIC_READ;
    const auto raw =
        CreateFileW(path.c_str(), access, FILE_SHARE_READ | (directory ? FILE_SHARE_WRITE : 0),
                    nullptr, OPEN_EXISTING, flags, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return nullptr;
    Handle handle(raw, CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(raw, &info) || GetFileType(raw) != FILE_TYPE_DISK ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory)
        return nullptr;
    locks.push_back(std::move(handle));
    return raw;
}

bool addRecord(std::wstring_view line, Manifest& files) {
    if (line.size() <= 66 || line.substr(64, 2) != L"  " ||
        line.substr(0, 64).find_first_not_of(L"0123456789abcdef") != std::wstring_view::npos)
        return false;
    const auto name = line.substr(66);
    if (!name.starts_with(L"runtime/") || name.find_first_of(L"\\:\r") != std::wstring_view::npos)
        return false;
    // 清单只作为比对表，绝不把清单中的路径交给文件系统。
    return files.emplace(name, line.substr(0, 64)).second;
}

bool readManifest(HANDLE file, Manifest& files) {
    LARGE_INTEGER size{};
    if (!file || !GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > 1024 * 1024)
        return false;
    std::string bytes(std::size_t(size.QuadPart), '\0');
    DWORD read{};
    if (!ReadFile(file, bytes.data(), DWORD(bytes.size()), &read, nullptr) ||
        read != bytes.size() || bytes.find('\0') != std::string::npos)
        return false;
    std::wstring text(bytes.size(), L'\0');
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(),
                                          int(bytes.size()), text.data(), int(text.size()));
    if (!count)
        return false;
    std::wstring_view remaining(text.data(), count);
    while (!remaining.empty()) {
        const auto end = remaining.find(L'\n');
        auto line = remaining.substr(0, end);
        if (end != remaining.npos && line.ends_with(L'\r'))
            line.remove_suffix(1);
        if (!addRecord(line, files))
            return false;
        if (end == remaining.npos)
            break;
        remaining.remove_prefix(end + 1);
    }
    constexpr std::array required{requiredHost,
#ifdef NUCLEARBOAT_LIVE
                                  L"runtime/networkinformation/qnetworklistmanager.dll",
#endif
                                  L"runtime/nuclearboat-proxy-guard.exe",
                                  L"runtime/mihomo.exe",
                                  L"runtime/platforms/qwindows.dll",
                                  L"runtime/tls/qschannelbackend.dll",
                                  L"runtime/Qt6Core.dll",
                                  L"runtime/Qt6Widgets.dll",
                                  L"runtime/Qt6Gui.dll",
                                  L"runtime/Qt6Network.dll",
                                  L"runtime/Qt6Svg.dll",
                                  L"runtime/libgcc_s_seh-1.dll",
                                  L"runtime/libstdc++-6.dll",
                                  L"runtime/libwinpthread-1.dll",
                                  L"runtime/qt.conf"};
    return std::ranges::all_of(required, [&](auto name) { return files.contains(name); });
}

bool matchesDigest(BCRYPT_ALG_HANDLE algorithm, HANDLE file, std::wstring_view expected) {
    BCRYPT_HASH_HANDLE raw{};
    if (!file || BCryptCreateHash(algorithm, &raw, nullptr, 0, nullptr, 0, 0) < 0)
        return false;
    std::unique_ptr<void, decltype(&BCryptDestroyHash)> hash(raw, BCryptDestroyHash);
    std::array<UCHAR, 65536> block;
    for (;;) {
        DWORD count{};
        if (!ReadFile(file, block.data(), DWORD(block.size()), &count, nullptr))
            return false;
        if (!count)
            break;
        if (BCryptHashData(raw, block.data(), count, 0) < 0)
            return false;
    }
    std::array<UCHAR, 32> digest{};
    if (BCryptFinishHash(raw, digest.data(), ULONG(digest.size()), 0) < 0)
        return false;
    constexpr auto hex = L"0123456789abcdef";
    for (std::size_t i = 0; i < digest.size(); ++i) {
        if (expected[2 * i] != hex[digest[i] >> 4] || expected[2 * i + 1] != hex[digest[i] & 15])
            return false;
    }
    return true;
}

// M25 的维护锁位于包外，整目录换名期间仍存在。访问被拒绝或状态不明均不能启动宿主。
bool maintenanceIdle(const fs::path& root) {
    auto lock = root;
    lock += L".maintenance.lock";
    return GetFileAttributesW(lock.c_str()) == INVALID_FILE_ATTRIBUTES &&
           GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool verifyPackage(const fs::path& root, FileLocks& locks) {
    for (const auto& item : fs::directory_iterator(root))
        if (CompareStringOrdinal(item.path().extension().c_str(), -1, L".dll", -1, TRUE) ==
            CSTR_EQUAL)
            return false;
    Manifest files;
    if (!readManifest(keepOpen(root / L"SHA256SUMS", false, locks), files))
        return false;
    BCRYPT_ALG_HANDLE raw{};
    if (BCryptOpenAlgorithmProvider(&raw, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return false;
    const auto close = [](void* value) { BCryptCloseAlgorithmProvider(value, 0); };
    std::unique_ptr<void, decltype(close)> algorithm(raw, close);
    std::vector<fs::path> directories{root / L"runtime"};
    while (!directories.empty()) {
        auto directory = std::move(directories.back());
        directories.pop_back();
        if (!keepOpen(directory, true, locks))
            return false;
        for (const auto& item : fs::directory_iterator(directory)) {
            const auto attributes = GetFileAttributesW(item.path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES ||
                (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                return false;
            if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
                directories.push_back(item.path());
                continue;
            }
            const auto found = files.find(item.path().lexically_relative(root).generic_wstring());
            if (found == files.end() ||
                !matchesDigest(raw, keepOpen(item.path(), false, locks), found->second))
                return false;
            files.erase(found);
        }
    }
    return files.empty();
}

bool prepareEnvironment(const fs::path& runtime) {
    // 仅改变启动器将传给子进程的环境。保留系统语言、显示缩放等正常用户偏好。
    std::wstring system(32768, L'\0');
    const auto size = GetSystemDirectoryW(system.data(), UINT(system.size()));
    if (!size || size >= system.size())
        return false;
    system.resize(size);
    for (auto name : {L"QT_QPA_PLATFORM", L"QT_QPA_GENERIC_PLUGINS", L"QT_QPA_PLATFORMTHEME",
                      L"QT_STYLE_OVERRIDE", L"QT_OPENGL_DLL", L"QML_IMPORT_PATH",
                      L"QML2_IMPORT_PATH", L"QT_CONF_PATH"}) {
        if (!SetEnvironmentVariableW(name, nullptr) && GetLastError() != ERROR_ENVVAR_NOT_FOUND)
            return false;
    }
    return SetEnvironmentVariableW(L"PATH", system.c_str()) &&
           SetEnvironmentVariableW(L"QT_PLUGIN_PATH", runtime.c_str()) &&
           SetEnvironmentVariableW(L"QT_QPA_PLATFORM_PLUGIN_PATH",
                                   (runtime / L"platforms").c_str());
}

int startPreview(const fs::path& runtime, std::wstring_view option) {
    if (!prepareEnvironment(runtime))
        return launchFailed;
    const auto application = runtime / preview;
    std::wstring command = L"\"" + application.native() + L"\"";
    if (!option.empty()) {
        command += L' ';
        command += option;
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(application.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        runtime.c_str(), &startup, &process))
        return launchFailed;
    Handle child(process.hProcess, CloseHandle);
    CloseHandle(process.hThread);
    DWORD code{};
    if (WaitForSingleObject(child.get(), INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(child.get(), &code))
        return launchFailed;
    return int(code);
}
} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    int count{};
    auto** argv = CommandLineToArgvW(GetCommandLineW(), &count);
    std::unique_ptr<void, decltype(&LocalFree)> arguments(argv, LocalFree);
    if (!argv || count < 1 || count > 2)
        return invalidArguments;
    const std::wstring_view option = count == 2 ? argv[1] : L"";
#ifdef NUCLEARBOAT_LIVE
    if (count == 2 && option != L"--verify")
        return launchFailed;
#endif
    if (count == 2 && option != L"--verify" && option != L"--capture-zh" &&
        option != L"--capture-en" && option != L"--reopen-zh" && option != L"--reopen-en")
        return invalidArguments;
    try {
        FileLocks locks;
        const auto root = packageRoot();
        const bool verifyOnly = option == L"--verify";
        if (SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32) && SetDllDirectoryW(L"") &&
            root.is_absolute() && root.has_filename() &&
            keepOpen(root.parent_path(), true, locks) && keepOpen(root, true, locks) &&
            (verifyOnly || maintenanceIdle(root)) && verifyPackage(root, locks)) {
            if (verifyOnly)
                return 0;
            if (maintenanceIdle(root))
                return startPreview(root / L"runtime", option);
        }
    } catch (...) {
        // 文件读取、路径或分配失败一律阻止启动，不回显本机路径。
    }
    if (count == 1)
        MessageBoxW(nullptr,
                    L"预览包缺失或已损坏，请重新解压。\n"
                    L"The package is incomplete or damaged. Extract it again.",
                    L"nuclearboat", MB_OK | MB_ICONWARNING);
    return invalidPackage;
}
