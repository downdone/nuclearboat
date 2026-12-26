// M20 内部 · 独占一个受管进程的创建、管道和归组证据。验证见 B07、B13。
// 不提供任意程序、参数或配置入口。调用方在专用工作线程串行驱动。
#pragma once
#include "isolated-core.hpp"
#include <functional>
#include <string_view>

namespace nuclearboat::sdk::adapters {
class ManagedControl;
class TrojanTestControl;
}
namespace nuclearboat::sdk::adapters::inspection {
class Process final {
public:
    Process();
    ~Process();
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

private:
    friend class nuclearboat::sdk::adapters::IsolatedCore;
    friend class nuclearboat::sdk::adapters::ManagedControl;
    friend class nuclearboat::sdk::adapters::TrojanTestControl;
    // 仅回环测试编译单元能构造。没有传入环境项、证书或放宽校验的接口。
    class EmbeddedRootsOnly final {
        friend class nuclearboat::sdk::adapters::TrojanTestControl;
        EmbeddedRootsOnly() = default;
        EmbeddedRootsOnly(const EmbeddedRootsOnly&) = delete;
        EmbeddedRootsOnly& operator=(const EmbeddedRootsOnly&) = delete;
    };
    [[nodiscard]] application::InspectionResult
    run(const std::filesystem::path& root, application::InspectionPurpose purpose,
        InspectionMetrics& metrics, std::string_view boundCandidate = {},
        std::uint16_t* controller = nullptr, std::uint16_t httpPort = 0,
        const EmbeddedRootsOnly* loopbackTest = nullptr);
    [[nodiscard]] bool ownsController(std::uint16_t port,
                                      std::uint16_t httpPort = 0) const noexcept;
    // 探测工作者只持有等待权，独立核对原进程和监听归属，不能发出停止请求。
    [[nodiscard]] std::function<bool()> controllerVerifier(std::uint16_t port,
                                                           std::uint16_t httpPort) const;
    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] bool noListeners() const noexcept;
    void report(InspectionMetrics& metrics) const noexcept;
    [[nodiscard]] bool reclaim(std::uint16_t port = 0, std::uint16_t httpPort = 0) noexcept;
    struct Handles;
    std::unique_ptr<Handles> handles_;
};

[[nodiscard]] bool validVersion(std::string_view output);
[[nodiscard]] bool restrictedEnvironment(std::wstring_view block);
[[nodiscard]] bool verifyImage(const std::filesystem::path& image);
} // namespace nuclearboat::sdk::adapters::inspection
