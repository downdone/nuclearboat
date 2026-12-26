// M15 · D07.2 只切换既有服务的出口。验证 U15、I6-2，端口不持有目录写资格。
#pragma once

#include <cstdint>
#include <stop_token>

namespace nuclearboat::sdk::application {
struct OnlineSelection {
    std::uint64_t generation{}, catalogRevision{}, runtimeRevision{}, fromNodeId{}, toNodeId{};
    // 零值沿用对应出口。回退、从回退手选和补偿时由 M15 另行指定用户选择。
    std::uint64_t fromSelectedId{}, toSelectedId{};
    [[nodiscard]] std::uint64_t selectedBefore() const noexcept {
        return fromSelectedId ? fromSelectedId : fromNodeId;
    }
    [[nodiscard]] std::uint64_t selectedAfter() const noexcept {
        return toSelectedId ? toSelectedId : toNodeId;
    }
    bool operator==(const OnlineSelection&) const = default;
};

struct OnlineRouteFacts {
    std::uint64_t generation{}, activeNodeId{};
    bool held{}, requestSucceeded{}, stopped{};
    std::uint64_t selectedNodeId{};
    bool processRunning{};
    bool localControlVerified{}; // 本机监听就绪与远端探测分开。
};

class OnlineSelectionPort {
public:
    virtual ~OnlineSelectionPort() = default;
    // 无可用事实时不可推断已经停止。仅确认已收回服务时返回 stopped。
    [[nodiscard]] virtual OnlineRouteFacts inspectSelection(std::stop_token stop) = 0;
    // 只探测候选，可与其他预检和受理顺序更早的写入并行，禁止修改控制或目录状态。
    [[nodiscard]] virtual bool preflightSelection(const OnlineSelection& change,
                                                   std::stop_token stop) = 0;
    // 写入端必须核实代次与旧出口。成功回执不能代替 M15 独立回读。
    [[nodiscard]] virtual bool writeSelection(const OnlineSelection& change,
                                               std::stop_token stop) = 0;
};
} // namespace nuclearboat::sdk::application
