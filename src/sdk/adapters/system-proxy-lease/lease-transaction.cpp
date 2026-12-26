// M21 · 写前持久化、锁内复核与写后完整观察。验证 U21、B07、B09。
// 外部改写后永久撤销还原权限。只有完整匹配本次值时才可能写回原设置。
#include "lease-transaction.hpp"
#include <algorithm>
#include <cwctype>
#include <string_view>

namespace nuclearboat::sdk::adapters {
using namespace application;
namespace {
class Lock final {
public:
    explicit Lock(RecoveryJournal& records) : records_(records), locked_(records_.lock()) {}
    ~Lock() {
        if (locked_)
            records_.unlock();
    }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    explicit operator bool() const { return locked_; }

private:
    RecoveryJournal& records_;
    bool locked_;
};
DefaultConnection planned(LeaseBinding binding, const DefaultConnection& original) {
    // 默认连接只保留本地直连标志和 HTTP 代理，自动检测位在完整归还时恢复。
    return {3, L"127.0.0.1:" + std::to_wstring(binding.httpPort), original.bypass, {}};
}
bool eligible(const DefaultConnection& value, LeaseBinding binding) {
    return !(value.flags & ~9u) && value.autoConfigUrl.empty() && value.address.empty() &&
           referenceToService(value, binding) == EndpointReference::Absent;
}
bool valid(const RecoveryRecord& record, LeaseBinding binding) {
    return binding.valid() && record.binding == binding && eligible(record.original, binding) &&
           record.planned == planned(binding, record.original) &&
           (record.phase == LeasePhase::Prepared || record.phase == LeasePhase::Applying ||
            record.phase == LeasePhase::Held || record.phase == LeasePhase::Restoring ||
            record.phase == LeasePhase::Settled);
}
bool mixedWrite(const DefaultConnection& current, const RecoveryRecord& record) {
    // 一部分字段仍为原值，另一部分已是目标值时，无法证明是第三方写入。
    return (current.flags == record.original.flags || current.flags == record.planned.flags) &&
           (current.address == record.original.address ||
            current.address == record.planned.address) &&
           current.bypass == record.original.bypass &&
           current.autoConfigUrl == record.original.autoConfigUrl;
}
} // namespace

bool validRecoveryRecord(const RecoveryRecord& record) {
    return valid(record, record.binding) &&
           (!(record.watchReleaseAllowed || record.externalChange) ||
            record.phase == LeasePhase::Settled);
}

EndpointReference referenceToService(const DefaultConnection& value, LeaseBinding binding) {
    if (!binding.valid())
        return EndpointReference::Unknown;
    std::wstring_view remaining = value.address;
    bool unknown = false;
    while (!remaining.empty()) {
        auto end = remaining.find_first_of(L"; \t\r\n");
        auto token = remaining.substr(0, end);
        remaining = end == remaining.npos ? std::wstring_view{} : remaining.substr(end + 1);
        if (token.empty())
            continue;
        if (auto eq = token.find(L'='); eq != token.npos)
            token.remove_prefix(eq + 1);
        const auto separator = token.rfind(L':');
        if (separator == token.npos || !separator) {
            unknown = true;
            continue;
        }
        unsigned port = 0;
        for (auto digit : token.substr(separator + 1)) {
            if (digit < L'0' || digit > L'9') {
                port = 0;
                break;
            }
            port = port * 10 + static_cast<unsigned>(digit - L'0');
            if (port > 65535) {
                port = 0;
                break;
            }
        }
        if (!port) {
            unknown = true;
            continue;
        }
        if (port != binding.httpPort && port != binding.controlPort)
            continue;
        auto host = std::wstring(token.substr(0, separator));
        std::transform(host.begin(), host.end(), host.begin(),
                       [](auto c) { return std::towlower(c); });
        if (host == L"127.0.0.1" || host == L"localhost" || host == L"[::1]")
            return EndpointReference::Present;
        // 不解析潜在回环别名。
        unknown = true;
    }
    if (unknown || !value.autoConfigUrl.empty() || (value.flags & 4u))
        return EndpointReference::Unknown;
    return EndpointReference::Absent;
}

Acquisition LeaseTransaction::acquire(LeaseBinding binding, std::stop_token stop) {
    if (!guard_ || !binding.valid() || stop.stop_requested())
        return Acquisition::Preserved;
    RecoveryRecord record;
    {
        Lock lock(journal_);
        std::optional<RecoveryRecord> prior;
        if (!lock || !journal_.load(prior) || prior)
            return Acquisition::RecoveryRequired;
        auto original = settings_.read();
        if (!original)
            return Acquisition::RecoveryRequired;
        if (!eligible(*original, binding))
            return Acquisition::Preserved;
        record = {binding, *original, planned(binding, *original)};
        if (!journal_.save(record))
            return Acquisition::RecoveryRequired;
    }
    if (stop.stop_requested() || !guard_->prepare(binding))
        return Acquisition::RecoveryRequired;
    Lock lock(journal_);
    std::optional<RecoveryRecord> stored;
    if (!lock || !journal_.load(stored) || stored != record || !guard_->alive(binding) ||
        settings_.read() != record.original || stop.stop_requested())
        return Acquisition::RecoveryRequired;
    record.phase = LeasePhase::Applying;
    if (!journal_.save(record) || settings_.read() != record.original || !guard_->alive(binding) ||
        stop.stop_requested()) {
        // 已登记 applying，但实际未进入写入。即使外部恰好写成计划值，也没有权利还原。
        withdrawn_ = binding;
        record.phase = LeasePhase::Prepared;
        (void)journal_.save(record);
        return Acquisition::RecoveryRequired;
    }
    const bool written = settings_.write(record.planned);
    const bool refreshed = settings_.notifyRefresh();
    auto actual = settings_.read();
    if (actual != record.planned || !written || !refreshed)
        return Acquisition::RecoveryRequired;
    record.phase = LeasePhase::Held;
    if (!journal_.save(record) || stop.stop_requested() || !guard_->alive(binding))
        return Acquisition::RecoveryRequired;
    return Acquisition::Held;
}
ReturnFacts LeaseTransaction::inspectReturn(LeaseBinding binding) {
    return examine(binding, false);
}
ReturnFacts LeaseTransaction::restore(LeaseBinding binding) {
    const auto facts = examine(binding, true);
    if (diagnostics_ && binding.valid() && facts.state != ReturnState::Restored) {
        using namespace foundation;
        const auto code = facts.state == ReturnState::ExternalChange ? ErrorCode::LeaseConflict
                          : facts.state == ReturnState::StillOwned   ? ErrorCode::LeaseStillOwned
                                                                     : ErrorCode::LeaseUnknown;
        DiagnosticEvent event{binding.leaseId, {code, FailureStage::Recovery}};
        event.origin = DiagnosticOrigin::Lease;
        event.leaseId = binding.leaseId;
        event.runtimeGeneration = binding.generation;
        diagnostics_->record(event);
    }
    return facts;
}
ReturnFacts LeaseTransaction::examine(LeaseBinding binding, bool restoring) {
    Lock lock(journal_);
    std::optional<RecoveryRecord> stored;
    if (!lock || !journal_.load(stored) || !stored || stored->binding != binding ||
        !validRecoveryRecord(*stored))
        return {binding};
    auto& record = *stored;
    auto actual = settings_.read();
    if (!actual)
        return {binding};
    if (record.phase == LeasePhase::Settled) {
        auto state = record.externalChange || *actual != record.original
                         ? ReturnState::ExternalChange
                         : ReturnState::Restored;
        return {binding, state, referenceToService(*actual, binding), true};
    }
    if (withdrawn_ == binding)
        record.phase = LeasePhase::Prepared;
    // 上次归还写可能已生效，但通知被中断。此时仅重做通知和核查。
    if (restoring && record.phase == LeasePhase::Restoring && *actual == record.original) {
        if (!settings_.notifyRefresh())
            return {binding};
        actual = settings_.read();
        if (!actual)
            return {binding};
        if (*actual != record.original)
            withdrawn_ = binding;
    }
    if (restoring && *actual == record.planned && record.phase != LeasePhase::Prepared &&
        withdrawn_ != binding) {
        record.phase = LeasePhase::Restoring;
        if (!journal_.save(record))
            return {binding};
        actual = settings_.read();
        if (!actual)
            return {binding};
        if (*actual == record.planned) {
            // 即使系统 API 报失败，也先核对该次尝试的最终值，绝不连续补写。
            (void)settings_.write(record.original);
            const auto notified = settings_.notifyRefresh();
            actual = settings_.read();
            if (!actual || !notified)
                return {binding};
        }
    }
    auto reference = referenceToService(*actual, binding);
    if (*actual == record.planned && record.phase != LeasePhase::Prepared && withdrawn_ != binding)
        return {binding, ReturnState::StillOwned, reference, false};
    const bool external = *actual != record.original;
    if (external && record.phase != LeasePhase::Prepared && mixedWrite(*actual, record))
        return {binding, ReturnState::Unknown, reference, false};
    const auto state = external ? ReturnState::ExternalChange : ReturnState::Restored;
    if (!restoring)
        return {binding, state, reference, false};
    record.phase = LeasePhase::Settled;
    record.externalChange = external;
    withdrawn_ = binding;
    if (!journal_.save(record))
        return {binding, ReturnState::Unknown, reference, false};
    return {binding, state, reference, true};
}
} // namespace nuclearboat::sdk::adapters
