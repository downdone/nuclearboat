// M25 · D28.2 受控预览包维护。归还证据与整包校验由宿主注入，迁移只接触副本。验证 U25-2、U25-5。
#pragma once

#include <filesystem>
#include <functional>

namespace nuclearboat::bootstrap {

enum class LeaseProof { Safe, Unconfirmed, Referenced };

class PortableMaintenance final {
public:
    using Path = std::filesystem::path;
    PortableMaintenance(Path installed, std::function<LeaseProof()> inspect,
                        std::function<bool(const Path&)> verify);
    [[nodiscard]] bool upgrade(const Path& candidate, std::function<bool(const Path&)> migrate);
    [[nodiscard]] bool rollback();
    [[nodiscard]] bool uninstall();

private:
    Path installed_;
    std::function<LeaseProof()> inspect_;
    std::function<bool(const Path&)> verify_;
};

} // namespace nuclearboat::bootstrap
