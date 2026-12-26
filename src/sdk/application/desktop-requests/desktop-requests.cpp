// M26 · SDK 单一决策队列。关闭与退出有独立入口，查询和解绑不会重放写入。
// 验证　desktop-requests.unit-tests.cpp、B05-sdk-application-to-contract.integration-tests.cpp
#include "desktop-requests.hpp"

#include "activity-journal.hpp"
#include "connection-telemetry.hpp"
#include "desktop-preferences.hpp"
#include "desktop-state-stream.hpp"
#include "error-codes.hpp"
#include "fallback-selection.hpp"
#include "hourly-traffic-history.hpp"
#include "latency-batch.hpp"
#include "network-resume.hpp"
#include "network-work-gate.hpp"
#include "offline-catalog.hpp"
#include "pause-schedule.hpp"
#include "session-admission.hpp"
#include <set>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace nuclearboat::sdk::application {
using namespace contract;
using foundation::ErrorCode;
using foundation::stableCode;
namespace {

template <class Callback, class... Args> bool deliver(Callback& callback, Args&&... args) noexcept {
    try {
        callback(std::forward<Args>(args)...);
        return true;
    } catch (...) {
        // 接收者失效不能改变已受理的操作。M12 可按原标识查询已发布结果。
        return false;
    }
}

// 预览和编辑详情共用显式双向表。未知值不得被默认为 HTTP。
constexpr std::pair<PasswordProtocol, LocalPasswordProtocol> passwordProtocolBindings[]{
    {PasswordProtocol::Http, LocalPasswordProtocol::Http},
    {PasswordProtocol::Socks5, LocalPasswordProtocol::Socks5},
    {PasswordProtocol::ShadowsocksAes128Gcm, LocalPasswordProtocol::ShadowsocksAes128Gcm},
    {PasswordProtocol::TrojanTls, LocalPasswordProtocol::TrojanTls},
};
std::string protocolSummary(const OfflineNode& node) {
    if (!node.vless)
        return passwordProtocolName(node.passwordProtocol);
    std::string text = "VLESS";
    if (node.vless->vision)
        text += " / XTLS-RPRX-VISION";
    else if (node.vless->tls)
        text += " / TLS";
    return text;
}

struct InitialDesktopState {
    OfflineSnapshot catalog;
    std::optional<DesktopPreferences> preferences;
};

struct PreferenceFailure {
    ErrorCode reason;
    std::optional<DesktopPreferences> verified;
};

struct ActivityCleared {
    std::uint64_t removed;
};
using CatalogOutcome =
    std::variant<std::monostate, InitialDesktopState, OfflineSnapshot, OfflineNodeDetails,
                 HttpPreview, DemoPlan, ProbePlan, DesktopPreferences, PreferenceFailure,
                 ExportReceipt, RoutingProfileDetails, DomainRoutePrediction, TrafficStats,
                 ActivityLogPage, ActivityCleared, ErrorCode>;

struct PreviewWait {
    std::atomic_bool waiting{true};
    std::stop_source stop;
};

std::optional<DemoPolicy> demoPolicy(const PreviewImport& request) {
    const auto policy = request.demoConflictPolicy();
    if (!policy)
        return {};
    switch (*policy) {
    case NodeListConflictPolicy::skip:
        return DemoPolicy::Skip;
    case NodeListConflictPolicy::overwriteProtocol:
        return DemoPolicy::Overwrite;
    case NodeListConflictPolicy::autoRename:
        return DemoPolicy::Rename;
    }
    return {};
}

// M28 与公开协议各自拥有枚举。只在边界转换，任何一方变更序号必须重新审核映射。
static_assert(static_cast<DesktopLanguage>(Language::Default) == DesktopLanguage::Default &&
              static_cast<DesktopLanguage>(Language::SimplifiedChinese) ==
                  DesktopLanguage::SimplifiedChinese &&
              static_cast<DesktopLanguage>(Language::English) == DesktopLanguage::English);
static_assert(static_cast<DesktopUpdateFrequency>(UpdateFrequency::Manual) ==
                  DesktopUpdateFrequency::Manual &&
              static_cast<DesktopUpdateFrequency>(UpdateFrequency::Hours6) ==
                  DesktopUpdateFrequency::Hours6 &&
              static_cast<DesktopUpdateFrequency>(UpdateFrequency::Daily) ==
                  DesktopUpdateFrequency::Daily &&
              static_cast<DesktopUpdateFrequency>(UpdateFrequency::Weekly) ==
                  DesktopUpdateFrequency::Weekly);
static_assert(static_cast<DesktopLogRetention>(LogRetention::Off) == DesktopLogRetention::Off &&
              static_cast<DesktopLogRetention>(LogRetention::Hours24) ==
                  DesktopLogRetention::Hours24 &&
              static_cast<DesktopLogRetention>(LogRetention::Days7) == DesktopLogRetention::Days7 &&
              static_cast<DesktopLogRetention>(LogRetention::Days30) ==
                  DesktopLogRetention::Days30);
static_assert(static_cast<DesktopProbeMethod>(ProbeMethod::Tcp) == DesktopProbeMethod::Tcp &&
              static_cast<DesktopProbeMethod>(ProbeMethod::Http) == DesktopProbeMethod::Http &&
              static_cast<DesktopProbeMethod>(ProbeMethod::Icmp) == DesktopProbeMethod::Icmp);

std::optional<DesktopPreferences> projectPreferences(const PreferenceSnapshot& value) {
    const auto& fields = value.values;
    const DesktopPreferences result{
        value.preferenceRevision,
        static_cast<DesktopLanguage>(fields.language),
        static_cast<DesktopUpdateFrequency>(fields.profileUpdate),
        static_cast<DesktopUpdateFrequency>(fields.subscriptionUpdate),
        static_cast<DesktopUpdateFrequency>(fields.regionDatabaseUpdate),
        fields.vpnReminder,
        fields.gentlePolicy,
        fields.excludeRoute,
        static_cast<DesktopLogRetention>(fields.logRetention),
        static_cast<DesktopProbeMethod>(fields.probeMethod),
        fields.lightMode};
    if (!result.valid())
        return {};
    return result;
}

std::optional<DesktopPreferences> readConfirmedPreferences(PreferenceStore& store) noexcept {
    try {
        if (const auto value = store.readPreferences())
            return projectPreferences(*value);
    } catch (...) {
        // 不以默认值覆盖尚未核实的持久化偏好。
    }
    return {};
}

CatalogOutcome loadDesktopState(OfflineCatalog& owner, PreferenceStore* preferences) {
    // 先由目录完成存储初始化。偏好不可读只关闭该能力，不丢失已载入的节点。
    auto catalog = owner.load();
    if (auto error = std::get_if<ErrorCode>(&catalog))
        return *error;
    InitialDesktopState initial{std::get<OfflineSnapshot>(std::move(catalog)), {}};
    if (preferences)
        initial.preferences = readConfirmedPreferences(*preferences);
    return initial;
}

std::variant<DesktopPreferences, ErrorCode> savePreferenceChange(PreferenceStore& store,
                                                                 DesktopPreferences published,
                                                                 UpdateDesktopPreferences update) {
    auto current = store.readPreferences();
    if (!current)
        return ErrorCode::Unavailable;
    if (projectPreferences(*current) != published)
        return ErrorCode::Conflict;
    const auto expected = expectedPreferences(published, update);
    if (!expected)
        return ErrorCode::Conflict;
    // 以同版整行值为底稿，保留本次请求未修改的偏好。
    auto values = current->values;
    values.language = static_cast<Language>(expected->language);
    values.profileUpdate = static_cast<UpdateFrequency>(expected->profileUpdate);
    values.subscriptionUpdate = static_cast<UpdateFrequency>(expected->subscriptionUpdate);
    values.regionDatabaseUpdate = static_cast<UpdateFrequency>(expected->regionDatabaseUpdate);
    values.vpnReminder = expected->vpnReminder;
    values.gentlePolicy = expected->gentlePolicy;
    values.excludeRoute = expected->excludeRoute;
    values.lightMode = expected->lightMode;
    values.logRetention = static_cast<LogRetention>(expected->logRetention);
    values.probeMethod = static_cast<ProbeMethod>(expected->probeMethod);
    const auto pending = preparePreferences(*current, update.expectedPreferenceRevision, values);
    if (!pending || projectPreferences(*pending) != expected)
        return ErrorCode::Conflict;
    const auto readback = store.savePreferences(update.expectedPreferenceRevision, *pending);
    if (!readback || !confirmPreferences(*current, *pending, *readback))
        return ErrorCode::Unavailable;
    return *expected;
}

CatalogOutcome updatePreferences(PreferenceStore& store, DesktopPreferences published,
                                 UpdateDesktopPreferences update) {
    auto reason = ErrorCode::Unavailable;
    try {
        const auto result = savePreferenceChange(store, published, update);
        if (auto confirmed = std::get_if<DesktopPreferences>(&result))
            return *confirmed;
        reason = std::get<ErrorCode>(result);
    } catch (...) {
        // 端口异常也不能排除提交已落盘，走相同的只读核查。
    }
    // 另一个实例可能已写入，或仅保存回执丢失。核查结果只校准版本，不重试写入。
    return PreferenceFailure{reason, readConfirmedPreferences(store)};
}

template <class Result> CatalogOutcome outcome(Result result) {
    return std::visit([](auto value) -> CatalogOutcome { return value; }, std::move(result));
}

ControlMode runtimeMode(RouteMode mode) {
    if (mode == RouteMode::direct)
        return ControlMode::Direct;
    return mode == RouteMode::proxy ? ControlMode::Global : ControlMode::Rule;
}

RouteMode publicMode(ControlMode mode) {
    if (mode == ControlMode::Direct)
        return RouteMode::direct;
    return mode == ControlMode::Global ? RouteMode::proxy : RouteMode::profile;
}

PredictedRoute publicAction(LocalRouteAction action) {
    switch (action) {
    case LocalRouteAction::proxy:
        return PredictedRoute::proxy;
    case LocalRouteAction::direct:
        return PredictedRoute::direct;
    case LocalRouteAction::reject:
        return PredictedRoute::reject;
    case LocalRouteAction::unknown:
        return PredictedRoute::unknown;
    }
    return PredictedRoute::unknown;
}

DesktopStateStream::CatalogProjection project(OfflineSnapshot value) {
    DesktopStateStream::CatalogProjection result{
        CatalogRevision{value.catalogRevision}, RuntimeRevision{value.runtimeRevision}, {}, {}};
    result.routeMode = publicMode(value.routeMode);
    result.fallbackEnabled = value.fallbackEnabled;
    if (value.fallbackGroupId)
        result.fallbackGroupId = GroupId{*value.fallbackGroupId};
    if (value.selectedScene)
        result.selectedScene = static_cast<SceneId>(*value.selectedScene);
    std::ranges::transform(value.sceneModes, result.sceneModes.begin(), publicMode);
    if (value.selected) {
        result.selectedNodeId = NodeId{*value.selected};
    }
    // 本地组固定为 1，订阅按首次提交顺序展示。组内顺序跟随来源。
    std::map<std::uint64_t, std::size_t> groupSlots;
    if (std::ranges::any_of(value.nodes, [](const auto& node) { return !node.subscriptionId; })) {
        groupSlots.emplace(0, 0);
        result.nodeGroups.push_back({GroupId{1}, "本地", {}});
    }
    for (auto& source : value.subscriptions) {
        groupSlots.emplace(source.id, result.nodeGroups.size());
        result.nodeGroups.push_back({GroupId{source.id},
                                     std::move(source.name),
                                     {},
                                     SubscriptionId{source.id},
                                     {},
                                     source.updatedAtUtc});
    }
    for (auto& node : value.nodes) {
        auto& group = result.nodeGroups.at(groupSlots.at(node.subscriptionId));
        group.nodes.push_back(
            {NodeId{node.id}, std::move(node.name), protocolSummary(node), node.favorite});
    }
    result.routingProfiles.reserve(value.profiles.size());
    for (auto& profile : value.profiles) {
        result.routingProfiles.push_back(
            {profile.id, std::move(profile.name), profile.updatedAtUtc, profile.sizeBytes});
        if (profile.id == value.defaultProfileId)
            result.defaultRoutingProfileId = profile.id;
        if (profile.id == value.activeProfileId)
            result.activeRoutingProfileId = profile.id;
    }
    return result;
}

std::optional<CatalogVersions> expectedVersions(const CommandPayload& payload) {
    return std::visit(
        [](const auto& value) -> std::optional<CatalogVersions> {
            if constexpr (requires {
                              value.catalogRevision.value;
                              value.runtimeRevision.value;
                          }) {
                return CatalogVersions{value.catalogRevision.value, value.runtimeRevision.value};
            }
            return std::nullopt;
        },
        payload);
}

CatalogOutcome executeCatalog(OfflineCatalog& catalog, const CommandPayload& payload) {
    if (auto release = std::get_if<ReleaseImportPreview>(&payload)) {
        if (!catalog.discard(release->token.value)) {
            return ErrorCode::StaleCatalog;
        }
        return std::monostate{};
    }
    auto versions = expectedVersions(payload);
    if (!versions) {
        return ErrorCode::Unsupported;
    }
    if (auto commit = std::get_if<CommitImport>(&payload)) {
        if (commit->subscription)
            return outcome(catalog.commitSubscription(commit->token.value, *versions));
        if (commit->routingProfile)
            return outcome(catalog.commitProfile(commit->token.value, *versions));
        if (commit->demoList) {
            if (auto error = catalog.commitDemoNodeList(commit->token.value, *versions))
                return *error;
            return std::monostate{};
        }
        return outcome(catalog.commit(commit->token.value, *versions));
    }
    if (auto select = std::get_if<SelectNode>(&payload)) {
        return outcome(catalog.select(select->nodeId.value, *versions));
    }
    if (auto rename = std::get_if<RenameNodeSubscription>(&payload)) {
        return outcome(catalog.renameSubscription(rename->subscriptionId.value, rename->displayName,
                                                  *versions));
    }
    if (auto favorite = std::get_if<SetNodeFavorite>(&payload)) {
        return outcome(catalog.favorite(favorite->nodeId.value, favorite->favorite, *versions));
    }
    if (std::holds_alternative<ClearAllNodes>(payload)) {
        return outcome(catalog.clear(*versions));
    }
    return ErrorCode::Unsupported;
}

} // namespace

class DesktopRequests::DecisionQueue {
    using Task = std::function<void()>;
    struct PendingExport {
        std::stop_source stop;
        std::optional<RequestId> cancellation;
    };
    struct CancellableChange {
        RequestId target;
        std::stop_source cancel;
        std::optional<RequestId> reply{};
        bool refreshing{};
    };
    // 决策线程独占游标。组顺序和 M27 的发布校验均取自受理时同一版快照。
    struct RefreshBatch {
        RequestId id;
        std::optional<RuntimeGeneration> generation;
        std::vector<SubscriptionId> sources{};
        std::size_t cursor{};
        std::stop_source cancel{};
        std::optional<RequestId> reply{};
    };
    struct CatalogJob {
        std::function<CatalogOutcome(OfflineCatalog&)> run;
        std::function<void(CatalogOutcome)> complete;
        // 默认只撤销排队中的写入。在线订阅在运行变更阶段有独立的撤销信号。
        std::optional<RequestId> cancellable{};
        std::optional<PreviewToken> importToken{};
        // 测量准备只读，取消时直接撤掉队列项，已交给目录线程的完成值按原 ID 丢弃。
        std::optional<RequestId> measurement{};
        bool requiresOfflineCatalog{true};
        std::optional<RuntimeGeneration> onlineGeneration{};
        std::optional<std::stop_source> interruption{};
        std::optional<CancellableChange> change{};
        std::optional<ClearActivityLogs> logGrant{};

        // 不移走已受理的确认。把原队列位置改成释放，避免排在后面的请求用同一令牌写入。
        // 仍占原任务额度，清理完成前不能发布目标已取消。
        void replaceWithRelease(ErrorCode reason) {
            cancellable.reset();
            interruption.reset();
            change.reset();
            run = [token = importToken->value, reason](OfflineCatalog& catalog) -> CatalogOutcome {
                catalog.discard(token);
                return reason;
            };
        }
    };
    static constexpr std::size_t commandLimit = 64;
    static constexpr std::size_t readLimit = 64;
    static constexpr std::size_t notificationLimit = 256;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool draining_{};
    std::deque<Task> ordinary_;
    std::deque<Task> stops_;
    std::size_t queuedNotifications_{};
    Task shutdown_;
    bool shutdownRequested_{};
    std::size_t queuedWrites_{};
    std::size_t queuedCleanup_{};
    std::size_t queuedReads_{};
    std::function<bool()> stopSession_;
    bool closing_{};
    bool drainedBeforeShutdown_{};
    bool sessionStopped_{};
    bool ready_{};
    SessionAdmission session_;
    const SessionExecution execution_;
    std::optional<SessionStartRequest> pendingStart_;
    std::optional<RequestId> startCancellation_;
    std::set<std::uint64_t> exitsDuringStart_;
    std::vector<RequestId> deferredStops_;
    std::atomic_size_t reservedStops_{};
    Task onReady_;
    ConnectionTelemetry telemetry_;
    DesktopStateStream stream_;
    std::unique_ptr<PreferenceStore> preferences_;
    bool preferencePending_{};
    CatalogPublicationObserver observePublication_;
    bool repairingPublication_{};
    bool verifyingPublication_{};
    ProbeService probes_;
    LatencyBatch batch_;
    std::optional<RequestId> measuring_;
    CatalogRevision measuredRevision_{};
    std::map<std::uint64_t, std::jthread> probesInFlight_;
    // 工作线程只有一个任务槽。完成值有独立槽，即使普通读写满载也能交回决策队列。
    std::condition_variable_any catalogChanged_;
    std::optional<CatalogJob> catalogWork_;
    Task catalogCompleted_;
    std::deque<CatalogJob> catalogPending_;
    std::deque<Task> firstSnapshots_;
    bool loading_{};
    bool catalogBusy_{};
    bool cleanupRequested_{};
    bool catalogClosed_{};
    const bool canExport_;
    const bool canSelectOnline_;
    const bool canAppendOnline_;
    const bool canSubscribeOnline_;
    const bool canRefresh_;
    const SourceObserver afterSource_;
    std::optional<RefreshBatch> refreshBatch_;
    const std::function<bool(OnlineSelection, std::stop_token)> preflight_;
    std::map<RequestId, std::jthread> preparations_;
    std::optional<std::stop_source> ongoingChange_;
    bool applyingFallback_{};
    std::optional<CancellableChange> executingChange_;
    std::optional<std::stop_source> unconfirmedChange_;
    bool verificationOwnsChange_{};
    bool exitDuringChange_{};
    // 决策线程仅保留在途任务的停止信号及关联的取消请求，结果仍以 M27 为准。
    std::map<RequestId, PendingExport> exports_;
    std::stop_source closeTransfers_;
    // 最后构造、最先回收，保证已接收任务执行期间其依赖仍然存活。
    const ActiveExitCheck checks_;
    std::shared_ptr<ActivityJournal> journal_;
    PauseSchedule pause_;
    NetworkWorkGate networkUpdates_; // mutex_ 保护。仅决策线程消费。
    bool networkOffline_{};
    NetworkResume reconnect_;
    bool networkReleasePending_{}, resumingNetwork_{};
    bool networkResumeAllowed_{true}; // 旧装配未注入观察时保持 D22 的到期行为。
    std::stop_source networkTransfers_;
    std::uint64_t resumingPause_{};
    std::optional<RequestId> manualResume_;
    bool clockChanged_{};  // 由 mutex_ 保护，合并重复唤醒。
    bool concernQueued_{}; // mutex_ 保护，重复故障信号不堆积。
    std::jthread exitCheckWorker_;
    std::jthread startWorker_;
    std::jthread catalogWorker_;
    std::jthread worker_;

    void runCatalog(std::stop_token stop, std::unique_ptr<OfflineCatalog> catalog) {
        for (;;) {
            CatalogJob job;
            {
                std::unique_lock lock(mutex_);
                if (!catalogChanged_.wait(lock, stop, [&] { return catalogWork_.has_value(); })) {
                    return;
                }
                job = std::move(*catalogWork_);
                catalogWork_.reset();
            }
            CatalogOutcome result;
            try {
                result = job.run(*catalog);
            } catch (...) {
                result = catalog->settled() ? ErrorCode::Internal : ErrorCode::Unconfirmed;
            }
            {
                std::lock_guard lock(mutex_);
                catalogCompleted_ = [complete = std::move(job.complete),
                                     result = std::move(result)]() mutable {
                    complete(std::move(result));
                };
            }
            changed_.notify_one();
        }
    }

    bool catalogHeadReady() const {
        if (catalogPending_.empty())
            return false;
        const auto request = catalogPending_.front().cancellable;
        return !request || !preparations_.contains(*request);
    }

    void cancelPreparations() {
        for (auto& [id, task] : preparations_)
            task.request_stop();
    }

    // 只读阶段可以倒序完成。始终占用原队列位置，准备结果没有独立写权限。
    void prepareSelection(CatalogJob& job, RequestId id, const SelectNode& target,
                          RuntimeGeneration generation) {
        job.requiresOfflineCatalog = false;
        job.onlineGeneration = generation;
        job.interruption.emplace();
        const OnlineSelection plan{
            generation.value, target.catalogRevision.value, target.runtimeRevision.value,
            stream_.snapshot().activeNodeId.value_or(*stream_.selectedNode()).value,
            target.nodeId.value};
        // 直连只改变下次使用的目标，不能向代理发送探测，也不能将目标当成实际出口。
        if (stream_.routeMode() == RouteMode::direct) {
            job.run = [plan, token = job.interruption->get_token()](OfflineCatalog& catalog) {
                return outcome(catalog.selectDirect(plan.toNodeId,
                                                    {plan.catalogRevision, plan.runtimeRevision},
                                                    plan.generation, token));
            };
            return;
        }
        auto failure = std::make_shared<std::optional<ErrorCode>>();
        job.run = [plan, failure, token = job.interruption->get_token()](
                      OfflineCatalog& catalog) -> CatalogOutcome {
            if (*failure)
                return **failure;
            return outcome(catalog.selectOnline(plan.toNodeId,
                                                {plan.catalogRevision, plan.runtimeRevision},
                                                plan.generation, token, plan));
        };
        if (plan.fromNodeId == plan.toNodeId)
            return;
        try {
            preparations_.try_emplace(id, [this, id, plan, failure](std::stop_token token) {
                bool ok = false;
                try {
                    ok = preflight_ && preflight_(plan, token);
                } catch (...) {
                    // 端口错误不透出地址，尚未写入运行状态。
                }
                {
                    std::lock_guard lock(mutex_);
                    ordinary_.push_back([this, id, failure, ok, token] {
                        if (token.stop_requested())
                            *failure = ErrorCode::Cancelled;
                        else if (!ok)
                            *failure = ErrorCode::Unavailable;
                        preparations_.erase(id);
                    });
                }
                changed_.notify_one();
            });
        } catch (...) {
            *failure = ErrorCode::Unavailable;
        }
    }

    void startCatalogJob() {
        auto job = std::move(catalogPending_.front());
        catalogPending_.pop_front();
        if (job.cancellable) {
            if (!job.change)
                stream_.markCancellable(*job.cancellable, false);
            const bool expired =
                job.onlineGeneration && job.onlineGeneration != stream_.activeGeneration();
            if (closing_ || expired ||
                (job.requiresOfflineCatalog &&
                 (!stream_.catalogAvailable() || !stream_.confirmedOffline()))) {
                const auto reason = closing_  ? ErrorCode::Cancelled
                                    : expired ? ErrorCode::StaleRuntime
                                              : ErrorCode::Unavailable;
                if (!job.importToken) {
                    job.complete(reason);
                    return;
                }
                stream_.markCancellable(*job.cancellable, false);
                job.replaceWithRelease(reason);
            }
        }
        if (job.interruption) {
            ongoingChange_ = std::move(job.interruption);
            executingChange_ = std::move(job.change);
            job.complete = [this, complete = std::move(job.complete)](CatalogOutcome result) {
                if (executingChange_)
                    stream_.markCancellable(executingChange_->target, false);
                complete(std::move(result));
                settleChangeCancellation();
                if (!verificationOwnsChange_)
                    finishOnlineChange();
            };
        }
        {
            std::lock_guard lock(mutex_);
            catalogBusy_ = true;
            catalogWork_ = std::move(job);
        }
        catalogChanged_.notify_one();
    }

    void run() noexcept {
        try {
            runDecisions();
        } catch (...) {
            // 队列基础设施本身失效时不能跨线程抛出或批准退出。
        }
    }

    void runDecisions() {
        for (;;) {
            Task next;
            const auto wait = networkResumeAllowed_ ? pause_.remaining() : std::nullopt;
            {
                std::unique_lock lock(mutex_);
                const auto ready = [&] {
                    return shutdown_ || !stops_.empty() || networkUpdates_.pending() ||
                           clockChanged_ || catalogCompleted_ ||
                           (!catalogBusy_ && ((draining_ && !startWorker_.joinable() &&
                                               !exitCheckWorker_.joinable() &&
                                               probesInFlight_.empty() && preparations_.empty()) ||
                                              catalogHeadReady())) ||
                           !ordinary_.empty();
                };
                if (wait)
                    changed_.wait_for(lock, *wait, ready);
                else
                    changed_.wait(lock, ready);
                if (shutdown_) {
                    next = std::exchange(shutdown_, {});
                } else if (!stops_.empty()) {
                    next = std::move(stops_.front());
                    stops_.pop_front();
                } else if (networkUpdates_.pending()) {
                    next = [this, state = networkUpdates_.consume()] { applyNetworkStatus(state); };
                } else if (clockChanged_ || (wait && (wait->count() == 0 || !ready()))) {
                    clockChanged_ = false;
                    next = [this] { resumeIfDue(); };
                } else if (catalogCompleted_) {
                    catalogBusy_ = false;
                    next = std::exchange(catalogCompleted_, {});
                } else if (!catalogBusy_ && catalogHeadReady()) {
                    next = [this] { startCatalogJob(); };
                } else if (!ordinary_.empty()) {
                    next = std::move(ordinary_.front());
                    ordinary_.pop_front();
                } else {
                    return;
                }
            }
            try {
                next();
                // 已写入而尚未发布时，必须先取得同一次提交的最终目录，不能冻结旧选择。
                if (networkReleasePending_ && !closing_ && !ongoingChange_ &&
                    !repairingPublication_ && !verifyingPublication_)
                    releaseForNetwork();
                if (measuring_ &&
                    (!stream_.catalogAvailable() || measuredRevision_ != stream_.catalogRevision()))
                    finishMeasurement();
                finishShutdown();
            } catch (...) {
                // 无法推断失败任务是否已产生副作用，保留后续状态核查与恢复入口。
                closing_ = true;
                reconnect_.cancel();
                pause_.cancel();
                sessionStopped_ = false;
                stream_.reconcileShutdown(false);
            }
        }
    }

    void cancelExitCheck() {
        if (exitCheckWorker_.joinable())
            exitCheckWorker_.request_stop();
    }

    bool stop() noexcept {
        cancelExitCheck();
        if (unconfirmedChange_)
            unconfirmedChange_->request_stop();
        try {
            return stopSession_ && stopSession_();
        } catch (...) {
            // M15 的确认未到达时保留故障，不将未知当成已经归还。
            return false;
        }
    }

    void publishVerification(OfflineSnapshot verified) {
        if (!verified.verifiedCommit || *verified.verifiedCommit == CommitState::Unknown) {
            return;
        }
        const auto status = *verified.verifiedCommit == CommitState::Committed
                                ? CatalogCommitStatus::committed
                                : CatalogCommitStatus::notCommitted;
        stream_.reconcileCatalog(project(std::move(verified)), status);
    }

    void finishShutdown() {
        if (!closing_ || !drainedBeforeShutdown_ || ready_ || catalogBusy_ ||
            !catalogPending_.empty() || !preparations_.empty() || !probesInFlight_.empty() ||
            exitCheckWorker_.joinable() || !stream_.settled()) {
            return;
        }
        if (!catalogClosed_) {
            if (!cleanupRequested_) {
                cleanupRequested_ = true;
                catalogPending_.push_back(
                    {[](OfflineCatalog& catalog) -> CatalogOutcome {
                         catalog.discardPreviews();
                         if (!catalog.settled()) {
                             return outcome(catalog.reconcile());
                         }
                         return std::monostate{};
                     },
                     [this](CatalogOutcome result) {
                         if (auto value = std::get_if<OfflineSnapshot>(&result)) {
                             publishVerification(std::move(*value));
                         }
                         catalogClosed_ = !std::holds_alternative<ErrorCode>(result);
                     }});
            }
            return;
        }
        if (sessionStopped_) {
            ready_ = true;
            auto notify = std::exchange(onReady_, {});
            deliver(notify);
        }
    }

    bool canReplaceSource(SubscriptionId target) const {
        return canRefresh_ &&
               std::ranges::any_of(stream_.publishedGroups(stream_.catalogRevision()),
                                   [target](const auto& group) {
                                       const auto recovery = group.recoveryAction();
                                       return group.subscriptionId == target &&
                                              (recovery == RecoveryAction::retry ||
                                               recovery == RecoveryAction::replaceSource);
                                   });
    }

    // 范围只从已发布目录恢复，确认窗口不能自报需要移除的节点集合。
    static const NodeRemovalConfirmation* removalConsent(const CommandPayload& payload) {
        if (const auto* clear = std::get_if<ClearAllNodes>(&payload))
            return &clear->confirmation;
        if (const auto* remove = std::get_if<DeleteNodeSubscription>(&payload))
            return &remove->confirmation;
        return nullptr;
    }

    std::optional<bool> removalStop(const NodeRemovalConfirmation& consent) const {
        const auto state = stream_.snapshot();
        if (consent.generation != state.runtimeGeneration ||
            consent.selectedNodeId != state.selectedNodeId ||
            consent.activeNodeId != state.activeNodeId ||
            consent.catalogRevision != state.catalogRevision ||
            consent.runtimeRevision != state.runtimeRevision ||
            (!stream_.confirmedOffline() && !stream_.activeGeneration()))
            return {};
        std::vector<std::uint64_t> affected;
        for (const auto& group : state.nodeGroups) {
            if (consent.subscriptionId && group.subscriptionId != consent.subscriptionId)
                continue;
            for (const auto& node : group.nodes)
                affected.push_back(node.nodeId.value);
        }
        if (affected.empty())
            return {};
        const auto number = [](const auto& id) -> std::optional<std::uint64_t> {
            if (id)
                return id->value;
            return {};
        };
        return removalRequiresStop(number(consent.subscriptionId), affected,
                                   number(state.selectedNodeId), number(state.activeNodeId),
                                   state.connectionEnabled);
    }

    std::optional<ErrorCode> validate(const DesktopCommand& command, std::uint64_t ingress) const {
        if (!command.validPayload()) {
            return ErrorCode::InvalidInput;
        }
        if (ready_ || (closing_ && !command.isStop())) {
            return ErrorCode::RequestClosing;
        }
        if (std::holds_alternative<RetryProxyRelease>(command.payload) && !closing_ &&
            !stream_.releaseUnconfirmed())
            return ErrorCode::Conflict;
        if (command.isStop()) {
            return {};
        }
        if (networkOffline_ &&
            (std::holds_alternative<SetConnectionEnabled>(command.payload) ||
             std::holds_alternative<ResumeConnection>(command.payload) ||
             std::holds_alternative<TestNodeLatency>(command.payload) ||
             std::holds_alternative<RefreshNodeSubscription>(command.payload) ||
             std::holds_alternative<RefreshAllNodeSubscriptions>(command.payload) ||
             std::holds_alternative<ReplaceNodeSubscriptionSource>(command.payload) ||
             (stream_.activeGeneration() && expectedVersions(command.payload))))
            return ErrorCode::Unavailable;
        if (networkReleasePending_)
            return ErrorCode::Busy;
        if (auto resume = std::get_if<ResumeConnection>(&command.payload)) {
            const auto& state = stream_.snapshot();
            if (pendingStart_ || ongoingChange_)
                return ErrorCode::Busy;
            if (session_.superseded(ingress) || !state.validPause() ||
                resume->pauseId != state.pauseId || !state.catalogAvailable ||
                pause_.remaining().value_or(std::chrono::milliseconds{}).count() == 0)
                return ErrorCode::StaleRuntime;
            return {};
        }
        if (auto request = std::get_if<PauseConnection>(&command.payload)) {
            if (catalogBusy_ || pendingStart_ || ongoingChange_ || !catalogPending_.empty() ||
                refreshBatch_ || repairingPublication_)
                return ErrorCode::Busy;
            if (session_.superseded(ingress) ||
                stream_.activeGeneration() != request->runtimeGeneration)
                return ErrorCode::StaleRuntime;
            return {};
        }
        if (auto update = std::get_if<UpdateDesktopPreferences>(&command.payload)) {
            const auto published = stream_.preferences();
            if (!published)
                return ErrorCode::Unavailable;
            if (published->preferenceRevision != update->expectedPreferenceRevision)
                return ErrorCode::Conflict;
            if (preferencePending_)
                return ErrorCode::Busy;
            return {};
        }
        if (repairingPublication_ &&
            !std::holds_alternative<ReleaseImportPreview>(command.payload) &&
            !std::holds_alternative<CancelRequest>(command.payload))
            return ErrorCode::Busy;
        if (refreshBatch_ && !std::holds_alternative<CancelRequest>(command.payload) &&
            !std::holds_alternative<ReleaseImportPreview>(command.payload))
            return ErrorCode::Busy;
        // 停止可能先于早已入队的启动或换线执行。旧换线不可被解释为新的离线改选。
        if ((std::holds_alternative<SetConnectionEnabled>(command.payload) ||
             std::holds_alternative<SelectNode>(command.payload) ||
             std::holds_alternative<RefreshNodeSubscription>(command.payload) ||
             std::holds_alternative<ActivateRoutingProfile>(command.payload) ||
             std::holds_alternative<ReplaceNodeSubscriptionSource>(command.payload) ||
             std::holds_alternative<RefreshAllNodeSubscriptions>(command.payload)) &&
            session_.superseded(ingress))
            return ErrorCode::StaleRuntime;
        if (auto start = std::get_if<SetConnectionEnabled>(&command.payload)) {
            if (!session_.available()) {
                return ErrorCode::Unsupported;
            }
            if (pendingStart_ || catalogBusy_ || !catalogPending_.empty()) {
                return ErrorCode::Busy;
            }
            if (!stream_.catalogAvailable() || !stream_.confirmedOffline()) {
                return ErrorCode::Unavailable;
            }
            if (start->catalogRevision != stream_.catalogRevision()) {
                return ErrorCode::StaleCatalog;
            }
            if (start->runtimeRevision != stream_.runtimeRevision()) {
                return ErrorCode::StaleRuntime;
            }
            if (stream_.selectedNode() != start->nodeId) {
                return ErrorCode::Conflict;
            }
            return {};
        }
        if (const auto* test = std::get_if<TestNodeLatency>(&command.payload))
            return validateTest(*test);
        if (!catalogWorker_.joinable()) {
            return ErrorCode::Unsupported;
        }
        if (auto cancel = std::get_if<CancelRequest>(&command.payload)) {
            if (!stream_.find(command.sdkInstanceId, cancel->targetRequestId).cancellable) {
                return ErrorCode::Conflict;
            }
            return {};
        }
        if (std::holds_alternative<ReleaseImportPreview>(command.payload)) {
            // 释放不检查目录版本，且有独立余量，仍按原顺序与核销互斥。
            return {};
        }
        if (std::holds_alternative<ClearActivityLogs>(command.payload)) {
            if (catalogPending_.size() >= commandLimit)
                return ErrorCode::Busy;
            return {};
        }
        if (const auto* list = std::get_if<ExportNodeList>(&command.payload)) {
            if (!stream_.catalogAvailable())
                return ErrorCode::Unavailable;
            if (list->catalogRevision != stream_.catalogRevision())
                return ErrorCode::StaleCatalog;
            if (stream_.publishedGroups(list->catalogRevision).empty())
                return ErrorCode::InvalidInput;
            return {};
        }
        if (pendingStart_) {
            return ErrorCode::Busy;
        }
        // 只有受控端口支持的操作才能在已核实的运行代次上准备。
        const bool onlineSelection = std::holds_alternative<SelectNode>(command.payload) &&
                                     stream_.onlineSelectionGeneration().has_value();
        const auto* commit = std::get_if<CommitImport>(&command.payload);
        const bool onlineAppend = commit && !commit->demoList && !commit->routingProfile &&
                                  (commit->subscription ? stream_.onlineSubscriptionGeneration()
                                                        : stream_.onlineAppendGeneration());
        const auto* refresh = std::get_if<RefreshNodeSubscription>(&command.payload);
        const auto* all = std::get_if<RefreshAllNodeSubscriptions>(&command.payload);
        const auto* replace = std::get_if<ReplaceNodeSubscriptionSource>(&command.payload);
        const auto* activation = std::get_if<ActivateRoutingProfile>(&command.payload);
        const auto* defaultChange = std::get_if<SetDefaultRoutingProfile>(&command.payload);
        const auto* mode = std::get_if<SetRouteMode>(&command.payload);
        const auto* mapping = std::get_if<SetSceneRouteMode>(&command.payload);
        const auto* removal = removalConsent(command.payload);
        const auto* fallback = std::get_if<SetFallbackPolicy>(&command.payload);
        if (applyingFallback_)
            return ErrorCode::Busy;
        if ((all || replace || activation || defaultChange || mode || mapping || fallback ||
             (removal && (removal->subscriptionId || stream_.activeGeneration()))) &&
            (catalogBusy_ || !catalogPending_.empty() || ongoingChange_))
            return ErrorCode::Busy;
        if (!stream_.catalogAvailable() ||
            (!stream_.confirmedOffline() && !onlineSelection && !onlineAppend &&
             !(removal && stream_.activeGeneration()) &&
             !((activation || defaultChange || mode || mapping || fallback) &&
               stream_.onlineProfileGeneration()) &&
             !((refresh || all || replace) && stream_.onlineSubscriptionGeneration()))) {
            return ErrorCode::Unavailable;
        }
        const auto expected = expectedVersions(command.payload);
        if (!expected) {
            return ErrorCode::Unsupported;
        }
        if (expected->catalogRevision != stream_.catalogRevision().value) {
            return ErrorCode::StaleCatalog;
        }
        if (expected->runtimeRevision != stream_.runtimeRevision().value) {
            return ErrorCode::StaleRuntime;
        }
        if (removal) {
            const auto stopFirst = removalStop(*removal);
            if (!stopFirst)
                return ErrorCode::Conflict;
            if (!*stopFirst && stream_.activeGeneration() && !stream_.onlineProfileGeneration())
                return ErrorCode::Unavailable;
        }
        if (fallback) {
            const auto state = stream_.snapshot();
            if (fallback->fallbackEnabled &&
                (!state.selectedNodeId ||
                 (fallback->groupId &&
                  !stream_.publishedGroup(state.catalogRevision, *fallback->groupId))))
                return ErrorCode::InvalidInput;
            if (fallback->fallbackEnabled == state.fallbackEnabled &&
                fallback->groupId == state.fallbackGroupId)
                return ErrorCode::Conflict;
        }
        if (mapping && stream_.sceneMode(mapping->sceneId) == mapping->routeMode)
            return ErrorCode::Conflict;
        if (mode && mode->sceneId == stream_.selectedScene() &&
            (mode->sceneId || mode->routeMode == stream_.routeMode()))
            return ErrorCode::Conflict;
        if (defaultChange) {
            if (!stream_.profile(defaultChange->profileId))
                return ErrorCode::InvalidInput;
            if (defaultChange->profileId == stream_.defaultProfileId())
                return ErrorCode::Conflict;
        }
        if (activation) {
            if (activation->requireDefault && activation->profileId != stream_.defaultProfileId())
                return ErrorCode::Conflict;
            if (!stream_.profile(activation->profileId))
                return ErrorCode::InvalidInput;
            if (stream_.activeProfileId() == activation->profileId)
                return ErrorCode::Conflict;
        }
        if (replace && !canReplaceSource(replace->subscriptionId))
            return ErrorCode::Conflict;
        if (refresh || all) {
            if (!canRefresh_)
                return ErrorCode::Unsupported;
            if (!std::ranges::any_of(stream_.publishedGroups(stream_.catalogRevision()),
                                     [refresh](const auto& group) {
                                         return group.subscriptionId &&
                                                (!refresh ||
                                                 group.subscriptionId == refresh->subscriptionId);
                                     }))
                return ErrorCode::InvalidInput;
        }
        if (onlineSelection) {
            if (preparations_.size() >= 4)
                return ErrorCode::Busy;
            const auto target = std::get<SelectNode>(command.payload).nodeId;
            if (!stream_.selectedNode() ||
                !std::ranges::any_of(stream_.publishedGroups(stream_.catalogRevision()),
                                     [target](const auto& group) {
                                         return std::ranges::find(group.nodes, target,
                                                                  &NodeSummary::nodeId) !=
                                                group.nodes.end();
                                     }))
                return ErrorCode::InvalidInput;
        }
        return {};
    }

    void queueNextSource() {
        const auto& batch = *refreshBatch_;
        const auto source = batch.sources.at(batch.cursor);
        const auto previous = batch.cursor ? batch.sources[batch.cursor - 1] : SubscriptionId{};
        CatalogVersions expected{stream_.catalogRevision().value, stream_.runtimeRevision().value};
        catalogPending_.push_front(
            {[this, previous, source, expected, generation = batch.generation,
              stop = ongoingChange_->get_token(),
              cancel = batch.cancel.get_token()](OfflineCatalog& owner) -> CatalogOutcome {
                 if (previous.valid() && afterSource_) {
                     std::stop_source interrupted;
                     const auto wake = [&] { interrupted.request_stop(); };
                     std::stop_callback stopping(stop, wake);
                     std::stop_callback cancelling(cancel, wake);
                     afterSource_(previous, interrupted.get_token());
                 }
                 if (stop.stop_requested() || cancel.stop_requested())
                     return std::monostate{};
                 return outcome(owner.refreshSubscription(
                     source.value, expected, generation ? generation->value : 0, stop, cancel));
             },
             [this](CatalogOutcome result) { completeSource(std::move(result)); }});
    }

    bool publishUpdatedSource(SubscriptionId source, OfflineSnapshot snapshot) {
        bool published{};
        try {
            if (observePublication_)
                observePublication_(CatalogPublicationStage::beforePublish);
            published = stream_.publishSource(refreshBatch_->id, {source, RefreshStatus::succeeded},
                                              project(std::move(snapshot)));
            if (published && observePublication_)
                observePublication_(CatalogPublicationStage::afterPublish);
        } catch (...) {
            // 已发布的组不可因观察端失败而再次投递。
        }
        return published;
    }

    void completeSource(CatalogOutcome result, std::optional<CatalogVersions> repairing = {}) {
        auto& batch = *refreshBatch_;
        const auto source = batch.sources.at(batch.cursor);
        SubscriptionRefreshResult fact{source, RefreshStatus::skipped};
        if (auto* value = std::get_if<OfflineSnapshot>(&result)) {
            const CatalogVersions committed{value->catalogRevision, value->runtimeRevision};
            if (publishUpdatedSource(source, std::move(*value))) {
                fact.refreshStatus = RefreshStatus::succeeded;
            } else if (!repairing) {
                // 条件写已经提交，修复仅重建该版本，不能再次下载或重载。
                repairingPublication_ = true;
                catalogPending_.push_front({[committed](OfflineCatalog& owner) {
                                                return outcome(owner.rebuildPublication(committed));
                                            },
                                            [this, committed](CatalogOutcome verified) {
                                                repairingPublication_ = false;
                                                completeSource(std::move(verified), committed);
                                            }});
                return;
            }
        }
        if (fact.refreshStatus != RefreshStatus::succeeded) {
            const auto* error = std::get_if<ErrorCode>(&result);
            if (repairing || (error && *error == ErrorCode::Unconfirmed))
                fact = {source, RefreshStatus::checking, RecoveryAction::verify};
            else if (error && *error == ErrorCode::Cancelled)
                fact.refreshStatus = RefreshStatus::cancelled;
            else if (error)
                fact = {source, RefreshStatus::failed, RecoveryAction::retry};
            if (!stream_.publishSource(batch.id, fact)) {
                // 代次失效后的晚到结果不能覆盖后来的目录。
                fact = {source, RefreshStatus::skipped};
                (void)stream_.publishSource(batch.id, fact);
            }
        }
        ++batch.cursor;
        const bool checking = fact.refreshStatus == RefreshStatus::checking;
        const bool cancelled = fact.refreshStatus == RefreshStatus::cancelled ||
                               fact.refreshStatus == RefreshStatus::skipped;
        if (!checking && !cancelled && !batch.cancel.stop_requested() &&
            !ongoingChange_->stop_requested() && batch.cursor < batch.sources.size()) {
            queueNextSource();
            return;
        }
        const bool interrupted = cancelled || batch.cursor < batch.sources.size();
        stream_.markCancellable(batch.id, false);
        for (; batch.cursor < batch.sources.size(); ++batch.cursor)
            (void)stream_.publishSource(batch.id,
                                        {batch.sources[batch.cursor], RefreshStatus::skipped});
        (void)stream_.finishRefreshBatch(batch.id);
        returnCommandSlot(false);
        if (batch.reply) {
            if (interrupted)
                finishCatalog(*batch.reply, std::monostate{});
            else
                finishCatalog(*batch.reply, ErrorCode::Conflict);
            returnCommandSlot(true);
        }
        refreshBatch_.reset();
        if (checking)
            verifyCatalogCommit(repairing);
        if (!verificationOwnsChange_)
            finishOnlineChange();
    }

    bool publishCommit(RequestId id, OfflineSnapshot value) {
        try {
            if (observePublication_)
                observePublication_(CatalogPublicationStage::beforePublish);
            if (!stream_.finishCatalog(stream_.instance(), id, project(std::move(value))))
                return false;
            if (observePublication_)
                observePublication_(CatalogPublicationStage::afterPublish);
            return true;
        } catch (...) {
            // 快照可能已经与终态一起冻结。先查原请求，不能用重发覆盖已发布结果。
            return stream_.find(stream_.instance(), id).status == RequestStatus::succeeded;
        }
    }

    void verifyCatalogCommit(std::optional<CatalogVersions> committed = {}) {
        // 未知提交的核查可能要回退控制写。在核查回执前不移交服务，避免与归还交错。
        verifyingPublication_ = true;
        const bool ownsChange = !committed && ongoingChange_.has_value();
        if (ownsChange) {
            verificationOwnsChange_ = true;
            unconfirmedChange_ = ongoingChange_;
        }
        catalogPending_.push_front({[committed](OfflineCatalog& catalog) {
                                        return outcome(committed
                                                           ? catalog.rebuildPublication(*committed)
                                                           : catalog.reconcile());
                                    },
                                    [this, ownsChange](CatalogOutcome verified) {
                                        verifyingPublication_ = false;
                                        if (auto value = std::get_if<OfflineSnapshot>(&verified))
                                            publishVerification(std::move(*value));
                                        if (ownsChange) {
                                            if (stream_.catalogAvailable())
                                                unconfirmedChange_.reset();
                                            verificationOwnsChange_ = false;
                                            finishOnlineChange();
                                        }
                                    }});
    }

    // 只有原请求确认已撤销，才给取消请求成功终态。若已提交，先等投影修复。
    void settleChangeCancellation() {
        if (!executingChange_ || repairingPublication_)
            return;
        auto change = std::exchange(executingChange_, {});
        if (!change->reply)
            return;
        const auto original = stream_.find(stream_.instance(), change->target);
        if (original.status == RequestStatus::cancelled)
            finishCatalog(*change->reply, std::monostate{});
        else
            finishCatalog(*change->reply, ErrorCode::Conflict);
        returnCommandSlot(true);
    }

    void repairPublication(RequestId id, CatalogVersions versions) {
        repairingPublication_ = true;
        // 只读核查在目录线程执行。等待期间优先停止仍可更新 M27 中的真实连接状态。
        catalogPending_.push_front(
            {[versions](OfflineCatalog& catalog) {
                 return outcome(catalog.rebuildPublication(versions));
             },
             [this, id, versions](CatalogOutcome checked) {
                 repairingPublication_ = false;
                 auto* value = std::get_if<OfflineSnapshot>(&checked);
                 if (value && publishCommit(id, std::move(*value))) {
                     settleChangeCancellation();
                     return;
                 }
                 // 单次发布修复预算耗尽。原结果只终结一次，后续证据通过独立恢复事件交付。
                 if (stream_.finishCatalog(stream_.instance(), id, {},
                                           stableCode(ErrorCode::Unconfirmed)))
                     verifyCatalogCommit(versions);
                 settleChangeCancellation();
             }});
    }

    void finishCatalog(RequestId id, CatalogOutcome result) {
        if (auto value = std::get_if<OfflineSnapshot>(&result)) {
            const CatalogVersions versions{value->catalogRevision, value->runtimeRevision};
            if (!publishCommit(id, std::move(*value)))
                repairPublication(id, versions);
            return;
        }
        std::optional<std::string_view> failure;
        if (auto error = std::get_if<ErrorCode>(&result))
            failure = stableCode(*error);
        if (stream_.finishCatalog(stream_.instance(), id, {}, failure) &&
            failure == stableCode(ErrorCode::Unconfirmed) && !closing_)
            verifyCatalogCommit();
    }

    void returnCommandSlot(bool cleanup) {
        std::lock_guard lock(mutex_);
        --(cleanup ? queuedCleanup_ : queuedWrites_);
    }

    void finishStart(SessionAdmission::Result outcome) {
        const RequestId request{pendingStart_->requestId};
        const auto ingress = pendingStart_->ingressSequence;
        pendingStart_.reset();
        std::optional<RuntimeGeneration> generation;
        std::optional<std::string_view> error;
        if (auto value = std::get_if<std::uint64_t>(&outcome)) {
            generation = RuntimeGeneration{*value};
        } else {
            error = stableCode(std::get<ErrorCode>(outcome));
        }
        if (generation)
            reconnect_.connected(ingress);
        if (std::exchange(resumingNetwork_, false)) {
            if (!stream_.finishNetworkResume(generation, error) && generation) {
                sessionStopped_ = stop();
                stream_.reconcileShutdown(sessionStopped_);
            }
            return;
        }
        if (auto pause = std::exchange(resumingPause_, 0)) {
            const auto manual = std::exchange(manualResume_, {});
            if (manual)
                returnCommandSlot(false);
            if (!stream_.finishAutoResume(pause, generation, error, manual) && generation) {
                sessionStopped_ = stop();
                stream_.reconcileShutdown(sessionStopped_);
            }
            return;
        }
        const bool published = stream_.finishStart(stream_.instance(), request, generation, error);
        returnCommandSlot(false);
        if (!published) {
            // 确认与当前投影不一致时保留故障，禁止把未确认副作用当作断开。
            (void)stream_.finishStart(stream_.instance(), request, {},
                                      stableCode(ErrorCode::Unconfirmed));
        }
    }

    void recheckAfterStop() {
        if (!sessionStopped_ || closing_ || !unconfirmedChange_ || verificationOwnsChange_ ||
            stream_.catalogAvailable())
            return;
        // 运行变更已在停止前查过一次，但回执仍不可见。归还后以同一 changeId 再查一次。
        // stop() 已撤销恢复原计划的资格。消费标记防止连续断开重复发起核查。
        unconfirmedChange_.reset();
        verifyCatalogCommit();
    }

    void settleDeferredStops() {
        for (const auto stopId : deferredStops_)
            (void)stream_.finishStop(stream_.instance(), stopId, sessionStopped_);
        deferredStops_.clear();
        reservedStops_ = 0;
        if (closing_)
            stream_.reconcileShutdown(sessionStopped_);
        recheckAfterStop();
    }

    // 运行变更与归还共享一个执行权。停止抢占意图，但不能同在途控制写并行操作服务。
    void finishOnlineChange() {
        ongoingChange_.reset();
        if (!closing_ && !exitDuringChange_ && deferredStops_.empty())
            return;
        networkReleasePending_ = false;
        sessionStopped_ = stop();
        if (std::exchange(exitDuringChange_, false))
            stream_.finishSessionExit(sessionStopped_);
        settleDeferredStops();
    }

    void completeWorkerStart(SessionAdmission::Result outcome) {
        // 回执到达才允许访问该代的归还对象。即使执行者忽略取消并返回成功，
        // 本队列已经登记的停止、关闭或取消仍优先于晚到成功。
        const bool cancelled = startWorker_.get_stop_token().stop_requested();
        startWorker_.join();
        const auto generation = std::get_if<std::uint64_t>(&outcome);
        const bool exited = generation && exitsDuringStart_.contains(*generation);
        exitsDuringStart_.clear();
        if (!cancelled) {
            if (exited) {
                sessionStopped_ = stop();
                finishStart(sessionStopped_ ? ErrorCode::Unavailable : ErrorCode::Unconfirmed);
                return;
            }
            finishStart(outcome);
            return;
        }
        sessionStopped_ = stop();
        finishStart(sessionStopped_ ? ErrorCode::Cancelled : ErrorCode::Unconfirmed);
        if (auto cancel = std::exchange(startCancellation_, {})) {
            std::optional<std::string_view> failure;
            if (!sessionStopped_)
                failure = stableCode(ErrorCode::Unconfirmed);
            (void)stream_.finishCatalog(stream_.instance(), *cancel, {}, failure);
            returnCommandSlot(true);
        }
        settleDeferredStops();
    }

    void resumeOnNetwork() {
        if (closing_ || !reconnect_.pending() || !networkResumeAllowed_ || pendingStart_ ||
            stream_.snapshot().connectionState != ConnectionState::waitingNetwork)
            return;
        // 和用户命令共享单调序号，但不会登记第二条用户请求。
        pendingStart_ = reconnect_.take(stream_.nextOperationId().value);
        if (!pendingStart_) {
            (void)stream_.finishNetworkResume({}, stableCode(ErrorCode::Unavailable));
            return;
        }
        resumingNetwork_ = true;
        executeStart(RequestId{pendingStart_->requestId});
    }

    void releaseForNetwork() {
        networkReleasePending_ = false;
        sessionStopped_ = stop();
        // 运行写及提交核查均已结束，只允许从最新确认的目录建立计划。
        if (!stream_.activeGeneration() || !stream_.finishNetworkRelease(sessionStopped_)) {
            reconnect_.cancel();
            stream_.reconcileShutdown(sessionStopped_);
            recheckAfterStop();
            return;
        }
        if (!sessionStopped_) {
            reconnect_.cancel();
            return;
        }
        if (!reconnect_.arm(stream_.selectedNode()->value, stream_.catalogRevision().value,
                            stream_.runtimeRevision().value, runtimeMode(stream_.routeMode()))) {
            stream_.reconcileShutdown(true);
            return;
        }
        // 归还过程中平台可能已重新联网。排在已入队的停止之后再消费一次。
        if (networkResumeAllowed_) {
            std::lock_guard lock(mutex_);
            ordinary_.push_back([this] { resumeOnNetwork(); });
        }
    }

    void applyNetworkStatus(NetworkState state) {
        if (closing_)
            return;
        networkOffline_ = state == NetworkState::Offline;
        networkResumeAllowed_ = state == NetworkState::Online;
        // 已交给工作者的自动恢复也依赖在线事实。稍后再上线不能重新认可旧任务。
        if (state == NetworkState::Unknown &&
            (resumingNetwork_ || (resumingPause_ && !manualResume_)) && startWorker_.joinable())
            startWorker_.request_stop();
        if (networkOffline_) {
            networkTransfers_.request_stop();
            const auto current = stream_.snapshot();
            if (current.connectionState == ConnectionState::on && current.runtimeGeneration &&
                current.proxyLeaseState == ProxyLeaseState::held) {
                networkReleasePending_ = true;
                if (ongoingChange_)
                    ongoingChange_->request_stop();
            }
            cancelExitCheck();
            cancelPreparations();
            finishMeasurement();
            if (refreshBatch_)
                refreshBatch_->cancel.request_stop();
            if (executingChange_ && executingChange_->refreshing)
                executingChange_->cancel.request_stop();
            for (auto& job : catalogPending_) {
                if (job.change && job.change->refreshing)
                    job.change->cancel.request_stop();
                if (job.onlineGeneration && job.interruption)
                    job.interruption->request_stop();
            }
            if (startWorker_.joinable())
                startWorker_.request_stop();
            else if (pendingStart_)
                finishStart(ErrorCode::Cancelled);
        } else if (networkTransfers_.stop_requested()) {
            // 已排队的预览仍持有旧令牌，恢复网络不能使其重新有效。
            networkTransfers_ = std::stop_source{};
        }
        stream_.setNetworkStatus(networkOffline_                 ? NetworkAvailability::offline
                                 : state == NetworkState::Online ? NetworkAvailability::online
                                                                 : NetworkAvailability::unknown);
        if (state == NetworkState::Online)
            resumeOnNetwork();
    }

    void resumeIfDue() {
        if (!networkResumeAllowed_)
            return;
        const auto plan = pause_.takeDue();
        if (!plan || closing_ || pendingStart_ || plan->pauseId != stream_.snapshot().pauseId)
            return;
        // 仅复用原请求的来源及停止顺序。到期本身是系统事实，无第二条用户命令或终态。
        resumingPause_ = plan->pauseId;
        pendingStart_ = plan->start;
        executeStart(RequestId{plan->start.requestId});
    }

    void executeStart(RequestId request) {
        // 已取消的旧任务可能排在新开启之前。只允许本次拥有的值通过。
        if (!pendingStart_ || pendingStart_->requestId != request.value) {
            return;
        }
        auto start = *pendingStart_;
        const auto& state = stream_.snapshot();
        const bool eligible = resumingNetwork_
                                  ? state.connectionState == ConnectionState::waitingNetwork &&
                                        state.proxyLeaseState == ProxyLeaseState::none &&
                                        networkResumeAllowed_
                              : resumingPause_ ? state.connectionState == ConnectionState::paused &&
                                                     state.pauseId == resumingPause_ &&
                                                     state.proxyLeaseState == ProxyLeaseState::none
                                               : stream_.confirmedOffline();
        if (closing_ || !eligible || !stream_.catalogAvailable() ||
            stream_.selectedNode() != NodeId{start.nodeId} ||
            stream_.catalogRevision().value != start.catalogRevision ||
            stream_.runtimeRevision().value != start.runtimeRevision) {
            finishStart(ErrorCode::Cancelled);
            return;
        }
        sessionStopped_ = false;
        if (execution_ == SessionExecution::immediate) {
            if (!resumingPause_ && !resumingNetwork_)
                stream_.markCancellable(request, false);
            finishStart(session_.start(start));
            return;
        }
        try {
            startWorker_ = std::jthread([this, start](std::stop_token token) mutable {
                start.stop = token;
                const auto outcome = session_.start(start);
                {
                    std::lock_guard lock(mutex_);
                    ordinary_.push_back([this, outcome] { completeWorkerStart(outcome); });
                }
                changed_.notify_one();
            });
        } catch (...) {
            finishStart(ErrorCode::Unavailable);
        }
    }

    std::optional<ErrorCode> validateTest(const TestNodeLatency& test) const {
        if (!probes_.execute || (stream_.activeGeneration() && !probes_.allowWhileConnected))
            return ErrorCode::Unsupported;
        if (preferences_ && !stream_.preferences())
            return ErrorCode::Unavailable;
        if (measuring_)
            return ErrorCode::Busy;
        if (!stream_.catalogAvailable())
            return ErrorCode::Unavailable;
        if (test.catalogRevision != stream_.catalogRevision())
            return ErrorCode::StaleCatalog;
        std::set<NodeId> targets;
        for (const auto& group : stream_.publishedGroups(test.catalogRevision))
            for (const auto& node : group.nodes)
                targets.insert(node.nodeId);
        for (const auto id : test.nodeIds)
            if (!targets.erase(id))
                return ErrorCode::InvalidInput;
        return {};
    }

    void finishMeasurement(std::optional<DesktopStateStream::Measurements> values = {}) {
        if (!measuring_)
            return;
        if (!values) {
            std::erase_if(catalogPending_,
                          [this](const CatalogJob& job) { return job.measurement == measuring_; });
            batch_.cancel();
            for (auto& entry : probesInFlight_)
                entry.second.request_stop();
        }
        if (stream_.finishLatency(*measuring_, measuredRevision_, std::move(values))) {
            measuring_.reset();
            returnCommandSlot(false);
        }
    }

    void dispatchSamples() {
        if (!measuring_ || !batch_.active())
            return;
        while (auto task = batch_.next(LatencyBatch::Clock::now())) {
            const auto identity = task->identity;
            try {
                probesInFlight_.try_emplace(
                    identity.sampleId, [this, work = std::move(*task)](std::stop_token stop) {
                        LatencyResult result{work.identity, LatencyStatus::Failed, {}};
                        try {
                            if (!stop.stop_requested())
                                result = probes_.execute(work, stop);
                        } catch (...) {
                            // 单次端口异常只影响该任务，不能丢掉批次名额。
                        }
                        const auto finished = LatencyBatch::Clock::now();
                        {
                            std::lock_guard lock(mutex_);
                            ordinary_.push_back([this, id = work.identity,
                                                 value = std::move(result), finished]() mutable {
                                probesInFlight_.erase(id.sampleId);
                                (void)batch_.complete(id, std::move(value), finished);
                                dispatchSamples();
                            });
                        }
                        changed_.notify_one();
                    });
            } catch (...) {
                (void)batch_.complete(identity, {identity, LatencyStatus::Unavailable, {}},
                                      LatencyBatch::Clock::now());
            }
        }
        if (auto results = batch_.takeResults()) {
            DesktopStateStream::Measurements projection;
            for (const auto& value : *results) {
                auto& sample = projection[NodeId{std::stoull(value.identity.nodeId)}];
                switch (value.latencyStatus) {
                case LatencyStatus::Success:
                    sample.milliseconds = value.latencyMs;
                    break;
                case LatencyStatus::Timeout:
                    sample.failure = MeasurementFailure::timeout;
                    break;
                case LatencyStatus::Unavailable:
                    sample.failure = MeasurementFailure::unavailable;
                    break;
                default:
                    sample.failure = MeasurementFailure::failed;
                    break;
                }
            }
            finishMeasurement(std::move(projection));
        }
    }

    void prepareMeasurement(RequestId request, TestNodeLatency test) {
        measuring_ = request;
        measuredRevision_ = test.catalogRevision;
        stream_.markCancellable(request, true);
        // 校验和受理在同一决策中完成。此处按值冻结方法，目录排队或后续偏好提交都不能改写本批。
        // 只有未装配偏好存储的固定方法服务使用自身的方法。
        const auto method = preferences_
                                ? static_cast<ProbeMethod>(stream_.preferences()->probeMethod)
                                : probes_.method;
        catalogPending_.push_back(
            {[test, method, timeout = probes_.timeout](OfflineCatalog& owner) -> CatalogOutcome {
                 ProbePlan plan{test.catalogRevision.value, test.batchId.value, method, {}};
                 plan.timeout = timeout;
                 for (const auto id : test.nodeIds) {
                     ProbeTarget target{id.value};
                     if (method != ProbeMethod::Http) {
                         auto result = owner.details(test.catalogRevision.value, id.value);
                         auto* node = std::get_if<OfflineNodeDetails>(&result);
                         if (!node || node->port < 1 || node->port > 65535)
                             return ErrorCode::StaleCatalog;
                         target.host = std::move(node->host);
                         target.port = static_cast<std::uint16_t>(node->port);
                     }
                     plan.targets.push_back(std::move(target));
                 }
                 return plan;
             },
             [this, request](CatalogOutcome prepared) {
                 if (request != measuring_)
                     return;
                 auto* plan = std::get_if<ProbePlan>(&prepared);
                 if (!plan || closing_ || !stream_.catalogAvailable() ||
                     measuredRevision_ != stream_.catalogRevision() ||
                     !batch_.begin(std::move(*plan))) {
                     finishMeasurement();
                     return;
                 }
                 dispatchSamples();
             },
             {},
             {},
             request});
    }

    void queuePreferenceWrite(RequestId id, UpdateDesktopPreferences change) {
        // 与目录写入共用出队前取消和退出栅栏。偏好本身不要求断开连接。
        preferencePending_ = true;
        stream_.markCancellable(id, true);
        CatalogJob job{[this, published = *stream_.preferences(), change](OfflineCatalog&) {
                           return updatePreferences(*preferences_, published, change);
                       },
                       [this, id](CatalogOutcome result) {
                           preferencePending_ = false;
                           if (auto confirmed = std::get_if<DesktopPreferences>(&result)) {
                               (void)stream_.finishPreferences(id, *confirmed);
                           } else if (const auto* failure =
                                          std::get_if<PreferenceFailure>(&result)) {
                               if (stream_.finishPreferences(id, {}, stableCode(failure->reason)) &&
                                   failure->verified)
                                   stream_.reconcilePreferences(id, *failure->verified);
                           } else {
                               const auto error = std::get_if<ErrorCode>(&result);
                               const auto reason = error && *error == ErrorCode::Cancelled
                                                       ? ErrorCode::Cancelled
                                                       : ErrorCode::Unavailable;
                               (void)stream_.finishPreferences(id, {}, stableCode(reason));
                           }
                           returnCommandSlot(false);
                       },
                       id};
        job.requiresOfflineCatalog = false;
        catalogPending_.push_back(std::move(job));
    }

    void finishExport(RequestId id, CatalogOutcome result) {
        auto transfer = exports_.extract(id);
        const auto* error = std::get_if<ErrorCode>(&result);
        if (const auto* receipt = std::get_if<ExportReceipt>(&result)) {
            if (!stream_.finishExport(id, NodeListExportSummary{receipt->count, receipt->bytes}))
                (void)stream_.finishExport(id, {}, stableCode(ErrorCode::Unconfirmed));
        } else {
            (void)stream_.finishExport(id, {}, stableCode(error ? *error : ErrorCode::Internal));
        }
        returnCommandSlot(false);
        if (const auto cancel = transfer.mapped().cancellation) {
            // 停止信号不是替换结果。写端确认取消，才可把独立的取消请求标为成功。
            if (error && *error == ErrorCode::Cancelled)
                finishCatalog(*cancel, std::monostate{});
            else
                finishCatalog(*cancel, ErrorCode::Conflict);
            returnCommandSlot(true);
        }
    }

    void queueActivityClear(RequestId id, ClearActivityLogs request) {
        const auto instance = stream_.instance().value;
        catalogPending_.push_back(
            {[instance, journal = journal_, request](OfflineCatalog&) -> CatalogOutcome {
                 const auto category = request.logCategory == LogCategory::proxy
                                           ? ActivityCategory::Proxy
                                           : ActivityCategory::Dns;
                 auto result = journal->clear(instance, category, request.clearToken.value);
                 if (auto count = std::get_if<std::uint64_t>(&result))
                     return ActivityCleared{*count};
                 return std::get<ActivityError>(result) == ActivityError::Invalid
                            ? ErrorCode::InvalidInput
                            : ErrorCode::Unavailable;
             },
             [this, id](CatalogOutcome result) {
                 if (auto count = std::get_if<ActivityCleared>(&result))
                     (void)stream_.finishActivityClear(id, count->removed, {});
                 else {
                     const auto error = std::get_if<ErrorCode>(&result);
                     (void)stream_.finishActivityClear(
                         id, {}, stableCode(error ? *error : ErrorCode::Internal));
                 }
                 returnCommandSlot(false);
             },
             id,
             {},
             {},
             false});
        catalogPending_.back().logGrant = request;
        stream_.markCancellable(id, true);
    }

    void queueExport(RequestId id, ExportNodeList list) {
        auto& transfer = exports_[id];
        stream_.markCancellable(id, true);
        const AuthorizedExport target{{list.writeToken.value}, stream_.instance().value};
        // 取消时保留队列位置，让写端核销一次性授权。目录线程返回前不批准退出。
        catalogPending_.push_back(
            {[target, revision = list.catalogRevision.value, stop = transfer.stop,
              closing = closeTransfers_.get_token()](OfflineCatalog& catalog) mutable {
                 std::stop_callback cancel(closing, [&] { stop.request_stop(); });
                 return outcome(catalog.exportNodes(target, revision, stop.get_token()));
             },
             [this, id](CatalogOutcome result) { finishExport(id, std::move(result)); }});
    }

    void dispatch(const DesktopCommand& command,
                  const DesktopStateStream::Registration& registration, bool cleanup) {
        std::optional<std::string_view> rejection;
        if (auto reason = validate(command, registration.ingressSequence)) {
            rejection = stableCode(*reason);
        }
        auto decision = stream_.decide(command, registration, rejection);
        if (!decision.execute && !command.isStop()) {
            returnCommandSlot(cleanup);
        }
        for (auto& receive : decision.receivers) {
            deliver(receive, decision.receipt);
        }
        if (!decision.execute) {
            return;
        }
        if (const auto* resume = std::get_if<ResumeConnection>(&command.payload)) {
            // 受理和消费都在此队列。同一 pauseId 的到期与手动恢复最多一方持有执行权。
            auto plan = pause_.takeMatching(resume->pauseId);
            if (!plan) {
                (void)stream_.finishAutoResume(
                    resume->pauseId, {}, stableCode(ErrorCode::StaleRuntime), command.requestId);
                returnCommandSlot(false);
                return;
            }
            resumingPause_ = plan->pauseId;
            manualResume_ = command.requestId;
            pendingStart_ = plan->start;
            pendingStart_->requestId = command.requestId.value;
            pendingStart_->ingressSequence = registration.ingressSequence;
            std::lock_guard lock(mutex_);
            ordinary_.push_back([this, id = command.requestId] { executeStart(id); });
            return;
        }
        if (std::holds_alternative<PauseConnection>(command.payload)) {
            const SessionStartRequest start{
                command.requestId.value,         registration.ingressSequence,
                stream_.selectedNode()->value,   stream_.catalogRevision().value,
                stream_.runtimeRevision().value, {},
                runtimeMode(stream_.routeMode())};
            cancelPreparations();
            sessionStopped_ = stop();
            const auto plan = sessionStopped_ ? pause_.arm(start) : std::nullopt;
            if (!stream_.finishPause(command.requestId, plan.has_value(), plan ? plan->pauseId : 0,
                                     plan ? plan->resumeAtUtc : 0))
                pause_.cancel();
            returnCommandSlot(false);
            return;
        }
        if (command.isStop()) {
            const bool cancellingPause =
                (stream_.snapshot().pauseId || reconnect_.pending()) && !pendingStart_;
            reconnect_.cancel();
            networkReleasePending_ = false;
            pause_.cancel();
            cancelExitCheck();
            cancelPreparations();
            session_.recordStop(registration.ingressSequence);
            if (ongoingChange_) {
                deferredStops_.push_back(command.requestId);
                ++reservedStops_;
                ongoingChange_->request_stop();
                return;
            }
            if (pendingStart_ &&
                (resumingNetwork_ || session_.superseded(pendingStart_->ingressSequence))) {
                if (startWorker_.joinable()) {
                    if (!resumingPause_ && !resumingNetwork_)
                        stream_.markCancellable(RequestId{pendingStart_->requestId}, false);
                    deferredStops_.push_back(command.requestId);
                    ++reservedStops_;
                    startWorker_.request_stop();
                    return;
                }
                finishStart(ErrorCode::Cancelled);
            }
            // 目录收尾未明时允许再查。已确认停机的轮次不重复归还或发放许可。
            if (!cancellingPause && (!closing_ || !sessionStopped_ ||
                                     !std::holds_alternative<RetryProxyRelease>(command.payload)))
                sessionStopped_ = stop();
            // 先前收尾未能查清落盘时，显式重试停止可以触发另一次只读核查。
            if (closing_) {
                cleanupRequested_ = false;
            }
            if (!stream_.finishStop(command.sdkInstanceId, command.requestId, sessionStopped_)) {
                sessionStopped_ = false;
            }
            recheckAfterStop();
            return;
        }
        bool removalStarted = false;
        if (const auto* removal = removalConsent(command.payload)) {
            const auto required = removalStop(*removal);
            if (!required) {
                finishCatalog(command.requestId, ErrorCode::Conflict);
                returnCommandSlot(cleanup);
                return;
            }
            if (*required) {
                // 归还开始即越过取消点，之后即使持久化被拒绝也不恢复连接。
                removalStarted = true;
                reconnect_.cancel();
                session_.recordStop(registration.ingressSequence);
                sessionStopped_ = stop();
                if (!stream_.releaseForRemoval(command.requestId, sessionStopped_) ||
                    !sessionStopped_) {
                    returnCommandSlot(cleanup);
                    return;
                }
            }
        }
        if (auto start = std::get_if<SetConnectionEnabled>(&command.payload)) {
            pendingStart_ = SessionStartRequest{command.requestId.value,
                                                registration.ingressSequence,
                                                start->nodeId->value,
                                                start->catalogRevision->value,
                                                start->runtimeRevision->value,
                                                {},
                                                runtimeMode(stream_.routeMode())};
            stream_.markCancellable(command.requestId, true);
            // 回执与执行分开。停止使用优先通道，回执中提交的取消也能先于启动生效。
            std::lock_guard lock(mutex_);
            ordinary_.push_back([this, id = command.requestId] { executeStart(id); });
            return;
        }
        if (const auto* test = std::get_if<TestNodeLatency>(&command.payload)) {
            prepareMeasurement(command.requestId, *test);
            return;
        }
        if (const auto* logs = std::get_if<ClearActivityLogs>(&command.payload)) {
            queueActivityClear(command.requestId, *logs);
            return;
        }
        if (auto update = std::get_if<UpdateDesktopPreferences>(&command.payload)) {
            queuePreferenceWrite(command.requestId, *update);
            return;
        }
        if (const auto* list = std::get_if<ExportNodeList>(&command.payload)) {
            queueExport(command.requestId, *list);
            return;
        }
        if (auto cancel = std::get_if<CancelRequest>(&command.payload)) {
            if (refreshBatch_ && refreshBatch_->id == cancel->targetRequestId) {
                stream_.markCancellable(refreshBatch_->id, false);
                refreshBatch_->reply = command.requestId;
                refreshBatch_->cancel.request_stop();
                return;
            }
            if (executingChange_ && executingChange_->target == cancel->targetRequestId) {
                stream_.markCancellable(cancel->targetRequestId, false);
                executingChange_->reply = command.requestId;
                executingChange_->cancel.request_stop();
                return;
            }
            if (auto it = exports_.find(cancel->targetRequestId); it != exports_.end()) {
                stream_.markCancellable(cancel->targetRequestId, false);
                it->second.cancellation = command.requestId;
                it->second.stop.request_stop();
                return;
            }
            if (measuring_ == cancel->targetRequestId) {
                finishMeasurement();
                finishCatalog(command.requestId, std::monostate{});
                returnCommandSlot(cleanup);
                return;
            }
            if (pendingStart_ && pendingStart_->requestId == cancel->targetRequestId.value) {
                if (startWorker_.joinable()) {
                    stream_.markCancellable(cancel->targetRequestId, false);
                    startCancellation_ = command.requestId;
                    startWorker_.request_stop();
                    return;
                }
                finishStart(ErrorCode::Cancelled);
                finishCatalog(command.requestId, std::monostate{});
                returnCommandSlot(cleanup);
                return;
            }
            auto job = std::ranges::find(catalogPending_, cancel->targetRequestId,
                                         &CatalogJob::cancellable);
            if (job != catalogPending_.end() && job->importToken) {
                stream_.markCancellable(*job->cancellable, false);
                job->replaceWithRelease(ErrorCode::Cancelled);
                auto complete = std::move(job->complete);
                job->complete = [this, complete = std::move(complete), id = command.requestId,
                                 cleanup](CatalogOutcome result) {
                    const bool released = std::get_if<ErrorCode>(&result) &&
                                          std::get<ErrorCode>(result) == ErrorCode::Cancelled;
                    complete(std::move(result));
                    if (released) {
                        finishCatalog(id, std::monostate{});
                    } else {
                        finishCatalog(id, ErrorCode::Internal);
                    }
                    returnCommandSlot(cleanup);
                };
                return;
            }
            if (job != catalogPending_.end()) {
                if (auto it = preparations_.find(cancel->targetRequestId);
                    it != preparations_.end())
                    it->second.request_stop();
                auto complete = std::move(job->complete);
                if (job->logGrant) {
                    // 不在决策线程读写 M29。保留原队位，确保后排同令牌命令先看到撤销。
                    const auto grant = *job->logGrant;
                    *job = CatalogJob{[journal = journal_, instance = stream_.instance().value,
                                       grant](OfflineCatalog&) -> CatalogOutcome {
                                          journal->revoke(instance,
                                                          grant.logCategory == LogCategory::proxy
                                                              ? ActivityCategory::Proxy
                                                              : ActivityCategory::Dns,
                                                          grant.clearToken.value);
                                          return std::monostate{};
                                      },
                                      [](CatalogOutcome) {}};
                } else {
                    catalogPending_.erase(job);
                }
                complete(ErrorCode::Cancelled);
                finishCatalog(command.requestId, std::monostate{});
            } else {
                finishCatalog(command.requestId, ErrorCode::Conflict);
            }
            returnCommandSlot(cleanup);
            return;
        }
        // 在途刷新只持有准备权。后来的写意图优先，过提交点的结果仍以双版本和查证为准。
        if (const auto* all = std::get_if<RefreshAllNodeSubscriptions>(&command.payload)) {
            auto& batch = refreshBatch_.emplace(
                RefreshBatch{command.requestId, stream_.onlineSubscriptionGeneration()});
            for (const auto& group : stream_.publishedGroups(all->catalogRevision))
                if (group.subscriptionId)
                    batch.sources.push_back(*group.subscriptionId);
            ongoingChange_.emplace();
            stream_.markCancellable(batch.id, true);
            queueNextSource();
            return;
        }
        if (expectedVersions(command.payload)) {
            cancelExitCheck();
            if (executingChange_ && executingChange_->refreshing)
                executingChange_->cancel.request_stop();
            for (auto& earlier : catalogPending_)
                if (earlier.change && earlier.change->refreshing)
                    earlier.change->cancel.request_stop();
        }
        const auto id = command.requestId;
        CatalogJob job{[payload = command.payload](OfflineCatalog& catalog) {
                           return executeCatalog(catalog, payload);
                       },
                       [this, id, cleanup](CatalogOutcome result) {
                           finishCatalog(id, std::move(result));
                           returnCommandSlot(cleanup);
                       }};
        if (const auto* remove = std::get_if<DeleteNodeSubscription>(&command.payload)) {
            job.onlineGeneration = stream_.onlineProfileGeneration();
            job.requiresOfflineCatalog = !job.onlineGeneration;
            // 已归还后不再允许把删除标为取消。不相关组在线重载仍可在提交前撤销。
            if (job.onlineGeneration)
                job.change.emplace(CancellableChange{id, {}});
            const auto stop =
                job.onlineGeneration ? job.interruption.emplace().get_token() : std::stop_token{};
            job.run = [group = remove->subscriptionId.value,
                       expected = *expectedVersions(command.payload),
                       generation = job.onlineGeneration, stop,
                       cancel = job.change ? job.change->cancel.get_token()
                                           : std::stop_token{}](OfflineCatalog& owner) {
                return outcome(owner.deleteSubscription(
                    group, expected, generation ? generation->value : 0, stop, cancel));
            };
        }
        if (const auto* refresh = std::get_if<RefreshNodeSubscription>(&command.payload)) {
            job.onlineGeneration = stream_.onlineSubscriptionGeneration();
            job.requiresOfflineCatalog = !job.onlineGeneration;
            const auto stop = job.interruption.emplace().get_token();
            job.change.emplace(CancellableChange{id, {}, {}, true});
            job.run = [group = refresh->subscriptionId.value,
                       expected = *expectedVersions(command.payload),
                       generation = job.onlineGeneration, stop,
                       cancel = job.change->cancel.get_token()](OfflineCatalog& owner) {
                return outcome(owner.refreshSubscription(
                    group, expected, generation ? generation->value : 0, stop, cancel));
            };
        }
        const auto* mode = std::get_if<SetRouteMode>(&command.payload);
        const auto* mapping = std::get_if<SetSceneRouteMode>(&command.payload);
        if (const auto* policy = std::get_if<SetFallbackPolicy>(&command.payload)) {
            job.onlineGeneration = stream_.onlineProfileGeneration();
            job.requiresOfflineCatalog = !job.onlineGeneration;
            job.change.emplace(CancellableChange{id, {}});
            const auto stop = job.interruption.emplace().get_token();
            std::optional<std::uint64_t> group;
            if (policy->groupId)
                group = policy->groupId->value;
            job.run = [enabled = policy->fallbackEnabled, group,
                       expected = *expectedVersions(command.payload),
                       generation = job.onlineGeneration, stop,
                       cancel = job.change->cancel.get_token()](OfflineCatalog& owner) {
                return outcome(owner.setFallbackPolicy(
                    enabled, group, expected, generation ? generation->value : 0, stop, cancel));
            };
        }
        if (mode || mapping) {
            job.onlineGeneration = stream_.onlineProfileGeneration();
            job.requiresOfflineCatalog = !job.onlineGeneration;
            job.change.emplace(CancellableChange{id, {}});
            const auto stop = job.interruption.emplace().get_token();
            const auto target = mapping         ? mapping->routeMode
                                : mode->sceneId ? stream_.sceneMode(*mode->sceneId)
                                                : mode->routeMode;
            std::optional<std::size_t> scene;
            if (mapping || mode->sceneId)
                scene = static_cast<std::size_t>(mapping ? mapping->sceneId : *mode->sceneId);
            job.run = [target = runtimeMode(target), scene, editing = mapping != nullptr,
                       expected = *expectedVersions(command.payload),
                       generation = job.onlineGeneration, stop,
                       cancel = job.change->cancel.get_token()](OfflineCatalog& owner) {
                const auto live = generation ? generation->value : 0;
                if (editing)
                    return outcome(
                        owner.setSceneRouteMode(*scene, target, expected, live, stop, cancel));
                return outcome(owner.setRouteMode(target, expected, live, stop, cancel, scene));
            };
        }
        if (const auto* change = std::get_if<SetDefaultRoutingProfile>(&command.payload)) {
            job.onlineGeneration = stream_.onlineProfileGeneration();
            job.requiresOfflineCatalog = !job.onlineGeneration;
            job.run = [profile = change->profileId,
                       expected = *expectedVersions(command.payload)](OfflineCatalog& owner) {
                return outcome(owner.setDefaultProfile(profile, expected));
            };
        }
        if (const auto* activation = std::get_if<ActivateRoutingProfile>(&command.payload)) {
            job.onlineGeneration = stream_.onlineProfileGeneration();
            job.requiresOfflineCatalog = !job.onlineGeneration;
            job.change.emplace(CancellableChange{id, {}});
            const auto stop = job.interruption.emplace().get_token();
            job.run = [profile = activation->profileId,
                       expected = *expectedVersions(command.payload),
                       generation = job.onlineGeneration, stop,
                       cancel = job.change->cancel.get_token()](OfflineCatalog& owner) {
                return outcome(owner.activateProfile(
                    profile, expected, generation ? generation->value : 0, stop, cancel));
            };
        }
        if (const auto* replacement =
                std::get_if<ReplaceNodeSubscriptionSource>(&command.payload)) {
            job.importToken = replacement->previewToken;
            job.onlineGeneration = stream_.onlineSubscriptionGeneration();
            job.requiresOfflineCatalog = !job.onlineGeneration;
            job.change.emplace(CancellableChange{id, {}});
            const auto stop = job.interruption.emplace().get_token();
            job.run = [target = replacement->subscriptionId.value, token = job.importToken->value,
                       expected = *expectedVersions(command.payload),
                       generation = job.onlineGeneration, stop,
                       cancel = job.change->cancel.get_token()](OfflineCatalog& owner) {
                return outcome(owner.replaceSubscription(
                    target, token, expected, generation ? generation->value : 0, stop, cancel));
            };
        }
        if (const auto* selection = std::get_if<SelectNode>(&command.payload)) {
            if (const auto generation = stream_.onlineSelectionGeneration())
                prepareSelection(job, id, *selection, *generation);
        }
        if (!std::holds_alternative<ReleaseImportPreview>(command.payload)) {
            if (const auto* commit = std::get_if<CommitImport>(&command.payload)) {
                job.importToken = commit->token;
                if (const auto generation = commit->subscription
                                                ? stream_.onlineSubscriptionGeneration()
                                                : stream_.onlineAppendGeneration()) {
                    // 校验阶段已经排除其它导入类型。队列执行前再次校验代次，过期只释放原令牌。
                    job.requiresOfflineCatalog = false;
                    job.onlineGeneration = generation;
                    const auto stop = job.interruption.emplace().get_token();
                    if (commit->subscription)
                        job.change.emplace(CancellableChange{id, {}});
                    const auto cancel =
                        job.change ? job.change->cancel.get_token() : std::stop_token{};
                    job.run = [subscription = commit->subscription, token = commit->token.value,
                               cancel, expected = *expectedVersions(command.payload),
                               generation = generation->value, stop](OfflineCatalog& owner) {
                        if (subscription)
                            return outcome(owner.commitSubscriptionOnline(
                                token, expected, generation, stop, cancel));
                        return outcome(owner.commitOnline(token, expected, generation, stop));
                    };
                }
            }
            job.cancellable = id;
            stream_.markCancellable(id, !removalStarted);
        }
        catalogPending_.push_back(std::move(job));
    }

    // 通知占独立额度，但与普通工作保持先后顺序，避免持续的过载回执饿死退出栅栏。
    // 入队方已持有 mutex_。取出时归还额度后才调用外部接收方。
    void queueNotification(Task task) {
        ordinary_.push_back([this, task = std::move(task)] {
            {
                std::lock_guard lock(mutex_);
                --queuedNotifications_;
            }
            task();
        });
        ++queuedNotifications_;
    }

public:
    DecisionQueue(std::function<bool()> stopSession, std::unique_ptr<OfflineCatalog> catalog,
                  SessionAdmission::Start startSession, CatalogPublicationObserver observe,
                  ProbeService probes, std::unique_ptr<PreferenceStore> preferences,
                  SessionExecution execution, std::shared_ptr<TrafficSampleSource> traffic,
                  SourceObserver afterSource, ActiveExitCheck checks, PauseClock clock,
                  std::shared_ptr<ActivityJournal> journal,
                  std::shared_ptr<HourlyTrafficHistory> history)
        : stopSession_(std::move(stopSession)), session_(std::move(startSession)),
          execution_(execution), telemetry_(std::move(traffic), std::move(history)),
          stream_([this](RuntimeGeneration generation) { telemetry_.setGeneration(generation); }),
          preferences_(std::move(preferences)), observePublication_(std::move(observe)),
          probes_(std::move(probes)), loading_(catalog != nullptr), catalogClosed_(!catalog),
          canExport_(catalog && catalog->canExport()),
          canSelectOnline_(catalog && catalog->canSelectOnline()),
          canAppendOnline_(catalog && catalog->canReloadOnline()),
          canSubscribeOnline_(catalog && catalog->canSubscribeOnline()),
          canRefresh_(catalog && catalog->canRefreshSubscriptions()),
          afterSource_(std::move(afterSource)),
          preflight_(canSelectOnline_ ? catalog->selectionPreflight() : nullptr),
          checks_(std::move(checks)), journal_(std::move(journal)), pause_(std::move(clock)) {
        if (catalog) {
            catalogPending_.push_back(
                {[this](OfflineCatalog& owner) {
                     return loadDesktopState(owner, preferences_.get());
                 },
                 [this](CatalogOutcome result) {
                     if (auto value = std::get_if<InitialDesktopState>(&result)) {
                         // 读取偏好失败时保留目录，但不能把固定方法当成用户确认的选择。
                         const bool canMeasure =
                             probes_.execute && (!preferences_ || value->preferences);
                         stream_.initializeCatalog(
                             project(std::move(value->catalog)), value->preferences, canMeasure,
                             session_.available(), canSelectOnline_, canAppendOnline_,
                             canSubscribeOnline_, canRefresh_, probes_.allowWhileConnected);
                     }
                     // 首次读取必须看到明确载入结论。期间停止和其他查询仍可独立处理。
                     std::lock_guard lock(mutex_);
                     loading_ = false;
                     while (!firstSnapshots_.empty()) {
                         ordinary_.push_front(std::move(firstSnapshots_.back()));
                         firstSnapshots_.pop_back();
                     }
                 }});
            catalogWorker_ =
                std::jthread([this, owner = std::move(catalog)](std::stop_token stop) mutable {
                    runCatalog(stop, std::move(owner));
                });
        }
        worker_ = std::jthread([this] { run(); });
    }
    ~DecisionQueue() {
        closeTransfers_.request_stop();
        {
            std::lock_guard lock(mutex_);
            draining_ = true;
            ordinary_.push_back([this] {
                pause_.cancel();
                cancelExitCheck();
                finishMeasurement();
                cancelPreparations();
                if (startWorker_.joinable())
                    startWorker_.request_stop();
            });
        }
        changed_.notify_one();
    }

    PublicError busy() {
        return {std::string{stableCode(ErrorCode::Busy)}, "queue", true, "retry",
                stream_.nextOperationId()};
    }

    // 读取和订阅共用独立容量。所有普通任务与拒绝通知均有上界，满载不等待 GUI。
    void postRead(std::function<void(bool)> task, bool needsSnapshot = false) {
        {
            std::unique_lock lock(mutex_);
            if (queuedReads_ < readLimit) {
                ++queuedReads_;
                auto& reads = needsSnapshot && loading_ ? firstSnapshots_ : ordinary_;
                reads.push_back([this, task = std::move(task)] {
                    {
                        std::lock_guard lock(mutex_);
                        --queuedReads_;
                    }
                    task(false);
                });
            } else if (queuedNotifications_ < notificationLimit) {
                queueNotification([task = std::move(task)] { task(true); });
            } else {
                // 连拒绝通知容量也已用尽，入口只同步交付一次未受理错误。
                lock.unlock();
                deliver(task, true);
                return;
            }
        }
        changed_.notify_one();
    }

    void submit(DesktopCommand command, std::function<void(CommandReceipt)> receive) {
        {
            std::unique_lock lock(mutex_);
            const bool urgent = command.isStop();
            const bool cleanup = std::holds_alternative<ReleaseImportPreview>(command.payload) ||
                                 std::holds_alternative<CancelRequest>(command.payload);
            auto& queued = cleanup ? queuedCleanup_ : queuedWrites_;
            const auto used = urgent ? stops_.size() + reservedStops_ : queued;
            // 先查原登记和冲突，容量只约束新请求；同一操作有且只有一个可执行任务。
            const bool supported =
                cleanup || urgent ||
                (journal_ && catalogWorker_.joinable() &&
                 std::holds_alternative<ClearActivityLogs>(command.payload)) ||
                (canExport_ && std::holds_alternative<ExportNodeList>(command.payload)) ||
                (preferences_ && catalogWorker_.joinable() &&
                 std::holds_alternative<UpdateDesktopPreferences>(command.payload)) ||
                std::holds_alternative<TestNodeLatency>(command.payload) ||
                std::holds_alternative<PauseConnection>(command.payload) ||
                std::holds_alternative<ResumeConnection>(command.payload) ||
                std::holds_alternative<SetConnectionEnabled>(command.payload) ||
                std::holds_alternative<SelectNode>(command.payload) ||
                std::holds_alternative<SetNodeFavorite>(command.payload) ||
                std::holds_alternative<RefreshNodeSubscription>(command.payload) ||
                std::holds_alternative<RefreshAllNodeSubscriptions>(command.payload) ||
                std::holds_alternative<ReplaceNodeSubscriptionSource>(command.payload) ||
                std::holds_alternative<SetFallbackPolicy>(command.payload) ||
                std::holds_alternative<SetSceneRouteMode>(command.payload) ||
                std::holds_alternative<SetRouteMode>(command.payload) ||
                std::holds_alternative<SetDefaultRoutingProfile>(command.payload) ||
                std::holds_alternative<ActivateRoutingProfile>(command.payload) ||
                std::holds_alternative<DeleteNodeSubscription>(command.payload) ||
                std::holds_alternative<RenameNodeSubscription>(command.payload) ||
                std::holds_alternative<CommitImport>(command.payload) ||
                std::holds_alternative<ClearAllNodes>(command.payload);
            auto registration = stream_.reserve(command, used < commandLimit, receive, supported);
            if (registration.reply) {
                auto reply = std::move(*registration.reply);
                if (queuedNotifications_ == notificationLimit) {
                    lock.unlock();
                    // 已裁定的回执不能因重投时拥塞改成拒绝。这里没有新的业务执行。
                    deliver(receive, std::move(reply));
                    return;
                }
                queueNotification([reply = std::move(reply), receive = std::move(receive)] {
                    deliver(receive, reply);
                });
            } else if (registration.first) {
                if (!urgent) {
                    ++queued;
                }
                auto& tasks = urgent ? stops_ : ordinary_;
                // 目录任务占用该额度直至裁定拒绝或发布终态，防止慢盘把积压转移到另一队列。
                tasks.push_back([this, command = std::move(command), registration, cleanup] {
                    dispatch(command, registration, cleanup);
                });
            }
        }
        changed_.notify_one();
    }

    Subscription subscribeToTelemetry(SubscribeToTelemetry request,
                                      std::function<void(ConnectionRateSample)> receive) {
        if (stream_.instance() != request.sdkInstanceId)
            return {};
        return telemetry_.subscribe(request, std::move(receive));
    }

    void interrupt(RuntimeGeneration generation, NodeId active) {
        cancelPreparations();
        sessionStopped_ = stop();
        (void)stream_.finishInterruption(generation, active, sessionStopped_);
    }

    void applyVerifiedFallback(OnlineSelection change,
                               std::chrono::steady_clock::time_point validThrough) {
        // 已确认目录队列为空，当场取得同一执行权，停止可以抢占但不能与控制写并发。
        CatalogJob job;
        job.requiresOfflineCatalog = false;
        job.onlineGeneration = RuntimeGeneration{change.generation};
        job.interruption.emplace();
        const auto token = job.interruption->get_token();
        job.run = [this, token, change, validThrough](OfflineCatalog& catalog) -> CatalogOutcome {
            const auto current = checks_.monitor->latest();
            // 排队耗时也计入有效期。过期不扩大授权或改用第二名。
            if (checks_.now() > validThrough)
                return ErrorCode::Unavailable;
            if (current && current->state == NetworkState::Online && !token.stop_requested() &&
                catalog.applyFallback(change, token)) {
                // 即使请求通过，回读期间平台也可能已下线。不可发布失去依据的出口。
                const auto after = checks_.monitor->latest();
                if (after && after->state == NetworkState::Online)
                    return std::monostate{};
            }
            return ErrorCode::Unavailable;
        };
        job.complete = [this, change, token](CatalogOutcome result) {
            applyingFallback_ = false;
            // 被抢占时仅由 finishOnlineChange 发起归还，绝不重复签发许可。
            if (closing_ || exitDuringChange_ || networkReleasePending_ || !deferredStops_.empty())
                return;
            // 离线边沿会使本次核验永久失效。即使回读时已再次在线也不能发布旧候选。
            const RuntimeGeneration generation{change.generation};
            const NodeId old{change.fromNodeId};
            if (token.stop_requested() || !std::holds_alternative<std::monostate>(result) ||
                !stream_.finishFallback(generation, old, NodeId{change.toNodeId}))
                interrupt(generation, old);
        };
        catalogPending_.push_front(std::move(job));
        applyingFallback_ = true;
        startCatalogJob();
    }

    void checkResumeDeadline() {
        {
            std::lock_guard guard(mutex_);
            if (draining_ || shutdownRequested_)
                return;
            clockChanged_ = true;
        }
        changed_.notify_one();
    }

    void reportNetworkStatus(NetworkSample sample) {
        {
            std::lock_guard lock(mutex_);
            if (draining_ || shutdownRequested_ || !networkUpdates_.accept(sample))
                return;
        }
        changed_.notify_one();
    }

    void reportExitConcern(RuntimeGeneration generation, NodeId active) {
        if (!generation.valid() || !active.valid())
            return;
        {
            std::lock_guard lock(mutex_);
            if (draining_ || shutdownRequested_ || concernQueued_)
                return;
            concernQueued_ = true;
            ordinary_.push_back([this, generation, active] {
                {
                    std::lock_guard guard(mutex_);
                    concernQueued_ = false;
                    if (draining_ || shutdownRequested_)
                        return;
                }
                if (closing_ || networkOffline_ || exitCheckWorker_.joinable() || catalogBusy_ ||
                    ongoingChange_ || !catalogPending_.empty() ||
                    stream_.activeGeneration() != generation ||
                    stream_.snapshot().activeNodeId != active)
                    return;
                const auto catalog = stream_.catalogRevision();
                const auto runtime = stream_.runtimeRevision();
                const auto& state = stream_.snapshot();
                FallbackScope scope{
                    generation.value, catalog.value, state.selectedNodeId->value, active.value,
                    state.fallbackEnabled && stream_.onlineSelectionGeneration() == generation};
                if (scope.enabled) {
                    if (state.fallbackGroupId)
                        scope.group = state.fallbackGroupId->value;
                    for (const auto& group : state.nodeGroups)
                        for (const auto& node : group.nodes)
                            scope.members.push_back({group.groupId.value, node.nodeId.value});
                }
                // 读平台、回环控制面和核验目标不得占用决策线程。仅允许一项在途。
                try {
                    exitCheckWorker_ = std::jthread([this, generation, active, catalog, runtime,
                                                     scope = std::move(scope)](
                                                        std::stop_token stopToken) {
                        const bool lost = confirmExitInterruption(
                            checks_, generation.value, active.value, catalog.value, stopToken);
                        std::chrono::steady_clock::time_point validThrough{};
                        const auto candidate = lost && scope.enabled
                                                   ? verifiedFallbackCandidate(
                                                         scope, checks_, stopToken, &validThrough)
                                                   : std::nullopt;
                        {
                            std::lock_guard guard(mutex_);
                            ordinary_.push_back([this, generation, active, catalog, runtime, lost,
                                                 stopToken, candidate, validThrough] {
                                exitCheckWorker_.join();
                                if (!lost || stopToken.stop_requested() || closing_ ||
                                    catalogBusy_ || !catalogPending_.empty() ||
                                    stream_.activeGeneration() != generation ||
                                    stream_.catalogRevision() != catalog ||
                                    stream_.runtimeRevision() != runtime ||
                                    stream_.snapshot().activeNodeId != active)
                                    return;
                                if (candidate)
                                    applyVerifiedFallback({generation.value, catalog.value,
                                                           runtime.value, active.value, *candidate},
                                                          validThrough);
                                else
                                    interrupt(generation, active);
                            });
                        }
                        changed_.notify_one();
                    });
                } catch (...) {
                    // 工作者创建失败等同于没有核验证据，保留本代入口。
                }
            });
        }
        changed_.notify_one();
    }

    void reportSessionExit(RuntimeGeneration generation, SessionExit reason) {
        {
            std::lock_guard lock(mutex_);
            if (draining_ || shutdownRequested_ || !generation.valid())
                return;
            stops_.push_back([this, generation, reason] {
                // 退出通道先于普通回执。此时快照还没有代次，等实际绑定到达再配对。
                if (startWorker_.joinable()) {
                    exitsDuringStart_.insert(generation.value);
                    return;
                }
                if (!stream_.beginSessionExit(generation, reason == SessionExit::guard))
                    return;
                networkReleasePending_ = false;
                cancelPreparations();
                if (ongoingChange_) {
                    exitDuringChange_ = true;
                    ongoingChange_->request_stop();
                    return;
                }
                sessionStopped_ = stop();
                stream_.finishSessionExit(sessionStopped_);
            });
        }
        changed_.notify_one();
    }

    void shutdown(Task onReady) {
        {
            std::lock_guard lock(mutex_);
            if (shutdownRequested_) {
                return;
            }
            shutdownRequested_ = true;
            shutdown_ = [this, notify = std::move(onReady)]() mutable {
                closing_ = true;
                reconnect_.cancel();
                pause_.cancel();
                cancelExitCheck();
                closeTransfers_.request_stop();
                cancelPreparations();
                finishMeasurement();
                onReady_ = std::move(notify);
                if (ongoingChange_) {
                    ongoingChange_->request_stop();
                    return;
                }
                if (pendingStart_) {
                    if (startWorker_.joinable()) {
                        startWorker_.request_stop();
                        return;
                    }
                    finishStart(ErrorCode::Cancelled);
                }
                const auto state = stream_.snapshot().connectionState;
                if (!sessionStopped_ ||
                    (state != ConnectionState::paused && state != ConnectionState::waitingNetwork))
                    sessionStopped_ = stop();
                stream_.reconcileShutdown(sessionStopped_);
            };
            // 停止优先，但在此栅栏之前的普通写入仍须逐条给出回执。排队项不在
            // pendingRequestIds 中，仅查询 M27 是否结清会导致提前放行。
            ordinary_.push_back([this] { drainedBeforeShutdown_ = true; });
        }
        changed_.notify_one();
    }

    template <class Query, class Reply>
    QueryHandle query(Query request, std::function<void(Reply)> receive) {
        auto waiting = std::make_shared<std::atomic_bool>(true);
        postRead(
            [this, request, receive = std::move(receive), waiting](bool overloaded) {
                const auto id = request.queryId;
                const auto instance = stream_.instance();
                auto respond = [&](auto value) {
                    if (waiting->exchange(false)) {
                        deliver(receive, Reply{id, instance, std::move(value)});
                    }
                };
                auto invalid = [&] {
                    respond(PublicError{std::string{stableCode(ErrorCode::InvalidInput)}, "query",
                                        false, "reload", stream_.nextOperationId()});
                };
                if (overloaded) {
                    respond(busy());
                } else if (!request.validEnvelope()) {
                    invalid();
                } else if constexpr (std::is_same_v<Query, GetDesktopSnapshot>) {
                    respond(stream_.snapshot());
                } else if constexpr (std::is_same_v<Query, GetConnectionDetails>) {
                    const auto state = stream_.snapshot();
                    if (request.sdkInstanceId != instance ||
                        state.runtimeGeneration != request.runtimeGeneration ||
                        state.connectionState != ConnectionState::on ||
                        state.proxyLeaseState != ProxyLeaseState::held ||
                        !state.connectionEnabled || !state.selectedNodeId ||
                        state.activeNodeId.has_value() != (state.routeMode != RouteMode::direct)) {
                        respond(PublicError{std::string{stableCode(ErrorCode::StaleRuntime)},
                                            "connection", false, "reload",
                                            stream_.nextOperationId()});
                    } else {
                        respond(ConnectionDetails{
                            *state.selectedNodeId, state.activeNodeId, request.runtimeGeneration,
                            state.routeMode, stream_.elapsedSeconds(), stream_.previousNode(),
                            session_.localHttpPort()});
                    }
                } else {
                    respond(stream_.find(request.sdkInstanceId, request.requestId));
                }
            },
            std::is_same_v<Query, GetDesktopSnapshot>);
        return {request.queryId, [waiting] { waiting->store(false); }};
    }

    QueryHandle readStats(GetTrafficStats request, std::function<void(TrafficStatsReply)> receive) {
        auto waiting = std::make_shared<std::atomic_bool>(true);
        postRead([this, request, waiting, receive = std::move(receive)](bool overloaded) mutable {
            if (!*waiting)
                return;
            const auto instance = stream_.instance();
            auto finish = [this, instance, request, waiting,
                           receive = std::move(receive)](CatalogOutcome result) mutable {
                if (!waiting->exchange(false))
                    return;
                if (auto stats = std::get_if<TrafficStats>(&result);
                    stats && !closing_ && stats->range == request.range && stats->valid()) {
                    deliver(receive,
                            TrafficStatsReply{request.queryId, instance, std::move(*stats)});
                    return;
                }
                const auto error = std::get_if<ErrorCode>(&result);
                deliver(receive,
                        TrafficStatsReply{
                            request.queryId, instance,
                            PublicError{
                                std::string{stableCode(error ? *error : ErrorCode::Unavailable)},
                                "statistics", false, "reload", stream_.nextOperationId()}});
            };
            if (overloaded || catalogPending_.size() >= commandLimit)
                return finish(ErrorCode::Busy);
            if (!request.validEnvelope())
                return finish(ErrorCode::InvalidInput);
            if (request.sdkInstanceId != instance)
                return finish(ErrorCode::InstanceChanged);
            if (closing_)
                return finish(ErrorCode::RequestClosing);
            auto history = telemetry_.history();
            if (!history || !catalogWorker_.joinable())
                return finish(TrafficStats{request.range, false});
            catalogPending_.push_back(
                {[history, request, waiting](OfflineCatalog&) -> CatalogOutcome {
                     if (!*waiting)
                         return ErrorCode::Cancelled;
                     auto window = history->summarize(request.range == TrafficRange::lastSevenDays);
                     if (!window)
                         return ErrorCode::Unavailable;
                     TrafficStats reply{request.range,
                                        true,
                                        window->firstUtcHour,
                                        window->offsetHours,
                                        window->uploadBytes,
                                        window->downloadBytes,
                                        {}};
                     for (const auto& row : window->points)
                         reply.buckets.push_back(
                             {row.uploadBytes, row.downloadBytes, row.measured, row.gap});
                     return reply;
                 },
                 std::move(finish)});
        });
        return {request.queryId, [waiting] { waiting->store(false); }};
    }

    template <class Query>
    QueryHandle readActivity(Query request, std::function<void(ActivityLogReply)> receive) {
        constexpr auto category =
            std::is_same_v<Query, ListProxyLogs> ? LogCategory::proxy : LogCategory::dns;
        auto waiting = std::make_shared<std::atomic_bool>(true);
        postRead([this, request, waiting, receive = std::move(receive)](bool overloaded) mutable {
            if (!*waiting)
                return;
            const auto instance = stream_.instance();
            auto finish = [this, id = request.queryId, instance, waiting,
                           receive = std::move(receive)](CatalogOutcome result) mutable {
                if (!waiting->exchange(false))
                    return;
                if (auto page = std::get_if<ActivityLogPage>(&result);
                    page && !closing_ && page->valid()) {
                    deliver(receive, ActivityLogReply{id, instance, std::move(*page)});
                    return;
                }
                const auto error = std::get_if<ErrorCode>(&result);
                deliver(receive,
                        ActivityLogReply{
                            id, instance,
                            PublicError{
                                std::string{stableCode(error ? *error : ErrorCode::Unavailable)},
                                "activity", false, "reload", stream_.nextOperationId()}});
            };
            if (overloaded || catalogPending_.size() >= commandLimit)
                return finish(ErrorCode::Busy);
            if (!request.validEnvelope())
                return finish(ErrorCode::InvalidInput);
            if (request.sdkInstanceId != instance)
                return finish(ErrorCode::InstanceChanged);
            if (closing_)
                return finish(ErrorCode::RequestClosing);
            if (!journal_ || !catalogWorker_.joinable())
                return finish(ActivityLogPage{category, false});
            catalogPending_.push_back(
                {[journal = journal_, request, waiting](OfflineCatalog&) -> CatalogOutcome {
                     if (!*waiting)
                         return ErrorCode::Cancelled;
                     auto response =
                         journal->page(request.sdkInstanceId.value,
                                       category == LogCategory::proxy ? ActivityCategory::Proxy
                                                                      : ActivityCategory::Dns,
                                       request.cursor, request.pageSize);
                     auto page = std::get_if<ActivityPage>(&response);
                     if (!page)
                         return std::get<ActivityError>(response) == ActivityError::Invalid
                                    ? ErrorCode::InvalidInput
                                    : ErrorCode::Unavailable;
                     ActivityLogPage reply{category, page->available, {}, page->nextCursor};
                     if (page->clearToken)
                         reply.clearToken = ClearToken{page->clearToken};
                     for (const auto& entry : page->entries)
                         reply.rows.push_back({entry.observedAtUtcMs,
                                               static_cast<ActivityResult>(entry.outcome),
                                               entry.durationMs});
                     return reply;
                 },
                 std::move(finish)});
        });
        return {request.queryId, [waiting] { waiting->store(false); }};
    }

    // 详情与预测都需在目录所有者上读取。预测额外绑定运行版本，返回前再核对一次。
    template <class Query, class Result>
    QueryHandle readRouting(Query request, std::function<void(QueryReply<Result>)> receive) {
        using Reply = QueryReply<Result>;
        constexpr bool prediction = std::is_same_v<Query, PredictDomainRoute>;
        auto waiting = std::make_shared<std::atomic_bool>(true);
        const auto queryId = request.queryId;
        postRead([this, request = std::move(request), waiting,
                  receive = std::move(receive)](bool overloaded) mutable {
            if (!*waiting)
                return;
            const auto instance = stream_.instance();
            auto reject = [this, id = request.queryId, instance, waiting, receive](ErrorCode code) {
                if (waiting->exchange(false))
                    deliver(receive, Reply{id, instance,
                                           PublicError{std::string{stableCode(code)},
                                                       prediction ? "prediction" : "profile", false,
                                                       "reload", stream_.nextOperationId()}});
            };
            if (!request.validEnvelope())
                return reject(ErrorCode::InvalidInput);
            if (request.sdkInstanceId != instance)
                return reject(ErrorCode::InstanceChanged);
            if (overloaded || catalogPending_.size() >= commandLimit || repairingPublication_)
                return reject(ErrorCode::Busy);
            if (closing_ || !stream_.catalogAvailable())
                return reject(ErrorCode::Unavailable);
            if (request.catalogRevision != stream_.catalogRevision())
                return reject(ErrorCode::StaleCatalog);
            if constexpr (prediction) {
                if (request.runtimeRevision != stream_.runtimeRevision())
                    return reject(ErrorCode::StaleRuntime);
                if (request.profileId != stream_.activeProfileId())
                    return reject(ErrorCode::Conflict);
            }
            auto summary = stream_.profile(request.profileId);
            if (!summary)
                return reject(ErrorCode::InvalidInput);
            // 输入只属于本次读取，不进入错误、回复、诊断或查询回调。
            std::string input;
            if constexpr (prediction)
                input = std::exchange(request.destination, {});
            catalogPending_.push_back(
                {[request, waiting, input = std::move(input),
                  name = summary->displayName](OfflineCatalog& owner) -> CatalogOutcome {
                     if (!*waiting)
                         return ErrorCode::Cancelled;
                     if constexpr (prediction) {
                         auto result = owner.predictDomainRoute(
                             request.profileId,
                             {request.catalogRevision.value, request.runtimeRevision.value}, input);
                         if (const auto* error = std::get_if<ErrorCode>(&result))
                             return *error;
                         const auto value = std::get<LocalRoutePrediction>(result);
                         DomainRoutePrediction reply{request.profileId,
                                                     request.catalogRevision,
                                                     request.runtimeRevision,
                                                     publicMode(value.mode),
                                                     value.ruleLine,
                                                     publicAction(value.matched),
                                                     publicAction(value.effective),
                                                     value.host};
                         if (!reply.valid())
                             return ErrorCode::Internal;
                         return reply;
                     } else {
                         auto result =
                             owner.profileRules(request.profileId, request.catalogRevision.value);
                         if (auto* error = std::get_if<ErrorCode>(&result))
                             return *error;
                         RoutingProfileDetails detail{
                             request.profileId, request.catalogRevision, name, {}};
                         std::string_view lines = std::get<std::string>(result);
                         while (!lines.empty()) {
                             const auto end = lines.find('\n');
                             auto rule = lines.substr(0, end);
                             if (rule.ends_with('\r'))
                                 rule.remove_suffix(1);
                             detail.rules.emplace_back(rule);
                             if (end == lines.npos)
                                 break;
                             lines.remove_prefix(end + 1);
                         }
                         return detail;
                     }
                 },
                 [this, request, waiting, instance, reject,
                  receive = std::move(receive)](CatalogOutcome result) {
                     if (!*waiting)
                         return;
                     if (closing_ || !stream_.catalogAvailable())
                         return reject(ErrorCode::Unavailable);
                     if (stream_.catalogRevision() != request.catalogRevision)
                         return reject(ErrorCode::StaleCatalog);
                     if constexpr (prediction) {
                         if (request.runtimeRevision != stream_.runtimeRevision() ||
                             request.profileId != stream_.activeProfileId())
                             return reject(ErrorCode::StaleRuntime);
                     }
                     if (auto* error = std::get_if<ErrorCode>(&result))
                         return reject(*error);
                     if constexpr (prediction) {
                         if (std::get<DomainRoutePrediction>(result).routeMode !=
                             stream_.routeMode())
                             return reject(ErrorCode::StaleRuntime);
                     }
                     if (waiting->exchange(false))
                         deliver(receive, Reply{request.queryId, instance,
                                                std::get<Result>(std::move(result))});
                 }});
        });
        return {queryId, [waiting] { waiting->store(false); }};
    }

    QueryHandle details(GetNodeDetails request, std::function<void(NodeDetailsReply)> receive) {
        auto waiting = std::make_shared<std::atomic_bool>(true);
        postRead([this, request, waiting, receive = std::move(receive)](bool overloaded) mutable {
            if (!*waiting)
                return;
            const auto instance = stream_.instance();
            auto reject = [this, instance, request, waiting, receive](ErrorCode code) {
                if (waiting->exchange(false)) {
                    PublicError error{std::string{stableCode(code)}, "details", false, "reload",
                                      stream_.nextOperationId()};
                    deliver(receive, NodeDetailsReply{request.queryId, instance, std::move(error)});
                }
            };
            if (overloaded || catalogPending_.size() >= commandLimit || repairingPublication_)
                return reject(ErrorCode::Busy);
            if (!request.validEnvelope())
                return reject(ErrorCode::InvalidInput);
            if (request.sdkInstanceId != instance)
                return reject(ErrorCode::InstanceChanged);
            if (closing_ || !stream_.catalogAvailable())
                return reject(ErrorCode::Unavailable);
            if (request.catalogRevision != stream_.catalogRevision())
                return reject(ErrorCode::StaleCatalog);
            catalogPending_.push_back(
                {[request, waiting](OfflineCatalog& catalog) -> CatalogOutcome {
                     if (!*waiting)
                         return ErrorCode::Cancelled;
                     return outcome(
                         catalog.details(request.catalogRevision.value, request.nodeId.value));
                 },
                 [this, instance, request, waiting, reject,
                  receive = std::move(receive)](CatalogOutcome result) {
                     if (!*waiting)
                         return;
                     if (closing_)
                         return reject(ErrorCode::RequestClosing);
                     if (auto* error = std::get_if<ErrorCode>(&result))
                         return reject(*error);
                     const auto* item = std::get_if<OfflineNodeDetails>(&result);
                     // 分组归属来自同版本的目录，禁止从同名条目推断订阅身份。
                     if (!item)
                         return reject(ErrorCode::StaleCatalog);
                     const auto* group = stream_.publishedGroup(
                         request.catalogRevision,
                         GroupId{item->node.subscriptionId ? item->node.subscriptionId : 1});
                     if (!group || item->revision != request.catalogRevision.value ||
                         item->node.id != request.nodeId.value)
                         return reject(ErrorCode::StaleCatalog);
                     const auto node =
                         std::ranges::find(group->nodes, request.nodeId, &NodeSummary::nodeId);
                     if (node == group->nodes.end() || node->displayName != item->node.name ||
                         node->favorite != item->node.favorite ||
                         node->protocolSummary != protocolSummary(item->node))
                         return reject(ErrorCode::StaleCatalog);
                     NodeDetails detail{request.catalogRevision, group->groupId,
                                        group->displayName,      *node,
                                        item->udpForwarding,     item->tcpFastOpen};
                     if (request.forEditing)
                         detail.editor =
                             EditableEndpoint{item->host, item->port, item->authenticated};
                     if (detail.editor) {
                         const auto binding = std::ranges::find(
                             passwordProtocolBindings, item->node.passwordProtocol,
                             [](auto pair) { return pair.second; });
                         if (binding == std::end(passwordProtocolBindings))
                             return reject(ErrorCode::Unsupported);
                         detail.editor->passwordProtocol = binding->first;
                         detail.editor->certificateName = item->certificateName;
                     }
                     if (detail.editor && item->node.vless)
                         detail.editor->vless =
                             VlessOptions{item->node.vless->tls, item->node.vless->vision,
                                          item->node.vless->multiplex,
                                          item->node.vless->tcpFastOpen, item->node.vless->xudp};
                     if (waiting->exchange(false))
                         deliver(receive,
                                 NodeDetailsReply{request.queryId, instance, std::move(detail)});
                 }});
        });
        return {request.queryId, [waiting] { waiting->store(false); }};
    }

    QueryHandle preview(PreviewImport request, std::function<void(PreviewReply)> receive) {
        const auto id = request.queryId;
        auto pending = std::make_shared<PreviewWait>();
        // 规则文件只携带读授权。它与新建配置共享候选用途，不借用清单冲突策略。
        const bool valid = request.validEnvelope() && request.validPayload();
        const bool manual =
            !request.source || request.passwordFields() ||
            (request.source && std::holds_alternative<ManualVless>(*request.source));
        const auto demo = demoPolicy(request);
        const bool profileFile =
            request.source && std::holds_alternative<RoutingProfileFile>(*request.source);
        const bool profile =
            profileFile ||
            (request.source && (std::holds_alternative<NewRoutingProfile>(*request.source) ||
                                std::holds_alternative<RemoteRoutingProfile>(*request.source)));
        const bool file = profileFile ||
                          (request.source && std::holds_alternative<NodeListFile>(*request.source));
        const bool subscription =
            request.source && (std::holds_alternative<SubscriptionSource>(*request.source) ||
                               std::holds_alternative<SubscriptionReplacement>(*request.source));
        const bool supported = manual || demo || profile || subscription;
        if (!valid || !supported) {
            request = PreviewImport{id, request.sdkInstanceId, {}, 0, {}};
        }
        postRead([this, id, request = std::move(request), receive = std::move(receive), pending,
                  valid, supported, profile, subscription, file, demo](bool overloaded) mutable {
            if (!pending->waiting && !file) {
                return;
            }
            const auto instance = stream_.instance();
            auto reject = [&](ErrorCode code) {
                if (pending->waiting.exchange(false)) {
                    auto error = code == ErrorCode::Busy
                                     ? busy()
                                     : PublicError{std::string{stableCode(code)}, "preview", false,
                                                   "reload", stream_.nextOperationId()};
                    deliver(receive, PreviewReply{id, instance, std::move(error)});
                }
            };
            if (overloaded) {
                return reject(ErrorCode::Busy);
            }
            if (!valid) {
                return reject(ErrorCode::InvalidInput);
            }
            if (request.sdkInstanceId != instance) {
                return reject(ErrorCode::InstanceChanged);
            }
            if (!supported) {
                return reject(ErrorCode::Unsupported);
            }
            // 退出优先于普通查询。栅栏前收到的文件仍须带停止信号交给读取端核销。
            if (closing_) {
                if (!file || drainedBeforeShutdown_ || !catalogWorker_.joinable())
                    return reject(ErrorCode::RequestClosing);
                // 栅栏前的普通查询至多 readLimit 项。仅做撤权，无须等待目录恢复可用。
                pending->stop.request_stop();
            } else if (!stream_.catalogAvailable()) {
                return reject(catalogWorker_.joinable() ? ErrorCode::Unavailable
                                                        : ErrorCode::Unsupported);
            } else if (repairingPublication_ || catalogPending_.size() >= commandLimit) {
                return reject(ErrorCode::Busy);
            }
            const bool remoteRead =
                subscription ||
                (request.source && std::holds_alternative<RemoteRoutingProfile>(*request.source));
            if (remoteRead && networkOffline_)
                return reject(ErrorCode::Unavailable);
            const auto network = remoteRead ? networkTransfers_.get_token() : std::stop_token{};
            // 新地址只在目录执行线程传给 M16。预览校验的身份、版本和代次还须在核销时同时成立。
            const CatalogVersions versions{stream_.catalogRevision().value,
                                           stream_.runtimeRevision().value};
            const auto* replacement =
                request.source ? std::get_if<SubscriptionReplacement>(&*request.source) : nullptr;
            if (replacement) {
                if (refreshBatch_ || ongoingChange_ || pendingStart_)
                    return reject(ErrorCode::Busy);
                if (!canReplaceSource(replacement->subscriptionId))
                    return reject(ErrorCode::Conflict);
            }
            const auto generation = subscription ? stream_.onlineSubscriptionGeneration()
                                                 : stream_.onlineAppendGeneration();
            // 文件授权必须交给读取端核销，不能因当前在线而遗留可重用句柄。
            const bool refused =
                !closing_ && !stream_.confirmedOffline() &&
                (!generation || (!subscription &&
                                 (!request.isManualHttp() ||
                                  (request.source &&
                                   !std::holds_alternative<ManualPasswordNode>(*request.source)))));
            if (refused) {
                if (!file)
                    return reject(ErrorCode::Unavailable);
                pending->stop.request_stop();
            }
            catalogPending_.push_back(
                {[pending, demo, file, generation, versions, network,
                  closing = closeTransfers_.get_token(),
                  request = std::move(request)](OfflineCatalog& catalog) mutable -> CatalogOutcome {
                     std::stop_callback offline(network, [&] { pending->stop.request_stop(); });
                     if (network.stop_requested())
                         return ErrorCode::Cancelled;
                     if (file || demo) {
                         std::stop_callback cancel(closing, [&] { pending->stop.request_stop(); });
                         const auto stop = pending->stop.get_token();
                         if (auto* rules = std::get_if<RoutingProfileFile>(&*request.source))
                             return outcome(catalog.previewProfileFile(
                                 rules->fileToken.value, request.sdkInstanceId.value, stop));
                         if (std::holds_alternative<DemoListSample>(*request.source))
                             return outcome(catalog.previewDemoSample(*demo, stop));
                         // 已取消的文件查询仍需核销读授权，避免同一令牌被后续查询使用。
                         const auto token = std::get<NodeListFile>(*request.source).fileToken;
                         return outcome(catalog.previewDemoNodeList(
                             token.value, request.sdkInstanceId.value, stop, *demo));
                     }
                     if (!pending->waiting) {
                         return ErrorCode::Cancelled;
                     }
                     if (request.source) {
                         if (auto* change =
                                 std::get_if<SubscriptionReplacement>(&*request.source)) {
                             std::stop_callback cancel(closing,
                                                       [&] { pending->stop.request_stop(); });
                             return outcome(catalog.previewReplacement(
                                 change->subscriptionId.value, std::move(change->url), versions,
                                 pending->stop.get_token(), generation ? generation->value : 0));
                         }
                         if (auto* feed = std::get_if<SubscriptionSource>(&*request.source)) {
                             // 订阅的筛选和上限只作用于完整校验后的节点，不能截断下载。
                             std::stop_callback cancel(closing,
                                                       [&] { pending->stop.request_stop(); });
                             return outcome(catalog.previewSubscription(
                                 std::move(feed->name),
                                 RemoteSource{std::move(feed->url), std::move(feed->userAgent)},
                                 std::move(feed->filter), feed->limit, pending->stop.get_token(),
                                 generation ? generation->value : 0));
                         }
                         if (auto* remote = std::get_if<RemoteRoutingProfile>(&*request.source)) {
                             // 网址只在目录工作线程本次读取中使用。退出和放弃查询共用停止信号。
                             std::stop_callback cancel(closing,
                                                       [&] { pending->stop.request_stop(); });
                             return outcome(catalog.previewRemoteProfile(
                                 std::move(remote->name), RemoteSource{std::move(remote->url)},
                                 pending->stop.get_token()));
                         }
                         if (auto* fields = std::get_if<NewRoutingProfile>(&*request.source))
                             return outcome(catalog.previewProfile(std::move(fields->name),
                                                                   std::move(fields->rules)));
                         if (auto* node = std::get_if<ManualVless>(&*request.source)) {
                             std::optional<LocalNodeEdit> target;
                             if (node->edit)
                                 target =
                                     LocalNodeEdit{node->edit->id.value, node->edit->revision.value,
                                                   node->edit->favorite};
                             auto* options = &node->options;
                             return outcome(catalog.preview(
                                 std::move(node->host), node->port, std::move(node->remark), {},
                                 node->uuid, target,
                                 LocalVlessOptions{options->tls, options->vision,
                                                   options->multiplex, options->tcpFastOpen,
                                                   options->xudp},
                                 LocalPasswordProtocol::Http, std::move(node->certificateName)));
                         }
                         const auto& fields = *request.passwordFields();
                         std::optional<LocalNodeEdit> target;
                         if (const auto* edit = std::get_if<EditPasswordNode>(&*request.source))
                             target = LocalNodeEdit{edit->nodeId.value, edit->revision.value,
                                                    edit->favorite};
                         const auto binding =
                             std::ranges::find(passwordProtocolBindings, fields.passwordProtocol,
                                               [](auto pair) { return pair.first; });
                         if (binding == std::end(passwordProtocolBindings))
                             return CatalogOutcome{ErrorCode::InvalidInput};
                         const auto protocol = binding->second;
                         return outcome(catalog.preview(
                             fields.host, fields.port, fields.remark, fields.username,
                             fields.password, target, {}, protocol, fields.certificateName,
                             fields.tcpFastOpen, generation ? generation->value : 0));
                     }
                     return outcome(catalog.preview(std::move(request.host), request.port,
                                                    std::move(request.remark), {}, {}, {}, {},
                                                    LocalPasswordProtocol::Http, {}, false,
                                                    generation ? generation->value : 0));
                 },
                 [this, id, instance, pending, profile, subscription, generation, refused, network,
                  receive = std::move(receive)](CatalogOutcome result) mutable {
                     auto preview = std::get_if<HttpPreview>(&result);
                     auto plan = std::get_if<DemoPlan>(&result);
                     const bool waiting = pending->waiting.exchange(false);
                     const bool stale = generation && generation != stream_.activeGeneration();
                     if (waiting && !closing_ && !refused && !stale && !network.stop_requested() &&
                         (plan || preview)) {
                         ImportPreview value{};
                         if (plan) {
                             value.demoNodeCount = plan->count;
                             value.demoList =
                                 DemoListSummary{PreviewToken{plan->token}, plan->added,
                                                 plan->overwritten, plan->skipped, plan->renamed};
                         } else if (subscription) {
                             value.subscription =
                                 SubscriptionPreview{PreviewToken{preview->token},
                                                     std::move(preview->name), preview->nodeCount};
                         } else if (profile) {
                             value.routingProfile = RoutingProfilePreview{
                                 PreviewToken{preview->token}, std::move(preview->name),
                                 preview->ruleCount, preview->sizeBytes};
                         } else {
                             value.token = PreviewToken{preview->token};
                             value.name = std::move(preview->name);
                         }
                         if (deliver(receive, PreviewReply{id, instance, std::move(value)}))
                             return;
                     } else if (waiting) {
                         auto code = closing_                   ? ErrorCode::RequestClosing
                                     : network.stop_requested() ? ErrorCode::Cancelled
                                     : refused                  ? ErrorCode::Unavailable
                                     : stale                    ? ErrorCode::StaleRuntime
                                                                : std::get<ErrorCode>(result);
                         PublicError error{std::string{stableCode(code)}, "preview", false,
                                           "reload", stream_.nextOperationId()};
                         deliver(receive, PreviewReply{id, instance, std::move(error)});
                     }
                     // 取消、退出或接收者抛错时，将释放排在后续提交之前。
                     if (plan || preview) {
                         const auto token = plan ? plan->token : preview->token;
                         catalogPending_.push_front({[token](OfflineCatalog& catalog) {
                                                         catalog.discard(token);
                                                         return std::monostate{};
                                                     },
                                                     [](CatalogOutcome) {}});
                     }
                 }});
        });
        return {id, [pending] {
                    if (pending->waiting.exchange(false))
                        pending->stop.request_stop();
                }};
    }

    Subscription subscribe(SubscribeToDesktopEvents request,
                           std::function<void(DesktopEvent)> receive) {
        // 注册排队期间若外部已解除订阅，则不创建接收者。排队消息仍带原代次。
        auto lease = std::make_shared<Subscription>();
        postRead([this, request, receive = std::move(receive),
                  weak = std::weak_ptr{lease}](bool overloaded) mutable {
            if (auto owner = weak.lock()) {
                if (overloaded) {
                    deliver(receive, DesktopEvent{stream_.instance(), 0, busy()});
                    return;
                }
                auto forward = [weak, receive = std::move(receive)](DesktopEvent event) {
                    if (weak.lock()) {
                        deliver(receive, std::move(event));
                    }
                };
                *owner = stream_.subscribe(request, std::move(forward));
            }
        });
        return Subscription{[lease = std::move(lease)]() mutable { lease.reset(); }};
    }
};

DesktopRequests::DesktopRequests(std::function<bool()> stopSession)
    : DesktopRequests(std::move(stopSession), nullptr) {
}
DesktopRequests::DesktopRequests(std::function<bool()> stopSession,
                                 std::unique_ptr<OfflineCatalog> catalog)
    : DesktopRequests(std::move(stopSession), std::move(catalog), {}) {
}
DesktopRequests::DesktopRequests(
    std::function<bool()> stopSession, std::unique_ptr<OfflineCatalog> catalog,
    SessionAdmission::Start startSession, CatalogPublicationObserver observe, ProbeService probes,
    std::unique_ptr<PreferenceStore> preferences, SessionExecution execution,
    std::shared_ptr<TrafficSampleSource> traffic, SourceObserver afterSource,
    ActiveExitCheck checks, PauseClock clock, std::shared_ptr<ActivityJournal> journal,
    std::shared_ptr<HourlyTrafficHistory> history)
    : queue_(std::make_unique<DecisionQueue>(
          std::move(stopSession), std::move(catalog), std::move(startSession), std::move(observe),
          std::move(probes), std::move(preferences), execution, std::move(traffic),
          std::move(afterSource), std::move(checks), std::move(clock), std::move(journal),
          std::move(history))) {
}
DesktopRequests::~DesktopRequests() = default;
QueryHandle DesktopRequests::runQuery(GetTrafficStats query,
                                      std::function<void(TrafficStatsReply)> receive) {
    return queue_->readStats(query, std::move(receive));
}
QueryHandle DesktopRequests::runQuery(ListProxyLogs query,
                                      std::function<void(ActivityLogReply)> receive) {
    return queue_->readActivity(query, std::move(receive));
}
QueryHandle DesktopRequests::runQuery(ListDnsLogs query,
                                      std::function<void(ActivityLogReply)> receive) {
    return queue_->readActivity(query, std::move(receive));
}

void DesktopRequests::submitCommand(DesktopCommand command,
                                    std::function<void(CommandReceipt)> receive) {
    queue_->submit(std::move(command), std::move(receive));
}

QueryHandle DesktopRequests::runQuery(GetDesktopSnapshot query,
                                      std::function<void(SnapshotReply)> receive) {
    return queue_->query(query, std::move(receive));
}

QueryHandle DesktopRequests::runQuery(GetRequestResult query,
                                      std::function<void(RequestResultReply)> receive) {
    return queue_->query(query, std::move(receive));
}

QueryHandle DesktopRequests::runQuery(GetConnectionDetails query,
                                      std::function<void(ConnectionDetailsReply)> receive) {
    return queue_->query(query, std::move(receive));
}

QueryHandle
DesktopRequests::runQuery(GetRoutingProfile query,
                          std::function<void(QueryReply<RoutingProfileDetails>)> receive) {
    return queue_->readRouting(query, std::move(receive));
}

QueryHandle
DesktopRequests::runQuery(PredictDomainRoute query,
                          std::function<void(QueryReply<DomainRoutePrediction>)> receive) {
    return queue_->readRouting(std::move(query), std::move(receive));
}

QueryHandle DesktopRequests::runQuery(GetNodeDetails query,
                                      std::function<void(NodeDetailsReply)> receive) {
    return queue_->details(query, std::move(receive));
}

QueryHandle DesktopRequests::runQuery(PreviewImport query,
                                      std::function<void(PreviewReply)> receive) {
    return queue_->preview(std::move(query), std::move(receive));
}

Subscription DesktopRequests::subscribeToDesktopEvents(SubscribeToDesktopEvents request,
                                                       std::function<void(DesktopEvent)> receive) {
    return queue_->subscribe(request, std::move(receive));
}

Subscription
DesktopRequests::subscribeToTelemetry(SubscribeToTelemetry request,
                                      std::function<void(ConnectionRateSample)> receive) {
    return queue_->subscribeToTelemetry(request, std::move(receive));
}

void DesktopRequests::beginDesktopShutdown(std::function<void()> onReady) {
    queue_->shutdown(std::move(onReady));
}

void DesktopRequests::checkResumeDeadline() {
    queue_->checkResumeDeadline();
}
void DesktopRequests::reportNetworkStatus(NetworkSample sample) {
    queue_->reportNetworkStatus(sample);
}
void DesktopRequests::reportExitConcern(RuntimeGeneration generation, NodeId active) {
    queue_->reportExitConcern(generation, active);
}

void DesktopRequests::reportSessionExit(RuntimeGeneration generation, SessionExit reason) {
    queue_->reportSessionExit(generation, reason);
}

} // namespace nuclearboat::sdk::application
