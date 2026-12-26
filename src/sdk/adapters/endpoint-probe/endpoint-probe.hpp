// M33 · sdk/adapters/endpoint-probe · 端点任务只交付首个有效完成结果，失败不携带毫秒值。
// 验证　tests/sdk/adapters/endpoint-probe/endpoint-probe.unit-tests.cpp
#pragma once

#include "ports/node-latency-probe.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace nuclearboat::sdk::adapters {

// 首连和换线仅核实所选上游的 TCP 握手，不发布手动测速结果，也不发送访问内容。
[[nodiscard]] bool checkTcpService(std::string_view host, std::uint16_t port, std::stop_token stop);
// 在有 QCoreApplication 的测量工作线程执行，一次只访问一个明确目标。
[[nodiscard]] application::LatencyResult measureTcpEndpoint(const application::ProbeTask& task,
                                                            std::stop_token stop);
// 仅对首个授权单播地址发送一次 ICMP 回显，不改变系统或回退到其他方法。
[[nodiscard]] application::LatencyResult measureIcmpEndpoint(const application::ProbeTask& task,
                                                             std::stop_token stop);

// 串行合并底层完成、取消和到期。只接收受控观察值，不发起实际探测。
class EndpointProbe final : public application::NodeLatencyProbe {
public:
    EndpointProbe(application::ProbeIdentity identity, bool authorized);
    EndpointProbe(const EndpointProbe&) = delete;
    EndpointProbe& operator=(const EndpointProbe&) = delete;

    void finish(const application::ProbeIdentity& identity, application::LatencyStatus status,
                std::optional<std::uint32_t> latencyMs = {});
    [[nodiscard]] std::optional<application::LatencyResult> takeResult() override;

private:
    std::optional<application::ProbeIdentity> pending_;
    std::optional<application::LatencyResult> result_;
};

} // namespace nuclearboat::sdk::adapters
