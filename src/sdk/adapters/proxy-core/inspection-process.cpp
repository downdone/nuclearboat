// M20 · 用绝对路径和创建属性启动锁定副本。服务只允许指定的回环控制和 HTTP 入口。
// 验证　U20-1、U20-6、B07、B13。输出只在有限内存中识别就绪信号，不写日志。
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <iphlpapi.h>
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include "controller-channel.hpp"
#include "inspection-process.hpp"
#include "pinned-core.hpp"
#include <thread>
#include <type_traits>

#include <QCryptographicHash>
#include <algorithm>
#include <array>
#include <chrono>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nuclearboat::sdk::adapters::inspection {
using namespace application;
namespace {
using Purpose = InspectionPurpose;
using Result = InspectionResult;
// 不接受原始订阅。-t 和隔离启动共用这一份只含拒绝规则的不可变候选。
constexpr std::string_view candidate = R"json({
"allow-lan":false,"port":0,"socks-port":0,"mixed-port":0,"redir-port":0,"tproxy-port":0,
"geo-auto-update":false,"mode":"rule","log-level":"info","tun":{"enable":false},
"dns":{"enable":false},"profile":{"store-selected":false},"rules":["MATCH,REJECT"]
})json";
constexpr DWORD pipeBytes = 8192;
// 500 个成员及转义后的认证字段。只按候选实际大小扩展输入，输出仍受原限额约束。
constexpr DWORD maxPlanBytes = 1024 * 1024;
static_assert(candidate.size() > 0 && candidate.size() < pipeBytes);

struct Handle {
    HANDLE value{};
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { close(); }
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
    void close() noexcept {
        if (*this)
            CloseHandle(value);
        value = nullptr;
    }
};

bool verified(Handle& file, const std::filesystem::path& path) {
    if (!path.is_absolute())
        return false;
    file.value = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (!file)
        return false;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.value, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return false;
    QCryptographicHash digest(QCryptographicHash::Sha256);
    std::array<char, 65536> buffer;
    for (;;) {
        DWORD count{};
        if (!ReadFile(file.value, buffer.data(), buffer.size(), &count, nullptr))
            return false;
        if (!count)
            break;
        digest.addData(QByteArrayView(buffer.data(), count));
    }
    return digest.result().toHex() == pinned::sha256;
}

struct Attributes {
    std::vector<unsigned char> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST value{};
    ~Attributes() {
        if (value)
            DeleteProcThreadAttributeList(value);
    }
    bool initialize(std::array<HANDLE, 3>& pipes, HANDLE& job) {
        SIZE_T size{};
        InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
        if (!size)
            return false;
        storage.resize(size);
        auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(list, 2, 0, &size))
            return false;
        value = list;
        return UpdateProcThreadAttribute(value, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pipes.data(),
                                         sizeof(pipes), nullptr, nullptr) &&
               UpdateProcThreadAttribute(value, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job,
                                         sizeof(job), nullptr, nullptr);
    }
};

bool makePipe(Handle& parent, Handle& child, bool input, DWORD bytes = pipeBytes) {
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    return CreatePipe(input ? &child.value : &parent.value, input ? &parent.value : &child.value,
                      &security, bytes) &&
           SetHandleInformation(parent.value, HANDLE_FLAG_INHERIT, 0);
}

std::wstring environment(const std::wstring& root) {
    std::array<wchar_t, MAX_PATH + 1> system{};
    const auto length = GetSystemWindowsDirectoryW(system.data(), system.size());
    if (!length || length >= system.size())
        return {};
    std::wstring block;
    for (const auto* name :
         {L"APPDATA=", L"LOCALAPPDATA=", L"SystemRoot=", L"TEMP=", L"TMP=", L"USERPROFILE="}) {
        block += name;
        if (std::wstring_view(name) == L"SystemRoot=")
            block += system.data();
        else
            block += root;
        block.push_back(0);
    }
    // std::wstring 末尾的隐式 NUL 构成环境块的第二个终止符。
    return block;
}

// 两个通道轮流非阻塞排空。限制单轮读取量，持续输出不能推迟超时检查。
void drain(HANDLE pipe, std::string& tail) {
    std::array<char, 4096> buffer;
    for (int i = 0; i < 16; ++i) {
        DWORD bytes{}, count{};
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &bytes, nullptr) || !bytes)
            break;
        if (!ReadFile(pipe, buffer.data(), (std::min)(bytes, DWORD(buffer.size())), &count,
                      nullptr) ||
            !count)
            break;
        tail.append(buffer.data(), count);
        if (tail.size() > 16384)
            tail.erase(0, tail.size() - 16384);
    }
}

template <class Table, class Read>
bool verifyRows(DWORD pid, Read read, InspectionMetrics& observation, unsigned tableIndex,
                std::uint16_t allowedPort, std::uint16_t httpPort = 0) {
    observation.endpointTable = tableIndex;
    DWORD size{};
    observation.queryError = read(nullptr, &size);
    if (observation.queryError != ERROR_INSUFFICIENT_BUFFER || !size)
        return false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::vector<unsigned char> bytes(size);
        const auto status = read(bytes.data(), &size);
        observation.queryError = status;
        if (status == ERROR_INSUFFICIENT_BUFFER)
            continue;
        if (status != NO_ERROR)
            return false;
        bool foundHttp = false;
        const auto* table = reinterpret_cast<const Table*>(bytes.data());
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const auto& row = table->table[i];
            // 把同端口通配地址、其他 PID、第二条自有监听也视为归属冲突。
            if constexpr (std::is_same_v<Table, MIB_TCPTABLE_OWNER_PID>) {
                const auto raw = row.dwLocalPort;
                const auto port = std::uint16_t(((raw & 255u) << 8) | ((raw >> 8) & 255u));
                if (httpPort && httpPort == port &&
                    (row.dwLocalAddr == 0x0100007fu || !row.dwLocalAddr)) {
                    if (row.dwOwningPid != pid || !row.dwLocalAddr || foundHttp ||
                        httpPort == allowedPort)
                        return false;
                    foundHttp = true;
                    continue;
                }
                if (allowedPort && allowedPort == port &&
                    (row.dwLocalAddr == 0x0100007fu || !row.dwLocalAddr)) {
                    if (row.dwOwningPid != pid || !row.dwLocalAddr || observation.ownEndpoint)
                        return false;
                    observation.ownEndpoint = true;
                    continue;
                }
            }
            if (pid && row.dwOwningPid == pid) {
                observation.ownEndpoint = true;
                return false;
            }
        }
        return !httpPort || foundHttp;
    }
    return false;
}
} // namespace

bool validVersion(std::string_view output) {
    constexpr std::string_view signature = pinned::signature;
    if (!output.starts_with(signature) || output.size() <= signature.size() ||
        output[signature.size()] != ' ')
        return false;
    const auto newline = output.find('\n');
    if (newline == std::string_view::npos)
        return false;
    output.remove_prefix(newline + 1);
    return output == std::string("Use tags: ") + pinned::tag + "\n";
}

bool restrictedEnvironment(std::wstring_view block) {
    for (const auto* name :
         {L"APPDATA=", L"LOCALAPPDATA=", L"SystemRoot=", L"TEMP=", L"TMP=", L"USERPROFILE="}) {
        const auto end = block.find(L'\0');
        if (end == std::wstring_view::npos || !block.starts_with(name) ||
            end <= std::wstring_view(name).size())
            return false;
        block.remove_prefix(end + 1);
    }
    return block.empty();
}

static bool checkTables(DWORD pid, InspectionMetrics& report, std::uint16_t port = 0,
                        std::uint16_t httpPort = 0) noexcept {
    report.ownEndpoint = false;
    try {
        report.queryError = ERROR_GEN_FAILURE;
        auto tcp = [](ULONG family) {
            return [family](void* data, DWORD* length) {
                return GetExtendedTcpTable(data, length, FALSE, family,
                                           TCP_TABLE_OWNER_PID_LISTENER, 0);
            };
        };
        auto udp = [](ULONG family) {
            return [family](void* data, DWORD* length) {
                return GetExtendedUdpTable(data, length, FALSE, family, UDP_TABLE_OWNER_PID, 0);
            };
        };
        return verifyRows<MIB_TCPTABLE_OWNER_PID>(pid, tcp(AF_INET), report, 1, port, httpPort) &&
               verifyRows<MIB_TCP6TABLE_OWNER_PID>(pid, tcp(AF_INET6), report, 2, port) &&
               verifyRows<MIB_UDPTABLE_OWNER_PID>(pid, udp(AF_INET), report, 3, port) &&
               verifyRows<MIB_UDP6TABLE_OWNER_PID>(pid, udp(AF_INET6), report, 4, port) &&
               (!port || report.ownEndpoint);
    } catch (...) {
        report.queryError = ERROR_GEN_FAILURE;
        return false;
    }
}

struct Process::Handles {
    Handle job, process, output, errors;
    DWORD pid{};
    InspectionMetrics observation;
    std::jthread reader;
};
Process::Process() : handles_(std::make_unique<Handles>()) {
}
Process::~Process() = default;
bool verifyImage(const std::filesystem::path& image) {
    Handle file;
    return verified(file, image);
}
bool Process::active() const noexcept {
    return static_cast<bool>(handles_->process);
}
void Process::report(InspectionMetrics& metrics) const noexcept {
    metrics.endpointTable = handles_->observation.endpointTable;
    metrics.queryError = handles_->observation.queryError;
    metrics.ownEndpoint = handles_->observation.ownEndpoint;
}
bool Process::noListeners() const noexcept {
    if (!active())
        return false;
    if (WaitForSingleObject(handles_->process.value, 0) == WAIT_OBJECT_0)
        return true;
    return checkTables(handles_->pid, handles_->observation);
}

bool Process::ownsController(std::uint16_t port, std::uint16_t httpPort) const noexcept {
    return port && active() && WaitForSingleObject(handles_->process.value, 0) == WAIT_TIMEOUT &&
           checkTables(handles_->pid, handles_->observation, port, httpPort) &&
           WaitForSingleObject(handles_->process.value, 0) == WAIT_TIMEOUT;
}
std::function<bool()> Process::controllerVerifier(std::uint16_t port,
                                                  std::uint16_t httpPort) const {
    if (!active() || !port)
        return {};
    auto lifetime = std::make_shared<Handle>();
    if (!DuplicateHandle(GetCurrentProcess(), handles_->process.value, GetCurrentProcess(),
                         &lifetime->value, SYNCHRONIZE, FALSE, 0))
        return {};
    return [lifetime, pid = handles_->pid, port, httpPort] {
        // 不与控制线程共享诊断计数。进程在查表期间终止时，后一次检查拦住 PID 复用。
        InspectionMetrics observation{};
        return WaitForSingleObject(lifetime->value, 0) == WAIT_TIMEOUT &&
               checkTables(pid, observation, port, httpPort) &&
               WaitForSingleObject(lifetime->value, 0) == WAIT_TIMEOUT;
    };
}

bool Process::reclaim(std::uint16_t port, std::uint16_t httpPort) noexcept {
    if (!active())
        return false;
    auto process = handles_->process.value;
    if (WaitForSingleObject(process, 0) != WAIT_OBJECT_0) {
        if (!(port ? ownsController(port, httpPort) : noListeners()))
            return false;
        if (!TerminateProcess(process, 0) && WaitForSingleObject(process, 0) != WAIT_OBJECT_0)
            return false;
    }
    if (WaitForSingleObject(process, 3000) != WAIT_OBJECT_0)
        return false;
    handles_->process.close();
    return true;
}

InspectionResult Process::run(const std::filesystem::path& root, Purpose purpose,
                              InspectionMetrics& metrics, std::string_view boundCandidate,
                              std::uint16_t* controller, std::uint16_t httpPort,
                              const EmbeddedRootsOnly* loopbackTest) {
    const auto payload = boundCandidate.empty() ? candidate : boundCandidate;
    if (payload.empty() || payload.size() >= maxPlanBytes)
        return Result::Rejected;
    if (controller && (purpose != Purpose::IsolatedStartup || boundCandidate.empty()))
        return Result::WrongOrder;
    // 无法查明自有进程监听时提前拒绝，不能先启动再发现无法证明可回收。
    if (!checkTables(0, handles_->observation))
        return Result::PendingRecovery;
    auto path = std::filesystem::path(pinned::executable);
    // 便携入口必须使用同目录内核，缺件或摘要错误均不可回退到开发机。
    std::array<wchar_t, 32768> imagePath{};
    const auto length =
        GetModuleFileNameW(nullptr, imagePath.data(), static_cast<DWORD>(imagePath.size()));
    if (!length || length >= imagePath.size())
        return Result::InvalidImage;
    const std::filesystem::path host(imagePath.data());
    if (_wcsicmp(host.filename().c_str(), L"nuclearboat-desktop.exe") == 0)
        path = host.parent_path() / L"mihomo.exe";
    path.make_preferred();
    Handle image;
    if (!verified(image, path))
        return Result::InvalidImage;
    const auto attributes = GetFileAttributesW(root.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return Result::InvalidDirectory;
    auto env = environment(root.native());
    metrics.environmentRestricted = restrictedEnvironment(env);
    if (!metrics.environmentRestricted)
        return Result::CreationFailed;
    if (loopbackTest) {
        if (!controller || !httpPort || purpose != Purpose::IsolatedStartup)
            return Result::WrongOrder;
        // Windows 的系统链构建可能先等待缺失的签发机构。专用回环进程只用锁定内核
        // 的内置根和测试候选显式附加的根，仍校验证书和主机。按字母序插入，含 NUL。
        constexpr wchar_t setting[] = L"DISABLE_SYSTEM_CA=1";
        env.insert(env.find(L'\0') + 1, setting, std::size(setting));
    }
    auto& handles = *handles_;
    handles.job.value = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    if (!handles.job ||
        !SetInformationJobObject(handles.job.value, JobObjectExtendedLimitInformation, &limits,
                                 sizeof(limits)))
        return Result::CreationFailed;
    Handle input, childInput, childOutput, childErrors;
    if (!makePipe(input, childInput, true, static_cast<DWORD>(payload.size() + 1)) ||
        !makePipe(handles.output, childOutput, false) ||
        !makePipe(handles.errors, childErrors, false))
        return Result::CreationFailed;
    std::array<HANDLE, 3> pipes{childInput.value, childOutput.value, childErrors.value};
    Attributes list;
    if (!list.initialize(pipes, handles.job.value))
        return Result::CreationFailed;
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = pipes[0];
    startup.StartupInfo.hStdOutput = pipes[1];
    startup.StartupInfo.hStdError = pipes[2];
    startup.lpAttributeList = list.value;
    PROCESS_INFORMATION info{};
    // -d . 固定指向本次显式传入的工作目录，不拼入用户路径，也不调用命令解释器。
    std::wstring command = L"\"" + path.native() + L"\" ";
    command += purpose == Purpose::Version     ? L"-v"
               : purpose == Purpose::Preflight ? L"-t -d . -f -"
                                               : L"-d . -f -";
    if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW |
                            EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED,
                        env.data(), root.c_str(), &startup.StartupInfo, &info))
        return Result::CreationFailed;
    ++metrics.created;
    handles.process.value = info.hProcess;
    handles.pid = info.dwProcessId;
    Handle thread;
    thread.value = info.hThread;
    childInput.close();
    childOutput.close();
    childErrors.close();
    BOOL managed = FALSE;
    if (!IsProcessInJob(info.hProcess, handles.job.value, &managed) || !managed)
        return Result::CreationFailed;
    ++metrics.inJob;
    metrics.inheritedHandles = static_cast<unsigned>(pipes.size());
    DWORD written{};
    // 配置严格小于本进程创建的空管道容量，子进程恢复前即可写完并封闭输入。
    if (purpose != Purpose::Version &&
        (!WriteFile(input.value, payload.data(), static_cast<DWORD>(payload.size()), &written,
                    nullptr) ||
         written != payload.size()))
        return Result::CreationFailed;
    input.close();
    metrics.standardInputClosed = true;
    if (ResumeThread(thread.value) == DWORD(-1))
        return Result::CreationFailed;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    std::string output, errors;
    do {
        const auto exit = WaitForSingleObject(info.hProcess, 10);
        drain(handles.output.value, output);
        drain(handles.errors.value, errors);
        if (exit == WAIT_OBJECT_0) {
            DWORD code{};
            const auto known = GetExitCodeProcess(info.hProcess, &code);
            handles.process.close();
            ++metrics.reclaimed;
            if (!known || code != 0)
                return Result::Rejected;
            if (purpose == Purpose::Version)
                return validVersion(output) ? Result::Passed : Result::InvalidOutput;
            return purpose == Purpose::Preflight ? Result::Passed : Result::InvalidOutput;
        }
        if (exit == WAIT_FAILED)
            return Result::CreationFailed;
        if (controller) {
            const auto port = control::advertisedPort(output).value_or(
                control::advertisedPort(errors).value_or(0));
            if (!port)
                continue;
            // 控制与 HTTP 的监听先后顺序不固定。任何日志都不足以证明归属。
            *controller = port;
            if (!ownsController(port, httpPort)) {
                if (httpPort && ownsController(port) &&
                    (output.find("Start HTTP server error:") != output.npos ||
                     errors.find("Start HTTP server error:") != errors.npos))
                    return Result::PortInUse;
                if (httpPort)
                    continue;
                return Result::InvalidOutput;
            }
            handles.reader = std::jthread(
                [out = handles.output.value, err = handles.errors.value](std::stop_token stop) {
                    std::string buffer;
                    while (!stop.stop_requested()) {
                        drain(out, buffer);
                        drain(err, buffer);
                        buffer.clear();
                        Sleep(20);
                    }
                });
            return Result::Passed;
        }
        if (purpose == Purpose::IsolatedStartup &&
            (output.find("Initial configuration complete") != std::string::npos ||
             errors.find("Initial configuration complete") != std::string::npos)) {
            metrics.parsedConfiguration = true;
            // 启动日志并非可用凭据。短时样例只确认解析完毕、仍存活且未持有入口。
            if (noListeners() && WaitForSingleObject(info.hProcess, 0) == WAIT_TIMEOUT)
                return Result::Passed;
        }
    } while (std::chrono::steady_clock::now() < deadline);
    return Result::TimedOut;
}
} // namespace nuclearboat::sdk::adapters::inspection
