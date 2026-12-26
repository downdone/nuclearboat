// M31 · 只读 Qt Network 的系统可达性。Windows 后端不可用时交给订阅者报告未知。
// 验证　U31、B13-4。没有网络管理器、请求、探测地址或轮询定时器。
#include "network-observation.hpp"

#include <QCoreApplication>
#include <QNetworkInformation>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <utility>

namespace nuclearboat::sdk::adapters {
namespace {
using Reachability = QNetworkInformation::Reachability;
using application::NetworkState;

NetworkState translate(Reachability status) noexcept {
    switch (status) {
    case Reachability::Online:
        return NetworkState::Online;
    case Reachability::Disconnected:
        return NetworkState::Offline;
    default:
        return NetworkState::Unknown;
    }
}
} // namespace
NetworkObservation::Detach observePlatformNetwork(NetworkObservation::Receive receive) {
    auto* context = QCoreApplication::instance();
    if (!context || context->thread() != QThread::currentThread() || !receive)
        return {};
    if (!QNetworkInformation::loadBackendByFeatures(QNetworkInformation::Feature::Reachability))
        return {};
    auto* source = QNetworkInformation::instance();
    if (!source || !source->supports(QNetworkInformation::Feature::Reachability))
        return {};
    auto last = std::make_shared<std::uint64_t>(0);
    auto publish = [receive = std::move(receive), last](Reachability status) {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
        // 同一毫秒内仍可能收到两种相反状态，按本次订阅的交付顺序打破平局。
        *last = std::max(*last + 1, static_cast<std::uint64_t>(ms));
        receive({translate(status), *last});
    };
    const auto connection =
        QObject::connect(source, &QNetworkInformation::reachabilityChanged, context, publish);
    if (!connection)
        return {};
    try {
        publish(source->reachability());
        return [connection] { QObject::disconnect(connection); };
    } catch (...) {
        QObject::disconnect(connection);
        throw;
    }
}
} // namespace nuclearboat::sdk::adapters
