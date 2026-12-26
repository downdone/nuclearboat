// B13-5 · 独立进程共用正式核查入口。只接受测试创建并放有标记文件的临时工作目录。
// 不创建 Qt 应用对象，不读取当前用户业务目录，不链接窗口、数据库或完整 SDK。
#include "guard-watch.hpp"
#include "proxy-guard.hpp"
#include <cstdlib>
#include <fstream>
#include <string_view>

#include <filesystem>

namespace {
using namespace nuclearboat::sdk::adapters;
using namespace nuclearboat::sdk::application;
// 子进程只操作测试目录的一个状态位。测试程序不装配 WinINet 写入器。
struct FixtureConnection final : ConnectionSettings {
    std::optional<DefaultConnection> read() override {
        if (std::filesystem::exists("applied"))
            return DefaultConnection{3, L"127.0.0.1:7890", L"<local>", {}};
        return DefaultConnection{9, {}, L"<local>", {}};
    }
    bool write(const DefaultConnection& value) override {
        if (value.address.empty()) {
            std::filesystem::remove("applied");
            std::ofstream("undo", std::ios::app) << "1";
        } else {
            std::ofstream("applied") << "1";
        }
        return true;
    }
    bool notifyRefresh() override { return true; }
};
} // namespace
int main(int argc, char** argv) {
    try {
        const auto root = std::filesystem::current_path();
        if (!std::filesystem::is_regular_file(root / L"nuclearboat-test-fixture"))
            return 2;
        if (argc == 2) {
            FixtureConnection settings;
            ProtectedJournal journal(root);
            const std::string_view mode(argv[1]);
            if (mode == "--watch") {
                auto result = observeHost(journal, settings);
                std::ofstream("child-exit") << result;
                return result;
            }
            if (mode == "--abandon-fixture") {
                GuardWatch watch(journal, std::filesystem::absolute(argv[0]), root);
                LeaseTransaction lease(journal, settings, &watch);
                if (lease.acquire({101, 202, 303, 3456, 7890}) != Acquisition::Held)
                    return 5;
                std::_Exit(71);
            }
            return 6;
        }
        return nuclearboat::bootstrap::checkPreviousLease(root) ? 0 : 1;
    } catch (...) {
        return 3;
    }
}
