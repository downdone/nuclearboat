// U21、B07、B09 · 故障与时序可控的内存记录、守护与默认连接。
// 不调用 WinINet。记录设置写、通知和锁外守护应答的顺序。
#pragma once
#include "lease-transaction.hpp"
#include <functional>
#include <vector>

namespace nuclearboat::tests {
using namespace sdk::application;
using namespace sdk::adapters;
struct LeaseEnvironment final : RecoveryJournal, ConnectionSettings, GuardReadiness {
    LeaseBinding binding{101, 202, 303, 3456, 7890};
    DefaultConnection original{9, L"", L"<local>", L""};
    DefaultConnection current = original;
    std::optional<RecoveryRecord> stored;
    int writes{}, notifications{}, reads{}, saves{};
    bool locked{}, lockFailed{}, unreadable{}, unavailable{}, notified{true}, ready{true},
        aliveNow{true}, orderValid{true};
    int failSave{};
    std::string trace;
    std::function<void()> atReady, atRead, atSave;
    std::function<bool(const DefaultConnection&)> writing;
    bool lock() override {
        if (locked || lockFailed)
            return false;
        locked = true;
        return true;
    }
    void unlock() noexcept override { locked = false; }
    bool load(std::optional<RecoveryRecord>& output) override {
        orderValid &= locked;
        if (unavailable)
            return false;
        output = stored;
        return true;
    }
    bool save(const RecoveryRecord& input) override {
        orderValid &= locked;
        if (++saves == failSave)
            return false;
        stored = input;
        trace += 'S';
        if (atSave)
            atSave();
        return true;
    }
    std::optional<DefaultConnection> read() override {
        ++reads;
        trace += 'R';
        orderValid &= locked;
        if (atRead)
            atRead();
        if (unreadable)
            return {};
        return current;
    }
    bool write(const DefaultConnection& value) override {
        orderValid &=
            locked && stored &&
            (stored->phase == LeasePhase::Applying || stored->phase == LeasePhase::Restoring);
        ++writes;
        trace += 'W';
        if (writing)
            return writing(value);
        current = value;
        return true;
    }
    bool notifyRefresh() override {
        orderValid &= locked;
        ++notifications;
        trace += 'N';
        return notified;
    }
    bool prepare(LeaseBinding id) override {
        orderValid &=
            !locked && stored && stored->binding == id && stored->phase == LeasePhase::Prepared;
        trace += 'G';
        if (atReady)
            atReady();
        return ready;
    }
    bool alive(LeaseBinding id) const noexcept override { return aliveNow && id == binding; }
};
} // namespace nuclearboat::tests
