// M21 · 宿主与守护私有 v1 握手。验证 B13、U21，子进程不借用 UI 线程或业务库。
// 锁内不等进程，宿主存活时仅允许读取结束标记。宿主死亡后最多尝试一次实际归还。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "guard-watch.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <vector>
#include <windows.h>

namespace nuclearboat::sdk::adapters {
using namespace application;
namespace {
struct Handle {
    HANDLE value{};
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle&) = delete;
    void close() {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
        value = nullptr;
    }
    ~Handle() { close(); }
};
struct Lock {
    ProtectedJournal& journal;
    bool held;
    explicit Lock(ProtectedJournal& j) : journal(j), held(j.lock()) {}
    Lock(const Lock&) = delete;
    ~Lock() {
        if (held)
            journal.unlock();
    }
};
enum Kind : std::uint64_t { WatchLease = 1, LeaseWatchReady, EndLeaseWatch, LeaseWatchEnded };
struct Message {
    std::uint64_t version{1}, kind{}, lease{}, generation{}, watch{}, host{}, signal{};
};
static_assert(sizeof(Message) == 56);
Message message(Kind kind, LeaseBinding id) {
    return {1, kind, id.leaseId, id.generation, id.watchId};
}
bool matches(const Message& value, Kind kind, LeaseBinding id) {
    return value.version == 1 && value.kind == kind && value.lease == id.leaseId &&
           value.generation == id.generation && value.watch == id.watchId;
}
bool sendMessage(HANDLE pipe, Message input) {
    DWORD count{};
    return pipe && WriteFile(pipe, &input, sizeof(input), &count, nullptr) &&
           count == sizeof(input);
}
bool receive(HANDLE pipe, Message& output, DWORD timeout) {
    const auto start = GetTickCount64();
    while (pipe && GetFileType(pipe) == FILE_TYPE_PIPE) {
        DWORD ready{}, count{};
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &ready, nullptr))
            return false;
        if (ready >= sizeof(output))
            return ReadFile(pipe, &output, sizeof(output), &count, nullptr) &&
                   count == sizeof(output);
        if (GetTickCount64() - start >= timeout)
            break;
        Sleep(10);
    }
    return false;
}
bool allowed(ProtectedJournal& journal, LeaseBinding id) {
    Lock lock(journal);
    std::optional<RecoveryRecord> record;
    return lock.held && journal.load(record) && record && record->binding == id &&
           record->phase == LeasePhase::Settled && record->watchReleaseAllowed;
}
struct Attributes {
    LPPROC_THREAD_ATTRIBUTE_LIST value{};
    ~Attributes() {
        if (value)
            DeleteProcThreadAttributeList(value);
    }
};
} // namespace
struct GuardWatch::State {
    ProtectedJournal& journal;
    std::filesystem::path executable, directory;
    LeaseBinding binding{};
    Handle process, requests, responses, signal;
    bool ready{}, finished{};
    State(ProtectedJournal& records, std::filesystem::path exe, std::filesystem::path dir)
        : journal(records), executable(std::move(exe)), directory(std::move(dir)) {}
};
GuardWatch::GuardWatch(ProtectedJournal& journal, std::filesystem::path executable,
                       std::filesystem::path directory)
    : state_(std::make_unique<State>(journal, std::move(executable), std::move(directory))) {
}
GuardWatch::~GuardWatch() {
    disconnect();
}
bool GuardWatch::running() const noexcept {
    return state_->process.value && WaitForSingleObject(state_->process.value, 0) == WAIT_TIMEOUT;
}
bool GuardWatch::alive(LeaseBinding binding) const noexcept {
    DWORD pending{};
    return state_->ready && binding == state_->binding && running() && state_->requests.value &&
           state_->responses.value &&
           PeekNamedPipe(state_->responses.value, nullptr, 0, nullptr, &pending, nullptr);
}
void GuardWatch::disconnect() noexcept {
    state_->requests.close();
    state_->responses.close();
    if (state_->signal.value)
        SetEvent(state_->signal.value);
}
bool GuardWatch::prepare(LeaseBinding binding) {
    auto& s = *state_;
    if (!binding.valid() || s.binding.valid() || !s.executable.is_absolute() ||
        !s.directory.is_absolute())
        return false;
    s.binding = binding;
    Handle childInput, childOutput, parent;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    s.signal.value = CreateEventW(&sa, FALSE, FALSE, nullptr);
    const auto self = GetCurrentProcess();
    if (!s.signal.value ||
        !DuplicateHandle(self, self, self, &parent.value, SYNCHRONIZE, TRUE, 0) ||
        !CreatePipe(&childInput.value, &s.requests.value, &sa, 1024) ||
        !CreatePipe(&s.responses.value, &childOutput.value, &sa, 1024) ||
        !SetHandleInformation(s.requests.value, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(s.responses.value, HANDLE_FLAG_INHERIT, 0))
        return false;
    SIZE_T size{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if (!size)
        return false;
    std::vector<BYTE> memory(size);
    Attributes attr;
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size))
        return false;
    attr.value = list;
    std::array<HANDLE, 4> allowedHandles{childInput.value, childOutput.value, parent.value,
                                         s.signal.value};
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   allowedHandles.data(), sizeof(allowedHandles), nullptr, nullptr))
        return false;
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = childInput.value;
    startup.StartupInfo.hStdOutput = childOutput.value;
    startup.StartupInfo.hStdError = childOutput.value;
    startup.lpAttributeList = list;
    std::wstring command = L"\"" + s.executable.native() + L"\" --watch";
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(s.executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                        s.directory.c_str(), &startup.StartupInfo, &pi))
        return false;
    CloseHandle(pi.hThread);
    s.process.value = pi.hProcess;
    childInput.close();
    childOutput.close();
    Message request = message(WatchLease, binding), reply;
    request.host = reinterpret_cast<std::uintptr_t>(parent.value);
    request.signal = reinterpret_cast<std::uintptr_t>(s.signal.value);
    s.ready = sendMessage(s.requests.value, request) && receive(s.responses.value, reply, 4000) &&
              matches(reply, LeaseWatchReady, binding);
    return alive(binding);
}
bool GuardWatch::finish(ServiceStopped stopped, ConnectionSettings& settings) {
    auto& s = *state_;
    const auto id = stopped.binding();
    if (id != s.binding)
        return false;
    if (s.finished)
        return true;
    {
        Lock lock(s.journal);
        std::optional<RecoveryRecord> record;
        if (!lock.held || !s.journal.load(record) || !record || record->binding != id ||
            record->phase != LeasePhase::Settled)
            return false;
        auto actual = settings.read();
        if (!actual || referenceToService(*actual, id) != EndpointReference::Absent)
            return false;
        if (!record->watchReleaseAllowed) {
            record->watchReleaseAllowed = true;
            if (!s.journal.save(*record))
                return false;
        }
    }
    if (s.process.value && running()) {
        const bool sent = sendMessage(s.requests.value, message(EndLeaseWatch, id));
        SetEvent(s.signal.value);
        if (sent) {
            Message reply;
            if (receive(s.responses.value, reply, 1000) && !matches(reply, LeaseWatchEnded, id))
                return false;
        }
    }
    if (s.process.value && WaitForSingleObject(s.process.value, 4000) != WAIT_OBJECT_0)
        return false;
    Lock lock(s.journal);
    if (!lock.held || !s.journal.clearFinished(id))
        return false;
    s.finished = true;
    return true;
}
int observeHost(ProtectedJournal& journal, ConnectionSettings& settings) {
    auto input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    Message request;
    if (!receive(input, request, 4000) || !request.host || !request.signal)
        return 2;
    Handle host(reinterpret_cast<HANDLE>(request.host)),
        signal(reinterpret_cast<HANDLE>(request.signal));
    auto slot = journal.holdWatchSlot();
    if (!slot)
        return 3;
    LeaseBinding id;
    {
        Lock lock(journal);
        std::optional<RecoveryRecord> record;
        if (!lock.held || !journal.load(record) || !record ||
            record->phase != LeasePhase::Prepared ||
            !matches(request, WatchLease, record->binding) ||
            WaitForSingleObject(host.value, 0) != WAIT_TIMEOUT ||
            WaitForSingleObject(signal.value, 0) != WAIT_TIMEOUT)
            return 3;
        id = record->binding;
    }
    if (!sendMessage(output, message(LeaseWatchReady, id)))
        return 4;
    const HANDLE waits[]{host.value, signal.value};
    DWORD delay = INFINITE;
    for (;;) {
        auto status = WaitForMultipleObjects(2, waits, FALSE, delay);
        if (status == WAIT_OBJECT_0) {
            if (allowed(journal, id))
                return 0;
            LeaseTransaction recovery(journal, settings, nullptr);
            auto result = recovery.restore(id);
            return result.settled && result.reference == EndpointReference::Absent ? 0 : 5;
        }
        if (status != WAIT_OBJECT_0 + 1 && status != WAIT_TIMEOUT)
            return 6;
        Message end;
        const bool received = receive(input, end, 0);
        if (received && !matches(end, EndLeaseWatch, id))
            continue;
        if (allowed(journal, id)) {
            (void)sendMessage(output, message(LeaseWatchEnded, id));
            return 0;
        }
        delay = delay == INFINITE ? 100 : (std::min)(delay * 2, 2000UL);
    }
}
} // namespace nuclearboat::sdk::adapters
