// M26 · 串行裁定 SDK 入口与退出条件。宿主比队列和所有回调长寿。
// 验证　desktop-requests.unit-tests.cpp、B05-sdk-application-to-contract.integration-tests.cpp
#pragma once

#include "desktop-commands.hpp"
#include "desktop-events.hpp"
#include "desktop-queries.hpp"
#include "ports/active-exit-check.hpp"
#include "ports/node-latency-probe.hpp"
#include "ports/preference-store.hpp"
#include "ports/session-start.hpp"

#include <functional>
#include <memory>
#include <stop_token>

namespace nuclearboat::sdk::application {

class ActivityJournal;
class HourlyTrafficHistory;
class OfflineCatalog;
class TrafficSampleSource;
using PauseClock = std::function<std::uint64_t()>;

// 只在 SDK 内观察提交至发布的交界。观察不携带目录原文，不得阻塞决策线程。
enum class CatalogPublicationStage { beforePublish, afterPublish };
using CatalogPublicationObserver = std::function<void(CatalogPublicationStage)>;

// 每组发布后在目录执行线程观察交接点。停止与取消均打断等待，不占用决策线程。
using SourceObserver = std::function<void(contract::SubscriptionId, std::stop_token)>;

class DesktopRequests final : public contract::DesktopCommands,
                              public contract::DesktopQueries,
                              public contract::DesktopEvents {
public:
    // stopSession 由 M25 绑定 M15。只有确认会话已安全结束才能返回 true。
    explicit DesktopRequests(std::function<bool()> stopSession);
    // 非空目录移交专属工作线程。只在停止、核查与最后一次发布完成后批准宿主退出。
    DesktopRequests(std::function<bool()> stopSession, std::unique_ptr<OfflineCatalog> catalog);
    // 需等待外部状态的启动必须绑定 worker，决策线程仅接收完成回执。
    DesktopRequests(std::function<bool()> stopSession, std::unique_ptr<OfflineCatalog> catalog,
                    std::function<SessionStartReceipt(const SessionStartRequest&)> startSession,
                    CatalogPublicationObserver observe = {}, ProbeService probes = {},
                    std::unique_ptr<PreferenceStore> preferences = {},
                    SessionExecution execution = SessionExecution::immediate,
                    std::shared_ptr<TrafficSampleSource> traffic = {},
                    SourceObserver afterSource = {}, ActiveExitCheck checks = {},
                    PauseClock clock = {}, std::shared_ptr<ActivityJournal> journal = {},
                    std::shared_ptr<HourlyTrafficHistory> history = {});
    ~DesktopRequests() override;
    [[nodiscard]] contract::QueryHandle
    runQuery(contract::GetTrafficStats,
             std::function<void(contract::TrafficStatsReply)> receive) override;
    [[nodiscard]] contract::QueryHandle
    runQuery(contract::ListProxyLogs,
             std::function<void(contract::ActivityLogReply)> receive) override;
    [[nodiscard]] contract::QueryHandle
    runQuery(contract::ListDnsLogs,
             std::function<void(contract::ActivityLogReply)> receive) override;

    // 各入口异步交付。若独立通知额度也已用尽，入口仅同步回报拒绝或已裁定的回执，
    // 不等待队列腾空。回调始终在锁外执行，调用方须在提交前建立关联并排队转发。
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override;
    [[nodiscard]] contract::QueryHandle
    runQuery(contract::GetDesktopSnapshot query,
             std::function<void(contract::SnapshotReply)> receive) override;
    [[nodiscard]] contract::QueryHandle
    runQuery(contract::GetRequestResult query,
             std::function<void(contract::RequestResultReply)> receive) override;
    [[nodiscard]] contract::QueryHandle
    runQuery(contract::GetConnectionDetails query,
             std::function<void(contract::ConnectionDetailsReply)> receive) override;
    [[nodiscard]] contract::QueryHandle
    runQuery(contract::PredictDomainRoute query,
             std::function<void(contract::QueryReply<contract::DomainRoutePrediction>)> receive)
        override;
    [[nodiscard]] contract::QueryHandle
    runQuery(contract::GetRoutingProfile query,
             std::function<void(contract::QueryReply<contract::RoutingProfileDetails>)> receive)
        override;
    [[nodiscard]] contract::QueryHandle
    runQuery(contract::GetNodeDetails query,
             std::function<void(contract::NodeDetailsReply)> receive) override;
    [[nodiscard]] contract::QueryHandle
    runQuery(contract::PreviewImport query,
             std::function<void(contract::PreviewReply)> receive) override;
    [[nodiscard]] contract::Subscription
    subscribeToDesktopEvents(contract::SubscribeToDesktopEvents request,
                             std::function<void(contract::DesktopEvent)> receive) override;
    [[nodiscard]] contract::Subscription
    subscribeToTelemetry(contract::SubscribeToTelemetry request,
                         std::function<void(contract::ConnectionRateSample)> receive) override;

    // 同一宿主轮次合并。回调只投递放行通知，宿主线程随后回收 SDK。
    void beginDesktopShutdown(std::function<void()> onReady);
    // 受管执行端按实际绑定代次投递退出。过期、重复报告均不触发归还。
    void reportSessionExit(contract::RuntimeGeneration generation, SessionExit reason);
    // 时钟调整或宿主唤醒，实际恢复仍只由决策队列裁定。
    void checkResumeDeadline();
    // 平台观察只投递事实，决策线程按单调时标停止相关网络任务。
    void reportNetworkStatus(NetworkSample sample);
    // 仅供受管上游故障信号。手动测速和 UI 命令没有此入口。
    void reportExitConcern(contract::RuntimeGeneration generation, contract::NodeId active);

private:
    class DecisionQueue;
    std::unique_ptr<DecisionQueue> queue_;
};

} // namespace nuclearboat::sdk::application
