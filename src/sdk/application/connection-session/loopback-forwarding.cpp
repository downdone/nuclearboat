// M15 · 冲突轮也必须结束旧代服务，并对下一份候选重新预检。
// 验证 U15、B13 和 managed_forwarding。失败不向外发布连接状态。
#include "loopback-forwarding.hpp"

namespace nuclearboat::sdk::application {
bool LoopbackForwarding::release() noexcept {
    if (session_ && !session_->release())
        return false;
    session_.reset();
    service_.reset();
    return true;
}
ForwardingResult LoopbackForwarding::verify(const Create& create, const Probe& probe) {
    if (session_)
        return ForwardingResult::RecoveryRequired;
    if (!create || !probe)
        return ForwardingResult::Failed;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        service_ = create(attempt);
        if (!service_)
            return ForwardingResult::Failed;
        session_ = std::make_unique<ControlSession>(*service_, lease_);
        auto result = ControlResult::Rejected;
        bool verified = false;
        try {
            result = session_->start();
            auto identity = service_->activeService();
            verified = result == ControlResult::Ready && identity && identity->httpPort &&
                       identity->httpPort != identity->controlPort &&
                       service_->ownsController(*identity) && probe(identity->httpPort) &&
                       service_->ownsController(*identity);
        } catch (...) {
            result = ControlResult::Rejected;
        }
        if (!release())
            return ForwardingResult::RecoveryRequired;
        if (result != ControlResult::PortInUse)
            return verified ? ForwardingResult::Passed : ForwardingResult::Failed;
    }
    return ForwardingResult::PortsExhausted;
}
} // namespace nuclearboat::sdk::application
