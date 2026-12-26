// M20 · sdk/adapters/proxy-core · 校验本代回环控制端归属，缺少证据时拒绝发送请求。
// 验证　tests/sdk/adapters/proxy-core/proxy-core.unit-tests.cpp
#include "proxy-core.hpp"

namespace nuclearboat::sdk::adapters {

std::optional<foundation::ErrorCode>
validateControlEndpoint(const ControlEndpoint& endpoint) noexcept {
    if (!endpoint.managedOwnerVerified || !endpoint.runtimeGeneration ||
        endpoint.runtimeGeneration != endpoint.listenerGeneration) {
        return foundation::ErrorCode::Unconfirmed;
    }
    if (endpoint.host != "127.0.0.1" || endpoint.port == 0) {
        return foundation::ErrorCode::InvalidInput;
    }
    return std::nullopt;
}

ProxyCoreInspection::ProxyCoreInspection(CoreObservation& observation) noexcept
    : observation_(observation) {
}

application::CoreState ProxyCoreInspection::inspectCore() const noexcept {
    if (!observation_.inspectionComplete) {
        return application::CoreState::Unknown;
    }
    return observation_.processAbsent && observation_.writesSettled ? application::CoreState::Idle
                                                                    : application::CoreState::Busy;
}

} // namespace nuclearboat::sdk::adapters
