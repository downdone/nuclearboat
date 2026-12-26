// M14 · DesktopControl v1 的公共身份、快照和可靠订阅。跨线程只交付自有值。
// 验证　desktop-events.unit-tests.cpp、contract.integration-tests.cpp
#pragma once

#include <algorithm>
#include <array>
#include <compare>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace nuclearboat::contract {

struct ProtocolVersion {
    std::uint16_t major{1};
    std::uint16_t minor{};
    [[nodiscard]] constexpr bool supported() const { return major == 1; }
};

template <class Tag> struct Identifier {
    std::uint64_t value{};
    constexpr Identifier() = default;
    explicit constexpr Identifier(std::uint64_t number) : value(number) {}
    [[nodiscard]] constexpr bool valid() const { return value != 0; }
    auto operator<=>(const Identifier&) const = default;
};

using SdkInstanceId = Identifier<struct SdkInstanceTag>;
using OperationId = Identifier<struct OperationTag>;
using RequestId = Identifier<struct RequestTag>;
using QueryId = Identifier<struct QueryTag>;
using NodeId = Identifier<struct NodeTag>;
using PreviewToken = Identifier<struct PreviewTokenTag>;
using GroupId = Identifier<struct GroupTag>;
using SubscriptionId = Identifier<struct SubscriptionTag>;
using BatchId = Identifier<struct BatchTag>;
using FileToken = Identifier<struct FileReadTag>;
using WriteToken = Identifier<struct FileWriteTag>;
using ClearToken = Identifier<struct LogClearTag>;
using CatalogRevision = Identifier<struct CatalogRevisionTag>;
using RuntimeRevision = Identifier<struct RuntimeRevisionTag>;
using RuntimeGeneration = Identifier<struct RuntimeGenerationTag>;

struct PublicError {
    std::string code;
    std::string stage;
    bool retryable{};
    std::string action;
    OperationId operationId;
    std::optional<RequestId> requestId{};

    [[nodiscard]] bool valid() const {
        return !code.empty() && !stage.empty() && !action.empty() && operationId.valid() &&
               (!requestId || requestId->valid());
    }
};

enum class NetworkAvailability { unknown, online, offline };
enum class ConnectionState {
    off,
    starting,
    on,
    switching,
    paused,
    waitingNetwork,
    stopping,
    fault
};
enum class ProxyLeaseState {
    none,
    acquiring,
    held,
    releasing,
    restored,
    externalChange,
    stillOwned,
    unknown
};
enum class RequestStatus {
    pending,
    succeeded,
    failed,
    cancelled,
    expired,
    unknown,
    instanceChanged
};
enum class LogCategory { proxy, dns };
enum class SceneId { home, office, publicNetwork };
enum class RouteMode { profile, proxy, direct, scene };
[[nodiscard]] constexpr bool validScene(SceneId id) noexcept {
    return id == SceneId::home || id == SceneId::office || id == SceneId::publicNetwork;
}
[[nodiscard]] constexpr bool concreteMode(RouteMode mode) noexcept {
    return mode == RouteMode::profile || mode == RouteMode::proxy || mode == RouteMode::direct;
}
enum class OperationKind {
    setConnectionEnabled,
    selectNode,
    cancelRequest,
    commitImport,
    releaseImportPreview,
    setNodeFavorite,
    clearAllNodes,
    testNodeLatency,
    refreshNodeSubscription,
    refreshAllNodeSubscriptions,
    renameNodeSubscription,
    deleteNodeSubscription,
    replaceNodeSubscriptionSource,
    setSceneRouteMode,
    setFallbackPolicy,
    clearActivityLogs,
    exportNodeList,
    updateDesktopPreferences,
    activateRoutingProfile,
    setDefaultRoutingProfile,
    setRouteMode,
    pauseConnection,
    resumeConnection
};

enum class RefreshStatus { succeeded, failed, cancelled, skipped, checking };
enum class RecoveryAction { none, retry, replaceSource, verify };

// 可独立留在组上的事实。无地址、凭据、授权令牌或异常原文。
struct SubscriptionRefreshResult {
    SubscriptionId subscriptionId;
    RefreshStatus refreshStatus;
    RecoveryAction recoveryAction{RecoveryAction::none};

    [[nodiscard]] bool valid() const {
        if (!subscriptionId.valid()) {
            return false;
        }
        switch (refreshStatus) {
        case RefreshStatus::failed:
            return recoveryAction == RecoveryAction::retry ||
                   recoveryAction == RecoveryAction::replaceSource;
        case RefreshStatus::checking:
            return recoveryAction == RecoveryAction::verify;
        case RefreshStatus::succeeded:
        case RefreshStatus::cancelled:
        case RefreshStatus::skipped:
            return recoveryAction == RecoveryAction::none;
        }
        return false;
    }
    bool operator==(const SubscriptionRefreshResult&) const = default;
};

struct SubscriptionRefreshFact {
    RequestId requestId;
    BatchId batchId;
    SubscriptionRefreshResult source;
};

// 仅已完成原子替换的导出返回统计，不携带授权、路径或清单内容。
struct NodeListExportSummary {
    std::uint32_t count;
    std::uint64_t bytes;
    bool operator==(const NodeListExportSummary&) const = default;
};

struct RequestResult {
    RequestId requestId;
    RequestStatus status{RequestStatus::unknown};
    std::optional<OperationKind> operationKind{};
    bool cancellable{};
    std::optional<PublicError> error{};
    std::optional<std::uint64_t> eventSequence{};
    std::optional<OperationId> operationId{};
    std::optional<NodeId> targetNodeId{};
    std::optional<BatchId> batchId{};
    std::optional<SubscriptionId> targetSubscriptionId{};
    std::vector<NodeId> targetNodeIds{};
    std::vector<SubscriptionRefreshResult> refreshResults{};
    std::optional<NodeListExportSummary> nodeListExport{};
    std::optional<std::uint64_t> targetProfileId{};

    std::optional<RouteMode> targetRouteMode{};
    std::optional<SceneId> targetSceneId{};
    std::optional<bool> targetFallbackEnabled{};
    std::optional<GroupId> targetFallbackGroupId{};
    std::optional<std::uint64_t> clearedLogCount{};

    [[nodiscard]] bool validRoutingTarget() const {
        if (operationKind == OperationKind::pauseConnection ||
            operationKind == OperationKind::resumeConnection ||
            operationKind == OperationKind::clearActivityLogs)
            return !targetNodeId && !batchId && !targetSubscriptionId && targetNodeIds.empty() &&
                   !targetProfileId && !targetRouteMode && !targetSceneId &&
                   !targetFallbackEnabled && !targetFallbackGroupId;
        if (operationKind == OperationKind::setFallbackPolicy) {
            return targetFallbackEnabled &&
                   (!targetFallbackGroupId ||
                    (*targetFallbackEnabled && targetFallbackGroupId->valid())) &&
                   !targetSceneId && !targetRouteMode && !targetProfileId && !targetNodeId &&
                   !targetSubscriptionId && !batchId && targetNodeIds.empty();
        }
        if (targetFallbackEnabled || targetFallbackGroupId)
            return false;
        if (operationKind == OperationKind::setRouteMode ||
            operationKind == OperationKind::setSceneRouteMode) {
            if (!targetRouteMode || targetProfileId || targetNodeId || batchId ||
                targetSubscriptionId || !targetNodeIds.empty())
                return false;
            if (operationKind == OperationKind::setSceneRouteMode)
                return targetSceneId && validScene(*targetSceneId) &&
                       concreteMode(*targetRouteMode);
            if (targetSceneId)
                return validScene(*targetSceneId) && *targetRouteMode == RouteMode::scene;
            return concreteMode(*targetRouteMode);
        }
        if (targetRouteMode || targetSceneId)
            return false;
        if (operationKind != OperationKind::activateRoutingProfile &&
            operationKind != OperationKind::setDefaultRoutingProfile)
            return !targetProfileId;
        return targetProfileId && *targetProfileId && !targetNodeId && !batchId &&
               !targetSubscriptionId && targetNodeIds.empty();
    }

    [[nodiscard]] bool validPending() const {
        if (!validRoutingTarget() || status != RequestStatus::pending || !requestId.valid() ||
            !operationKind || error || eventSequence || !refreshResults.empty() || nodeListExport ||
            clearedLogCount || (operationId && !operationId->valid()) ||
            (targetNodeId && !targetNodeId->valid())) {
            return false;
        }
        const bool nodeRequired = operationKind == OperationKind::selectNode ||
                                  operationKind == OperationKind::setNodeFavorite;
        if (*operationKind < OperationKind::setConnectionEnabled ||
            *operationKind > OperationKind::resumeConnection ||
            (operationKind != OperationKind::setConnectionEnabled &&
             nodeRequired != targetNodeId.has_value())) {
            return false;
        }
        const bool measurement = operationKind == OperationKind::testNodeLatency;
        const bool batch =
            measurement || operationKind == OperationKind::refreshAllNodeSubscriptions;
        const bool singleSource = operationKind == OperationKind::refreshNodeSubscription ||
                                  operationKind == OperationKind::renameNodeSubscription ||
                                  operationKind == OperationKind::deleteNodeSubscription ||
                                  operationKind == OperationKind::replaceNodeSubscriptionSource;
        if (batch != batchId.has_value() || (batch && !batchId->valid()) ||
            singleSource != targetSubscriptionId.has_value() ||
            (singleSource && !targetSubscriptionId->valid()) ||
            ((singleSource || batch) && targetNodeId)) {
            return false;
        }
        return measurement == !targetNodeIds.empty() &&
               std::ranges::all_of(targetNodeIds, &NodeId::valid);
    }

    [[nodiscard]] bool validRefreshSummary() const {
        if (operationKind == OperationKind::refreshNodeSubscription) {
            if (batchId || targetNodeId || !targetNodeIds.empty() || !targetSubscriptionId ||
                !targetSubscriptionId->valid() || refreshResults.size() != 1 ||
                !refreshResults.front().valid() ||
                refreshResults.front().subscriptionId != targetSubscriptionId)
                return false;
            const auto state = refreshResults.front().refreshStatus;
            return (status == RequestStatus::succeeded && state == RefreshStatus::succeeded) ||
                   (status == RequestStatus::cancelled && state == RefreshStatus::cancelled) ||
                   (status == RequestStatus::failed &&
                    (state == RefreshStatus::failed || state == RefreshStatus::checking));
        }
        if (operationKind != OperationKind::refreshAllNodeSubscriptions) {
            return refreshResults.empty();
        }
        if (!batchId || !batchId->valid() || targetSubscriptionId || targetNodeId ||
            !targetNodeIds.empty()) {
            return false;
        }
        // 派发前整体失败或取消时还没有逐源结论。
        if (refreshResults.empty()) {
            return status == RequestStatus::failed || status == RequestStatus::cancelled;
        }
        auto expected = RequestStatus::succeeded;
        std::set<SubscriptionId> seen;
        for (const auto& source : refreshResults) {
            if (!source.valid() || !seen.insert(source.subscriptionId).second) {
                return false;
            }
            if (source.refreshStatus == RefreshStatus::failed ||
                source.refreshStatus == RefreshStatus::checking) {
                expected = RequestStatus::failed;
            } else if (source.refreshStatus != RefreshStatus::succeeded &&
                       expected != RequestStatus::failed) {
                expected = RequestStatus::cancelled;
            }
        }
        return status == expected;
    }

    // 查询的 pending、expired、unknown 和 instanceChanged 不能作为写入终态发布。
    [[nodiscard]] bool validTerminal() const {
        if (!requestId.valid() || cancellable || (operationId && !operationId->valid()) ||
            !validRoutingTarget() || !validRefreshSummary()) {
            return false;
        }
        if (clearedLogCount.has_value() != (operationKind == OperationKind::clearActivityLogs &&
                                            status == RequestStatus::succeeded))
            return false;
        const bool exporting = operationKind == OperationKind::exportNodeList;
        if (exporting &&
            (targetNodeId || batchId || targetSubscriptionId || !targetNodeIds.empty()))
            return false;
        if (nodeListExport.has_value() != (exporting && status == RequestStatus::succeeded))
            return false;
        if (nodeListExport && (!nodeListExport->count || nodeListExport->count > 500 ||
                               !nodeListExport->bytes || nodeListExport->bytes > 1024 * 1024))
            return false;
        if (status == RequestStatus::failed) {
            return error && error->valid() && error->requestId == requestId &&
                   (!operationId || error->operationId == operationId);
        }
        return !error && (status == RequestStatus::succeeded || status == RequestStatus::cancelled);
    }
};

// 成功只带正毫秒值，失败只带原因。两者都空表示尚未测量。
enum class MeasurementFailure { timeout, failed, unavailable };

struct NodeSummary {
    NodeId nodeId;
    std::string displayName;
    std::string protocolSummary;
    bool favorite{};
    std::optional<std::uint32_t> latencyMilliseconds{};
    std::optional<MeasurementFailure> measurementFailure{};
};

struct NodeGroup {
    GroupId groupId;
    std::string displayName;
    std::vector<NodeSummary> nodes;
    std::optional<SubscriptionId> subscriptionId{};
    std::optional<SubscriptionRefreshResult> lastRefresh{};
    // 最近一次已提交的订阅时间。0 表示本地组或旧快照没有这项事实。
    std::uint64_t updatedAtUtc{};
    [[nodiscard]] RecoveryAction recoveryAction() const {
        if (!subscriptionId || !lastRefresh || lastRefresh->subscriptionId != *subscriptionId ||
            !lastRefresh->valid()) {
            return RecoveryAction::none;
        }
        return lastRefresh->recoveryAction;
    }
};

// 原请求保持唯一终态。仅由同一 changeId 的只读核查补充磁盘事实。
enum class CatalogCommitStatus { checking, committed, notCommitted };
struct CatalogVerification {
    RequestId requestId;
    CatalogCommitStatus status;
};

enum class DesktopLanguage { Default, SimplifiedChinese, English };
enum class DesktopProbeMethod { Tcp, Http, Icmp };
[[nodiscard]] constexpr bool validProbeMethod(DesktopProbeMethod value) noexcept {
    return value >= DesktopProbeMethod::Tcp && value <= DesktopProbeMethod::Icmp;
}
enum class DesktopLogRetention { Off, Hours24, Days7, Days30 };
[[nodiscard]] constexpr bool validLogRetention(DesktopLogRetention value) noexcept {
    return value >= DesktopLogRetention::Off && value <= DesktopLogRetention::Days30;
}
enum class DesktopUpdateFrequency { Manual, Hours6, Daily, Weekly };
[[nodiscard]] constexpr bool validUpdateFrequency(DesktopUpdateFrequency value) noexcept {
    return value >= DesktopUpdateFrequency::Manual && value <= DesktopUpdateFrequency::Weekly;
}
struct DesktopPreferences {
    std::uint64_t preferenceRevision{};
    DesktopLanguage language{};
    DesktopUpdateFrequency profileUpdate{};
    DesktopUpdateFrequency subscriptionUpdate{};
    DesktopUpdateFrequency regionDatabaseUpdate{};
    bool vpnReminder{false}, gentlePolicy{true}, excludeRoute{false};
    DesktopLogRetention logRetention{DesktopLogRetention::Off};
    DesktopProbeMethod probeMethod{DesktopProbeMethod::Tcp};
    bool lightMode{};

    [[nodiscard]] bool valid() const noexcept {
        return preferenceRevision != 0 && language >= DesktopLanguage::Default &&
               language <= DesktopLanguage::English && validUpdateFrequency(profileUpdate) &&
               validUpdateFrequency(subscriptionUpdate) &&
               validUpdateFrequency(regionDatabaseUpdate) && validLogRetention(logRetention) &&
               validProbeMethod(probeMethod);
    }
    bool operator==(const DesktopPreferences&) const = default;
};

struct RoutingProfileSummary {
    std::uint64_t id;
    std::string displayName;
    std::uint64_t updatedAtUtc; // UTC 秒，内置配置无更新时间。
    std::uint64_t sizeBytes;
    bool operator==(const RoutingProfileSummary&) const = default;
};

struct DesktopSnapshot {
    SdkInstanceId sdkInstanceId;
    std::uint64_t eventSequence{};
    ProtocolVersion protocolVersion{};
    CatalogRevision catalogRevision{};
    RuntimeRevision runtimeRevision{};
    std::optional<RuntimeGeneration> runtimeGeneration{};
    bool connectionEnabled{};
    ConnectionState connectionState{ConnectionState::off};
    ProxyLeaseState proxyLeaseState{ProxyLeaseState::none};
    std::optional<NodeId> selectedNodeId{};
    std::optional<NodeId> activeNodeId{};
    std::vector<NodeGroup> nodeGroups{};
    std::vector<RequestId> pendingRequestIds{};
    std::vector<RequestResult> recentRequestResults{};
    // 已装配且载入成功的空目录允许添加。未载入或仍待核查时保留上次确认值。
    bool catalogAvailable{};
    std::optional<CatalogVerification> catalogVerification{};
    bool measurementAvailable{};
    std::optional<DesktopPreferences> preferences{};
    std::vector<RoutingProfileSummary> routingProfiles{};
    std::uint64_t defaultRoutingProfileId{};
    std::uint64_t activeRoutingProfileId{};
    // 能力取决于宿主端口，不能从已有节点或选择推断。
    bool connectionAvailable{};
    std::uint64_t connectedAtUnixMs{};
    RouteMode routeMode{RouteMode::profile};
    bool onlineSelectionAvailable{};
    // 只授权手动 HTTP 新增，编辑、批量导入和订阅仍需各自的能力。
    bool onlineAppendAvailable{};
    bool onlineSubscriptionAvailable{};
    bool subscriptionRefreshAvailable{};
    bool onlineProfileActivationAvailable{};
    // routeMode 始终为生效策略。用户进入场景后，所选场景与三项映射独立保留。
    std::optional<SceneId> selectedScene{};
    std::array<RouteMode, 3> sceneModes{};
    // 核验中断且已归还后才提供原位重试。进程退出或手测失败不能生成此标记。
    std::optional<NodeId> interruptedNodeId{};
    bool fallbackEnabled{};
    std::optional<GroupId> fallbackGroupId{};
    // 仅确认归还后的暂停态携带。截止时刻为 UTC 毫秒，调度由 SDK 独占。
    std::uint64_t pauseId{}, resumeAtUtc{};
    // 缺省表示尚未接入观察。unknown 表示平台已报告无法判断，不能推断离线。
    std::optional<NetworkAvailability> networkStatus{};
    // 旧宿主默认不授权在线手测，不能从连接、换线或回退能力推断。
    bool onlineMeasurementAvailable{};
    [[nodiscard]] bool validPause() const noexcept {
        if (connectionState != ConnectionState::paused)
            return !pauseId && !resumeAtUtc;
        return pauseId && resumeAtUtc && connectionEnabled && selectedNodeId &&
               selectedNodeId->valid() && !runtimeGeneration && !activeNodeId &&
               !connectedAtUnixMs && !interruptedNodeId && proxyLeaseState == ProxyLeaseState::none;
    }
};

struct SubscribeToDesktopEvents {
    SdkInstanceId sdkInstanceId;
    std::uint64_t afterEventSequence{};
    ProtocolVersion protocolVersion{};
};

// 本次增量流已失效。消费者须从新快照恢复，不能把此通知算作一次发布。
struct ResyncRequired {};
// 宿主核查到的新事实独立于用户命令，不生成或重写任何请求终态。
struct RuntimeStateReconciled {
    OperationId operationId;
    std::optional<PublicError> error{};
};
struct DesktopEvent {
    SdkInstanceId sdkInstanceId;
    std::uint64_t eventSequence{};
    std::variant<RequestResult, ResyncRequired, PublicError, RuntimeStateReconciled,
                 SubscriptionRefreshFact>
        payload;
    ProtocolVersion protocolVersion{};
    CatalogRevision catalogRevision{};
    RuntimeRevision runtimeRevision{};
    std::optional<RuntimeGeneration> runtimeGeneration{};
    ConnectionState connectionState{ConnectionState::off};
    ProxyLeaseState proxyLeaseState{ProxyLeaseState::none};
    // 目录发布点随可靠事件冻结。历史与所有订阅者共享只读值，不回读更晚的状态。
    std::shared_ptr<const DesktopSnapshot> catalogSnapshot{};
};

class Subscription {
public:
    Subscription() = default;
    explicit Subscription(std::function<void()> release) : release_(std::move(release)) {}
    Subscription(const Subscription&) = delete;
    Subscription& operator=(const Subscription&) = delete;
    Subscription(Subscription&& other) noexcept : release_(std::exchange(other.release_, {})) {}
    Subscription& operator=(Subscription&& other) noexcept {
        if (this != &other) {
            release();
            release_ = std::exchange(other.release_, {});
        }
        return *this;
    }
    ~Subscription() { release(); }

    // 仅阻止本代后续投递。接收方仍须复核已进入自身消息队列的事件。
    void release() noexcept {
        if (auto release = std::exchange(release_, {})) {
            try {
                release();
            } catch (...) {
                // 外部释放回调只能尝试一次，析构不能传播异常。
            }
        }
    }

private:
    std::function<void()> release_;
};

// 高频值不进入可靠序列。无 rates 表示没有足够的连续计数，不能显示成零。
struct TrafficRates {
    std::uint64_t uploadBytesPerSecond{}, downloadBytesPerSecond{};
};
struct ConnectionRateSample {
    SdkInstanceId sdkInstanceId;
    RuntimeGeneration runtimeGeneration;
    std::uint64_t sampleId{};
    std::optional<TrafficRates> rates{};
};
struct SubscribeToTelemetry {
    SdkInstanceId sdkInstanceId;
    RuntimeGeneration runtimeGeneration;
    ProtocolVersion protocolVersion{};
    [[nodiscard]] bool valid() const {
        return sdkInstanceId.valid() && runtimeGeneration.valid() && protocolVersion.supported();
    }
};

class DesktopEvents {
public:
    virtual ~DesktopEvents() = default;
    // 接收方异步收到补发与实时事件，或一条重同步要求/建立错误。
    // 读取与通知额度同时耗尽时允许同步交付建立错误。
    [[nodiscard]] virtual Subscription
    subscribeToDesktopEvents(SubscribeToDesktopEvents request,
                             std::function<void(DesktopEvent)> receive) = 0;
    [[nodiscard]] virtual Subscription
    subscribeToTelemetry(SubscribeToTelemetry, std::function<void(ConnectionRateSample)>) {
        return {};
    }
};

} // namespace nuclearboat::contract
