// M15 · SystemProxyLease 只交付租约、入口和守护事实，不交付设置原文。
// 验证　tests/sdk/application/connection-session/connection-session.unit-tests.cpp、B07
#pragma once

namespace nuclearboat::sdk::application {

enum class EndpointReference { Unknown, Present, Absent };

struct LeaseFacts {
    EndpointReference endpointReference = EndpointReference::Unknown;
    bool settled = false;
    bool guardStopped = false;
    // 仅独立无写入能力的核查宿主可证明。无记录或已恢复本身都不足以证明从未接管。
    bool neverApplied = false;
};

class SystemProxyLease {
public:
    virtual ~SystemProxyLease() = default;
    [[nodiscard]] virtual LeaseFacts inspectLease() const noexcept = 0;
};

// 仅在本用户启动资格已取得、业务库尚未打开时调用。
class PreviousLeaseRecovery : public SystemProxyLease {
public:
    [[nodiscard]] virtual bool reconcilePrevious() = 0;
};
} // namespace nuclearboat::sdk::application
