// M25 · 守护独立入口。宿主观察和独立检查使用不同入口，参数不能指定目录或系统值。验证见 B13。
#include "guard-watch.hpp"
#include "proxy-guard.hpp"

#include <cstdlib>
#include <string_view>

int main(int argc, char** argv) {
    if (argc != 2)
        return EXIT_FAILURE;
    const std::string_view mode(argv[1]);
    if (mode == "--self-check")
        return nuclearboat::bootstrap::guardSelfCheck() ? EXIT_SUCCESS : EXIT_FAILURE;
    try {
        if (mode == "--watch") {
            namespace adapters = nuclearboat::sdk::adapters;
            adapters::ProtectedJournal journal(adapters::currentUserDataRoot());
            return adapters::observeDefaultConnection(journal);
        }
        if (mode != "--check-recovery")
            return EXIT_FAILURE;
        return nuclearboat::bootstrap::checkPreviousLease(
                   nuclearboat::sdk::adapters::currentUserDataRoot())
                   ? EXIT_SUCCESS
                   : EXIT_FAILURE;
    } catch (...) {
        return EXIT_FAILURE;
    }
}
