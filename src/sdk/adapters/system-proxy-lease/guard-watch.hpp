// M21 · 监视宿主的受限独立进程。只传同步句柄和租约身份，不传设置、作业、密钥。
// 验证 B13、U21。断管不等同于宿主退出，须持久确认结束资格。
#pragma once
#include "protected-journal.hpp"

namespace nuclearboat::sdk::adapters {
class GuardWatch final : public GuardReadiness {
public:
    GuardWatch(ProtectedJournal& journal, std::filesystem::path executable,
               std::filesystem::path directory);
    ~GuardWatch() override;
    GuardWatch(const GuardWatch&) = delete;
    GuardWatch& operator=(const GuardWatch&) = delete;
    [[nodiscard]] bool prepare(application::LeaseBinding binding) override;
    [[nodiscard]] bool alive(application::LeaseBinding binding) const noexcept override;
    [[nodiscard]] bool running() const noexcept;
    void disconnect() noexcept;
    [[nodiscard]] bool finish(application::ServiceStopped stopped, ConnectionSettings& settings);

private:
    struct State;
    std::unique_ptr<State> state_;
};
// 由独立进程的入口调用。目录与设置能力由装配点固定，不接受管道路径。
[[nodiscard]] int observeDefaultConnection(ProtectedJournal& journal);
[[nodiscard]] int observeHost(ProtectedJournal& journal, ConnectionSettings& settings);
} // namespace nuclearboat::sdk::adapters
