// M21 · D05.0，独占当前用户的数据目录锁。只有明确的文件不存在允许离线宿主继续。
// 验证　system-proxy-lease.unit-tests.cpp 和 B13。原生句柄与路径不进入应用层。
#include "startup-lease-inspection.hpp"
#include "protected-journal.hpp"
#include "system-proxy-lease.hpp"

#define WIN32_LEAN_AND_MEAN
#include <shlobj.h>
#include <windows.h>

namespace nuclearboat::sdk::adapters {
std::filesystem::path currentUserDataRoot() {
    PWSTR raw = nullptr;
    const auto result = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &raw);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> directory(raw, CoTaskMemFree);
    if (FAILED(result) || !directory || !*directory)
        return {};
    const std::filesystem::path root(directory.get());
    if (!root.is_absolute())
        return {};
    return root / L"nuclearboat";
}

struct StartupLeaseInspection::Ownership {
    HANDLE lock = INVALID_HANDLE_VALUE;
    bool occupied{};
    ConnectionSettings* settings{};
    PreviousServiceEnded ended;
    std::filesystem::path record;
    ~Ownership() {
        if (lock != INVALID_HANDLE_VALUE)
            CloseHandle(lock);
    }
};

StartupLeaseInspection::StartupLeaseInspection(const std::filesystem::path& root)
    : ownership_(std::make_unique<Ownership>()) {
    if (!root.is_absolute())
        return;
    std::error_code error;
    std::filesystem::create_directories(root, error);
    if (error)
        return;
    const DWORD attributes = GetFileAttributesW(root.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return;
    ownership_->record = root / L"proxy-lease.record";
    // 使用排他打开而非检查锁文件是否存在。崩溃后由操作系统关闭句柄，无需删除遗留文件。
    const auto lockPath = root / L"desktop.lock";
    const HANDLE handle =
        CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        ownership_->occupied = GetLastError() == ERROR_SHARING_VIOLATION;
        return;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nNumberOfLinks != 1) {
        CloseHandle(handle);
        return;
    }
    ownership_->lock = handle;
}

StartupLeaseInspection::StartupLeaseInspection(const std::filesystem::path& root,
                                               ConnectionSettings& settings,
                                               PreviousServiceEnded ended)
    : StartupLeaseInspection(root) {
    ownership_->settings = &settings;
    ownership_->ended = std::move(ended);
}

bool StartupLeaseInspection::reconcilePrevious() {
    if (!*this)
        return false;
    if (!ownership_->settings || !ownership_->ended)
        return inspectLease().settled;
    ProtectedJournal journal(ownership_->record.parent_path());
    auto slot = journal.holdWatchSlot();
    if (!slot || !journal.lock())
        return false;
    std::optional<RecoveryRecord> previous;
    const auto read = journal.load(previous);
    journal.unlock();
    if (!read || !previous)
        return read;
    const auto id = previous->binding;
    LeaseTransaction lease(journal, *ownership_->settings, nullptr);
    const auto result = lease.restore(id);
    if (!result.settled || result.reference != application::EndpointReference::Absent ||
        !ownership_->ended(id) || lease.inspectReturn(id) != result)
        return false;
    // 旧守护不再持有监视资格，旧内核也已退出，才可在同一绑定下清理。
    if (!journal.lock())
        return false;
    std::optional<RecoveryRecord> final;
    if (!journal.load(final) || !final || final->binding != id ||
        final->phase != LeasePhase::Settled)
        return false;
    const auto current = ownership_->settings->read();
    if (!current || referenceToService(*current, id) != application::EndpointReference::Absent)
        return false;
    final->watchReleaseAllowed = true;
    return journal.save(*final) && journal.clearFinished(id);
}

StartupLeaseInspection::~StartupLeaseInspection() = default;

StartupLeaseInspection::operator bool() const noexcept {
    return ownership_->lock != INVALID_HANDLE_VALUE;
}

bool StartupLeaseInspection::busy() const noexcept {
    return ownership_->occupied;
}

application::LeaseFacts StartupLeaseInspection::inspectLease() const noexcept {
    if (!*this)
        return {};
    // 记录存在时不能凭文件大小或内容猜测已归还。保护记录解析与实际对账由后续恢复阶段负责。
    if (GetFileAttributesW(ownership_->record.c_str()) != INVALID_FILE_ATTRIBUTES ||
        GetLastError() != ERROR_FILE_NOT_FOUND)
        return {};
    RecoveryEvidence empty{LeasePhase::NoRecord, SettingsMatch::Unknown,
                           application::EndpointReference::Absent, false, true};
    return SystemProxyInspection(empty).inspectLease();
}
application::LeaseFacts ReadOnlyControlLease::inspectLease() const noexcept {
    auto facts = prior_.inspectLease();
    if (facts.settled && facts.guardStopped &&
        facts.endpointReference == application::EndpointReference::Absent)
        facts.neverApplied = true;
    return facts;
}
} // namespace nuclearboat::sdk::adapters
