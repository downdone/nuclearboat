// M27 · 实例内唯一登记表、已确认快照与可靠历史。登记锁只保护入口和决策的交界。
// 验证　desktop-state-stream.unit-tests.cpp、B05-sdk-application-to-contract.integration-tests.cpp
#pragma once

#include "desktop-commands.hpp"
#include "desktop-events.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace nuclearboat::sdk::application {

// M26 预备写入与 M27 回读审核使用同一条单字段变更规则，均不发布候选值。
[[nodiscard]] std::optional<contract::DesktopPreferences>
expectedPreferences(contract::DesktopPreferences current,
                    const contract::UpdateDesktopPreferences& update) noexcept;

class DesktopStateStream {
public:
    using ReceiptReceiver = std::function<void(contract::CommandReceipt)>;
    struct Registration {
        std::uint64_t ingressSequence{};
        bool first{};
        std::optional<contract::CommandReceipt> reply{};
    };
    struct Decision {
        contract::CommandReceipt receipt;
        bool execute{};
        std::vector<ReceiptReceiver> receivers{};
    };
    // 只接收脱敏的已提交目录，不能由目录执行者替换连接、订阅或请求状态。
    struct CatalogProjection {
        contract::CatalogRevision catalogRevision;
        contract::RuntimeRevision runtimeRevision;
        std::optional<contract::NodeId> selectedNodeId;
        std::vector<contract::NodeGroup> nodeGroups;
        std::vector<contract::RoutingProfileSummary> routingProfiles{};
        std::uint64_t defaultRoutingProfileId{};
        std::uint64_t activeRoutingProfileId{};
        contract::RouteMode routeMode{contract::RouteMode::profile};
        std::optional<contract::SceneId> selectedScene{};
        std::array<contract::RouteMode, 3> sceneModes{};
        bool fallbackEnabled{};
        std::optional<contract::GroupId> fallbackGroupId{};
    };

    explicit DesktopStateStream(
        std::function<void(contract::RuntimeGeneration)> changeGeneration = {});
    ~DesktopStateStream();

    // M26 在入口排定优先级前登记。此步骤不授予执行权，不修改在途集合。
    // 只有尚需裁定时才接管回调。同一请求首次裁定后交付全部等待者。
    [[nodiscard]] Registration reserve(const contract::DesktopCommand& command, bool hasCapacity,
                                       ReceiptReceiver& receive, bool supported = true);
    // 读操作和限流错误也须独立关联。与首次入队同源，不能借用调用方传入的 ID。
    [[nodiscard]] contract::OperationId nextOperationId();

    // 以下方法只在 SDK 决策队列调用。接受、终结和查询不能跨发布点拼接。
    [[nodiscard]] Decision decide(const contract::DesktopCommand& command,
                                  const Registration& registration,
                                  std::optional<std::string_view> rejection = {});
    // 代次和失败必须且只能提供一项。出口取自已登记请求，不能由完成回调改写。
    [[nodiscard]] bool finishStart(contract::SdkInstanceId instance, contract::RequestId request,
                                   std::optional<contract::RuntimeGeneration> generation,
                                   std::optional<std::string_view> failure = {});
    [[nodiscard]] std::optional<contract::NodeId> selectedNode() const {
        return snapshot_.selectedNodeId;
    }
    [[nodiscard]] bool finishStop(contract::SdkInstanceId instance, contract::RequestId request,
                                  bool stopped);
    [[nodiscard]] bool finishPause(contract::RequestId id, bool stopped, std::uint64_t pauseId,
                                   std::uint64_t resumeAtUtc);
    // 到期恢复是独立运行事实，提前恢复只终结自己的请求。两者都不重写原暂停结果。
    [[nodiscard]] bool finishAutoResume(std::uint64_t pauseId,
                                        std::optional<contract::RuntimeGeneration> generation,
                                        std::optional<std::string_view> error = {},
                                        std::optional<contract::RequestId> manual = {});
    // 删除命令独占终态。归还失败即终结，成功只发布已断开，等待目录提交。
    [[nodiscard]] bool releaseForRemoval(contract::RequestId request, bool stopped);
    void initializeCatalog(CatalogProjection catalog,
                           std::optional<contract::DesktopPreferences> preferences = {},
                           bool measurementAvailable = false, bool connectionAvailable = false,
                           bool onlineSelectionAvailable = false,
                           bool onlineAppendAvailable = false,
                           bool onlineSubscriptionAvailable = false,
                           bool subscriptionRefreshAvailable = false,
                           bool onlineMeasurementAvailable = false);
    [[nodiscard]] std::optional<contract::RuntimeGeneration> onlineSubscriptionGeneration() const;
    [[nodiscard]] std::optional<contract::RuntimeGeneration> activeGeneration() const;
    [[nodiscard]] std::optional<contract::RuntimeGeneration> onlineAppendGeneration() const;
    [[nodiscard]] std::optional<contract::RuntimeGeneration> onlineSelectionGeneration() const;
    [[nodiscard]] std::optional<contract::NodeId> previousNode() const;
    [[nodiscard]] std::uint64_t elapsedSeconds() const noexcept;
    [[nodiscard]] std::optional<contract::DesktopPreferences> preferences() const {
        return snapshot_.preferences;
    }
    // 偏好只接受本次请求的精确回读，不能通过目录完成回调写入。
    [[nodiscard]] bool finishPreferences(contract::RequestId request,
                                         std::optional<contract::DesktopPreferences> confirmed,
                                         std::optional<std::string_view> failure = {});
    // 一次独立只读核查可以补充更高版本，不能反向改写原请求。
    void reconcilePreferences(contract::RequestId request, contract::DesktopPreferences verified);
    void reconcileCatalog(CatalogProjection catalog, contract::CatalogCommitStatus status);
    void markCancellable(contract::RequestId request, bool cancellable);
    // 仅按类别清理日志的成功终态可携带实际删除数，零条也必须明确回传。
    [[nodiscard]] bool finishActivityClear(contract::RequestId request,
                                           std::optional<std::uint64_t> removed,
                                           std::optional<std::string_view> error);
    // 导出只发布替换回执或受限错误，不携带目录投影和目标路径。
    [[nodiscard]] bool finishExport(contract::RequestId request,
                                    std::optional<contract::NodeListExportSummary> summary,
                                    std::optional<std::string_view> failure = {});
    [[nodiscard]] bool finishCatalog(contract::SdkInstanceId instance, contract::RequestId request,
                                     std::optional<CatalogProjection> catalog = {},
                                     std::optional<std::string_view> failure = {});
    // 批次按受理时的订阅顺序逐组冻结独立事实，最后一次性汇总原请求。
    [[nodiscard]] bool publishSource(contract::RequestId id,
                                     contract::SubscriptionRefreshResult source,
                                     std::optional<CatalogProjection> projection = {});
    [[nodiscard]] bool finishRefreshBatch(contract::RequestId id);
    struct Measurement {
        std::optional<std::uint32_t> milliseconds;
        std::optional<contract::MeasurementFailure> failure;
    };
    using Measurements = std::map<contract::NodeId, Measurement>;
    // nullopt 表示取消。整批核对通过后才能替换投影，不变更连接或目录版本。
    [[nodiscard]] bool finishLatency(contract::RequestId request,
                                     contract::CatalogRevision revision,
                                     std::optional<Measurements> measurements);
    void reconcileShutdown(bool stopped);
    void setNetworkStatus(contract::NetworkAvailability status);
    // M26 归还本代后冻结一次恢复意图。两步都仅发布运行事实。
    [[nodiscard]] bool finishNetworkRelease(bool stopped);
    [[nodiscard]] bool finishNetworkResume(std::optional<contract::RuntimeGeneration> generation,
                                           std::optional<std::string_view> error = {});
    [[nodiscard]] bool beginSessionExit(contract::RuntimeGeneration generation, bool guard);
    void finishSessionExit(bool stopped);
    [[nodiscard]] bool finishFallback(contract::RuntimeGeneration generation, contract::NodeId from,
                                      contract::NodeId target);
    [[nodiscard]] bool finishInterruption(contract::RuntimeGeneration generation,
                                          contract::NodeId active, bool stopped);
    [[nodiscard]] std::optional<contract::RoutingProfileSummary> profile(std::uint64_t id) const {
        for (const auto& item : snapshot_.routingProfiles)
            if (item.id == id)
                return item;
        return {};
    }
    [[nodiscard]] std::uint64_t defaultProfileId() const {
        return snapshot_.defaultRoutingProfileId;
    }
    [[nodiscard]] contract::RouteMode routeMode() const { return snapshot_.routeMode; }
    [[nodiscard]] std::optional<contract::SceneId> selectedScene() const {
        return snapshot_.selectedScene;
    }
    [[nodiscard]] contract::RouteMode sceneMode(contract::SceneId id) const {
        return snapshot_.sceneModes.at(static_cast<std::size_t>(id));
    }
    [[nodiscard]] std::uint64_t activeProfileId() const { return snapshot_.activeRoutingProfileId; }
    [[nodiscard]] std::optional<contract::RuntimeGeneration> onlineProfileGeneration() const {
        return snapshot_.onlineProfileActivationAvailable ? activeGeneration() : std::nullopt;
    }
    [[nodiscard]] contract::DesktopSnapshot snapshot() const { return snapshot_; }
    [[nodiscard]] contract::SdkInstanceId instance() const { return instance_; }
    [[nodiscard]] bool catalogAvailable() const { return snapshot_.catalogAvailable; }
    [[nodiscard]] bool releaseUnconfirmed() const {
        return snapshot_.connectionState == contract::ConnectionState::fault &&
               snapshot_.proxyLeaseState == contract::ProxyLeaseState::unknown;
    }
    [[nodiscard]] bool confirmedOffline() const {
        return snapshot_.connectionState == contract::ConnectionState::off &&
               snapshot_.proxyLeaseState == contract::ProxyLeaseState::none &&
               !snapshot_.connectionEnabled && !snapshot_.activeNodeId;
    }
    [[nodiscard]] contract::CatalogRevision catalogRevision() const {
        return snapshot_.catalogRevision;
    }
    [[nodiscard]] contract::RuntimeRevision runtimeRevision() const {
        return snapshot_.runtimeRevision;
    }
    // 借用同一发布点的分组，只能在本次决策中读取，不能跨越下一次发布。
    [[nodiscard]] std::span<const contract::NodeGroup>
    publishedGroups(contract::CatalogRevision revision) const {
        if (!catalogAvailable() || revision != catalogRevision())
            return {};
        return snapshot_.nodeGroups;
    }
    [[nodiscard]] const contract::NodeGroup* publishedGroup(contract::CatalogRevision revision,
                                                            contract::GroupId id) const;
    [[nodiscard]] bool settled() const { return snapshot_.pendingRequestIds.empty(); }
    [[nodiscard]] contract::RequestResult find(contract::SdkInstanceId instance,
                                               contract::RequestId request) const;
    [[nodiscard]] contract::Subscription
    subscribe(contract::SubscribeToDesktopEvents request,
              std::function<void(contract::DesktopEvent)> receive);

    static constexpr std::size_t historyLimit = 32;
    static constexpr std::size_t resultLimit = 16;

private:
    struct FrozenSource {
        contract::SubscriptionId id;
        std::uint64_t updatedAtUtc{};
    };
    struct RefreshBatch {
        contract::CatalogRevision catalogRevision;
        contract::RuntimeRevision runtimeRevision;
        std::vector<FrozenSource> sources;
        std::vector<contract::SubscriptionRefreshResult> results;
    };
    struct Request {
        contract::CommandPayload payload;
        std::uint64_t ingressSequence;
        std::optional<contract::CommandReceipt> receipt{};
        std::vector<ReceiptReceiver> waiting{};
        bool cancellable{};
        bool onlineAppend{};
        std::optional<RefreshBatch> batch{};
        std::optional<contract::SubscriptionId> checkingSource{};
    };
    class Receiver;
    // 入口可并发读取实例，不能与决策队列整份替换快照共用同一内存位置。
    const contract::SdkInstanceId instance_;
    std::chrono::steady_clock::time_point connectedAt_{};
    contract::DesktopSnapshot snapshot_;
    std::function<void(contract::RuntimeGeneration)> changeGeneration_;
    std::optional<contract::NodeId> previousNode_;
    std::optional<contract::RuntimeStateReconciled> sessionExit_;
    mutable std::mutex registryMutex_;
    std::uint64_t nextIngress_{};
    std::map<contract::RequestId, Request> requests_;
    std::deque<contract::DesktopEvent> history_;
    std::vector<std::unique_ptr<Receiver>> receivers_;
    void publish(contract::DesktopEvent event, contract::DesktopSnapshot next, bool withCatalog);
    [[nodiscard]] bool finish(contract::RequestResult result, contract::DesktopSnapshot next,
                              bool withCatalog);
};

} // namespace nuclearboat::sdk::application
