// M12 · 预览与确认分开持有。终态和同一发布点的目录必须同时可见。验证见 U12、B04、实窗。
#include "catalog-client.hpp"
#include "desktop-text.hpp"
#include "export-file-selection.hpp"
#include "import-file-selection.hpp"
#include <QDateTime>
#include <QLocale>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <mutex>
#include <set>
#include <utility>

namespace nuclearboat::ui::presentation {
using namespace contract;
namespace {
constexpr std::pair<PasswordViewProtocol, PasswordProtocol> passwordProtocols[]{
    {PasswordViewProtocol::Http, PasswordProtocol::Http},
    {PasswordViewProtocol::Socks5, PasswordProtocol::Socks5},
    {PasswordViewProtocol::ShadowsocksAes128Gcm, PasswordProtocol::ShadowsocksAes128Gcm},
    {PasswordViewProtocol::TrojanTls, PasswordProtocol::TrojanTls}};
// UI 与公开协议分别演进，未知枚举不得映射为手动或覆盖已确认的偏好。
std::optional<UpdateFrequency> projectFrequency(DesktopUpdateFrequency frequency) {
    switch (frequency) {
    case DesktopUpdateFrequency::Manual:
        return UpdateFrequency::Manual;
    case DesktopUpdateFrequency::Hours6:
        return UpdateFrequency::Hours6;
    case DesktopUpdateFrequency::Daily:
        return UpdateFrequency::Daily;
    case DesktopUpdateFrequency::Weekly:
        return UpdateFrequency::Weekly;
    }
    return {};
}
// 读写共用封闭映射，两个枚举的数值没有兼容约定。
constexpr std::pair<ProbeChoice, DesktopProbeMethod> probeChoices[]{
    {ProbeChoice::Tcp, DesktopProbeMethod::Tcp},
    {ProbeChoice::Http, DesktopProbeMethod::Http},
    {ProbeChoice::Icmp, DesktopProbeMethod::Icmp}};
constexpr std::pair<RetentionChoice, DesktopLogRetention> retentionChoices[]{
    {RetentionChoice::Off, DesktopLogRetention::Off},
    {RetentionChoice::Hours24, DesktopLogRetention::Hours24},
    {RetentionChoice::Days7, DesktopLogRetention::Days7},
    {RetentionChoice::Days30, DesktopLogRetention::Days30}};
std::optional<PreferenceView> projectPreferences(const DesktopPreferences& stored) {
    PreferenceView view{stored.preferenceRevision};
    switch (stored.language) {
    case DesktopLanguage::Default:
        view.language = LanguageChoice::Default;
        break;
    case DesktopLanguage::SimplifiedChinese:
        view.language = LanguageChoice::SimplifiedChinese;
        break;
    case DesktopLanguage::English:
        view.language = LanguageChoice::English;
        break;
    default:
        return {};
    }
    const auto profiles = projectFrequency(stored.profileUpdate);
    const auto subscriptions = projectFrequency(stored.subscriptionUpdate);
    const auto region = projectFrequency(stored.regionDatabaseUpdate);
    if (!profiles || !subscriptions || !region)
        return {};
    view.profileUpdate = *profiles;
    view.subscriptionUpdate = *subscriptions;
    view.regionDatabaseUpdate = *region;
    view.vpnReminder = stored.vpnReminder;
    view.gentlePolicy = stored.gentlePolicy;
    view.excludeRoute = stored.excludeRoute;
    view.lightMode = stored.lightMode;
    const auto method = std::ranges::find(probeChoices, stored.probeMethod,
                                          [](const auto& pair) { return pair.second; });
    if (method == std::end(probeChoices))
        return {};
    view.probeMethod = method->first;
    for (const auto& [choice, key] : retentionChoices) {
        if (key == stored.logRetention) {
            view.logRetention = choice;
            return view;
        }
    }
    return {};
}
// M11 尚未收到这份快照。行内状态和观察值必须使用同次发布的语言。
bool englishFor(const CatalogView& view) {
    if (!view.preferences)
        return usesEnglish();
    return view.preferences->language == LanguageChoice::English ||
           (view.preferences->language == LanguageChoice::Default &&
            QLocale::system().language() != QLocale::Chinese);
}
std::string measurementText(const NodeSummary& node, bool english = usesEnglish()) {
    if (node.latencyMilliseconds && *node.latencyMilliseconds && !node.measurementFailure)
        return std::to_string(*node.latencyMilliseconds) + " ms";
    if (node.measurementFailure == MeasurementFailure::timeout)
        return english ? "Timeout" : "超时";
    if (node.measurementFailure == MeasurementFailure::unavailable)
        return english ? "Unavailable" : "不可用";
    if (node.measurementFailure)
        return english ? "Failed" : "失败";
    return {};
}

GroupRefresh refreshState(const SubscriptionRefreshResult& fact) {
    switch (fact.refreshStatus) {
    case RefreshStatus::checking:
        return GroupRefresh::Checking;
    case RefreshStatus::failed:
        return GroupRefresh::Failed;
    case RefreshStatus::cancelled:
        return GroupRefresh::Cancelled;
    case RefreshStatus::skipped:
        return GroupRefresh::Skipped;
    case RefreshStatus::succeeded:
        return GroupRefresh::Idle;
    }
    return GroupRefresh::Unconfirmed;
}

std::string feedback(const PublicError& error) {
    if (error.code == "INPUT.INVALID")
        return uiText("请检查服务器、端口和备注", "Check the server, port and remark.");
    if (error.code == "CATALOG.STALE" || error.code == "RUNTIME.STALE")
        return uiText("目录已变化，请重新操作", "The catalog has changed. Try again.");
    if (error.code == "REQUEST.BUSY")
        return uiText("目录繁忙，请稍后重试", "The catalog is busy. Try again later.");
    if (error.code == "RUNTIME.UNCONFIRMED")
        return uiText("保存结果待核查", "Save not yet confirmed.");
    if (error.code == "STATE.CONFLICT")
        return uiText("节点或目录冲突", "Node or catalog conflict.");
    return uiText("操作未完成，请检查本地目录", "Operation failed. Check the local catalog.");
}

std::string connectionFailure(bool enabling) {
    return enabling ? uiText("连接失败，请重试或选择其他节点",
                             "Connection failed. Try again or select another node.")
                    : uiText("断开失败，请重试", "Disconnect failed. Try again.");
}

std::string routingFailure(OperationKind kind) {
    if (kind == OperationKind::setFallbackPolicy)
        return uiText("无法保存回退设置，请重试", "Could not save fallback settings. Try again.");
    if (kind == OperationKind::setRouteMode || kind == OperationKind::setSceneRouteMode)
        return uiText("无法切换路由，请重试", "Could not switch routing mode. Try again.");
    if (kind == OperationKind::setDefaultRoutingProfile)
        return uiText("无法设置默认配置，请重试", "Could not set default profile. Try again.");
    return uiText("无法启用配置，请重试", "Could not activate profile. Try again.");
}

std::string routingUnconfirmed(OperationKind kind) {
    if (kind == OperationKind::setFallbackPolicy)
        return uiText("回退设置未确认", "Fallback settings unconfirmed.");
    if (kind == OperationKind::setRouteMode || kind == OperationKind::setSceneRouteMode)
        return uiText("路由切换结果未确认", "Routing mode unconfirmed.");
    if (kind == OperationKind::setDefaultRoutingProfile)
        return uiText("默认配置未确认", "Default profile unconfirmed.");
    return uiText("配置启用结果未确认", "Profile activation unconfirmed.");
}

std::string appendFailure(bool subscription) {
    if (subscription)
        return uiText("添加订阅失败，请重试", "Could not add the subscription. Try again.");
    return uiText("添加节点失败，请重试", "Could not add the node. Try again.");
}

std::string restorationUnconfirmed() {
    return uiText("系统代理恢复未确认", "System proxy restoration unconfirmed.");
}

std::string pauseFailure(const std::optional<PublicError>& error,
                         PauseAction action = PauseAction::Idle) {
    if (error && error->code == "RUNTIME.UNCONFIRMED")
        return restorationUnconfirmed();
    if (action == PauseAction::Resume)
        return uiText("恢复连接失败，请重试", "Could not resume. Try again.");
    if (action == PauseAction::Cancel)
        return uiText("取消暂停失败，请重试", "Could not cancel pause. Try again.");
    return uiText("暂停失败，请重试", "Could not pause. Try again.");
}

std::string clearUnconfirmed() {
    return uiText("删除结果未确认", "Deletion unconfirmed.");
}

std::string clearFailure(const std::optional<PublicError>& error = {}) {
    if (error && error->code == "RUNTIME.UNCONFIRMED")
        return error->stage == "stop" ? restorationUnconfirmed() : clearUnconfirmed();
    if (error && (error->code == "CATALOG.STALE" || error->code == "RUNTIME.STALE"))
        return feedback(*error);
    return uiText("删除失败，请重试", "Could not delete nodes. Try again.");
}

NodeRemovalConfirmation removalConfirmation(const ClearNodesScope& scope) {
    NodeRemovalConfirmation confirmation{};
    confirmation.catalogRevision = CatalogRevision{scope.catalogRevision};
    confirmation.runtimeRevision = RuntimeRevision{scope.runtimeRevision};
    if (scope.generation)
        confirmation.generation = RuntimeGeneration{*scope.generation};
    if (scope.selected)
        confirmation.selectedNodeId = NodeId{*scope.selected};
    if (scope.active)
        confirmation.activeNodeId = NodeId{*scope.active};
    return confirmation;
}

ClearAllNodes clearCommand(const ClearNodesScope& scope) {
    const auto confirmation = removalConfirmation(scope);
    return {confirmation.catalogRevision, confirmation.runtimeRevision, confirmation};
}

DeleteNodeSubscription deleteCommand(const SubscriptionRemovalScope& scope) {
    auto confirmation = removalConfirmation(scope.catalog);
    const auto source = SubscriptionId{scope.subscriptionId};
    confirmation.subscriptionId = source;
    return {source, confirmation.catalogRevision, confirmation.runtimeRevision, confirmation};
}

std::string selectAgain() {
    return uiText("节点已变化，请重新选择", "Nodes changed. Select again.");
}

std::string selectionFailure(const std::optional<PublicError>& error = {}) {
    if (error && (error->code == "RUNTIME.STALE" || error->code == "CATALOG.STALE"))
        return selectAgain();
    return uiText("切换节点失败，请重试", "Could not switch nodes. Try again.");
}

std::optional<std::string> exitFeedback(const DesktopEvent& event, bool confirmedOff,
                                        bool interrupted) {
    const auto* fact = std::get_if<RuntimeStateReconciled>(&event.payload);
    if (!fact || !fact->error || !event.catalogSnapshot)
        return {};
    if (fact->error->stage == "resume") {
        if (interrupted)
            return std::string{};
        if (confirmedOff)
            return uiText("恢复连接失败，请重试", "Could not resume. Try again.");
        if (event.connectionState == ConnectionState::fault &&
            event.proxyLeaseState == ProxyLeaseState::unknown)
            return restorationUnconfirmed();
    }
    if (fact->error->stage == "upstream" && event.connectionState == ConnectionState::fault &&
        event.proxyLeaseState == ProxyLeaseState::unknown)
        return restorationUnconfirmed();
    const bool core = fact->error->stage == "coreExit";
    if (!core && fact->error->stage != "guardExit")
        return {};
    if (confirmedOff)
        return core ? uiText("内核已退出，请重新连接", "Core exited. Reconnect to continue.")
                    : uiText("守护进程已退出，请重新连接", "Guard exited. Reconnect to continue.");
    if (event.connectionState != ConnectionState::fault)
        return {};
    if (event.proxyLeaseState == ProxyLeaseState::releasing)
        return core ? uiText("内核已退出，正在恢复系统代理", "Core exited. Restoring system proxy.")
                    : uiText("守护进程已退出，正在恢复系统代理",
                             "Guard exited. Restoring system proxy.");
    return restorationUnconfirmed();
}

struct RouteOption {
    RouteMode mode;
    RouteViewMode choice;
};
constexpr RouteOption routeOptions[] = {{RouteMode::profile, RouteViewMode::Profile},
                                        {RouteMode::proxy, RouteViewMode::Proxy},
                                        {RouteMode::direct, RouteViewMode::Direct}};
struct SceneOption {
    SceneId id;
    SceneViewId choice;
    const char* chinese;
    const char* english;
};
constexpr SceneOption sceneOptions[]{
    {SceneId::home, SceneViewId::Home, "家庭 Wi-Fi", "Home Wi-Fi"},
    {SceneId::office, SceneViewId::Office, "办公网络", "Office network"},
    {SceneId::publicNetwork, SceneViewId::PublicNetwork, "公共 Wi-Fi", "Public Wi-Fi"}};

PredictedAction predictedAction(PredictedRoute value) {
    switch (value) {
    case PredictedRoute::proxy:
        return PredictedAction::Proxy;
    case PredictedRoute::direct:
        return PredictedAction::Direct;
    case PredictedRoute::reject:
        return PredictedAction::Reject;
    case PredictedRoute::unknown:
        return PredictedAction::Unknown;
    }
    return PredictedAction::Unknown;
}

std::string routeName(RouteMode mode, bool english) {
    switch (mode) {
    case RouteMode::profile:
        return english ? "Profile" : "配置";
    case RouteMode::proxy:
        return english ? "Proxy" : "代理";
    case RouteMode::direct:
        return english ? "Direct" : "直连";
    case RouteMode::scene:
        return english ? "Scene" : "场景";
    }
    return {};
}

std::string elapsedTime(std::uint64_t seconds) {
    return QStringLiteral("%1:%2:%3")
        .arg(qulonglong(seconds / 3600), 2, 10, QLatin1Char('0'))
        .arg(qulonglong(seconds / 60 % 60), 2, 10, QLatin1Char('0'))
        .arg(qulonglong(seconds % 60), 2, 10, QLatin1Char('0'))
        .toStdString();
}

std::string activityResultName(ActivityResult result, bool english) {
    switch (result) {
    case ActivityResult::proxied:
        return english ? "Proxied" : "代理";
    case ActivityResult::direct:
        return english ? "Direct" : "直连";
    case ActivityResult::rejected:
        return english ? "Rejected" : "拒绝";
    case ActivityResult::resolved:
        return english ? "Resolved" : "解析成功";
    case ActivityResult::failed:
        return english ? "Failed" : "失败";
    }
    return {};
}
} // namespace

std::uint64_t nextClientId() {
    static std::atomic<std::uint64_t> serial{1};
    return serial.fetch_add(1, std::memory_order_relaxed);
}

CatalogClient::CatalogClient(DesktopCommands& commands, DesktopQueries& queries,
                             DesktopEvents& events, SdkClient::Post post,
                             std::function<void()> resync, std::function<bool()> disconnect)
    : commands_(commands), queries_(queries), events_(events), post_(std::move(post)),
      resync_(std::move(resync)), disconnect_(std::move(disconnect)) {
    activityTimer_.setSingleShot(true);
    QObject::connect(&activityTimer_, &QTimer::timeout, &activityTimer_, [this] {
        auto owner = shared_from_this();
        if (showStatistics_)
            return owner->finishStatistics({});
        owner->finishActivity({});
    });
    detailsTimer_.setSingleShot(true);
    QObject::connect(&detailsTimer_, &QTimer::timeout, &detailsTimer_, [this] {
        auto owner = shared_from_this();
        if (auto failed = std::exchange(prediction_, {})) {
            cancelDetails();
            return failed(std::nullopt);
        }
        view_.error = readingProfile_
                          ? uiText("配置详情读取超时", "Loading profile details timed out.")
                      : readingConnection_
                          ? uiText("连接详情读取超时", "Loading connection details timed out.")
                          : uiText("节点详情读取超时", "Loading node details timed out.");
        cancelDetails();
        publish();
    });
    recoveryTimer_.setSingleShot(true);
    QObject::connect(&recoveryTimer_, &QTimer::timeout, &recoveryTimer_, [this] {
        auto owner = shared_from_this();
        // 在途操作可等下一份快照。查询本身超时时只说明结果未确认，不能推断已成功。
        if (preferenceRequest_) {
            auto item = tracked_.find(*preferenceRequest_);
            if (item != tracked_.end() && item->second.query)
                finishPreference();
        }
        if (startCancellation_) {
            const auto item = tracked_.find(*startCancellation_);
            if (item != tracked_.end() && item->second.query)
                resolveTracked({*startCancellation_, RequestStatus::unknown});
        }
        if (refreshCancellation_) {
            const auto item = tracked_.find(*refreshCancellation_);
            if (item != tracked_.end() && item->second.query)
                resolveTracked({*refreshCancellation_, RequestStatus::unknown});
        }
        const auto missing =
            std::erase_if(tracked_, [](const auto& item) { return item.second.query.has_value(); });
        if (missing)
            view_.error =
                uiText("未确认操作结果，请核对目录", "Result unconfirmed. Check the catalog.");
        if (tracked_.empty())
            publish();
        else
            resync_();
    });
    timer_.setSingleShot(true);
    QObject::connect(&timer_, &QTimer::timeout, &timer_, [this] {
        auto owner = shared_from_this();
        owner->timeout();
    });
}

// SDK 可在后台投递成功，此时 GUI 尚未接收令牌。关闭时只回收该窗口未领取的候选。
// 后台线程不触碰 CatalogClient、Qt 对象或任何页面回调。
struct CatalogClient::ImportInbox {
    static PreviewToken validatedToken(const ImportPreview& value, bool subscription) {
        if (subscription && value.validSubscription())
            return value.subscription->token;
        if (!subscription && value.validRoutingProfile())
            return value.routingProfile->token;
        return {};
    }
    std::mutex mutex;
    std::map<QueryId, std::pair<SdkInstanceId, PreviewToken>> waiting;
    bool closed{};
};

CatalogClient::~CatalogClient() {
    cancelActivity();
    stopRates();
    if (auto revoke = std::exchange(revokeProfileFile_, {}))
        revoke();
    releaseExport();
    cancelDemoList();
    cancelDetails();
    query_.cancel();
    if (token_) {
        try {
            release(*token_);
        } catch (...) {
            // SDK 关闭时清理未领取的候选，析构不可传播异常。
        }
    }
}

template <class Value, class Callback> auto CatalogClient::onGui(Callback callback) {
    return [weak = weak_from_this(), post = post_, callback](Value value) {
        post([weak, callback, value = std::move(value)] {
            if (auto self = weak.lock())
                callback(*self, value);
        });
    };
}

void CatalogClient::observe(std::function<void(CatalogView)> callback) {
    observe_ = std::move(callback);
    publish();
}

bool CatalogClient::fallbackGroupExists(std::uint64_t group) const {
    return group && std::ranges::count(view_.groups, group, &CatalogGroupView::id) == 1 &&
           std::ranges::find(view_.nodes, group, &NodeView::groupId) != view_.nodes.end();
}

void CatalogClient::projectRouting() {
    auto& routing = view_.routing;
    routing = {};
    routing.changingMode = routingChange_ && routingChange_->targetMode;
    routing.changingFallback = routingChange_ && routingChange_->fallback;
    const bool pending = routing.changingMode || routing.changingFallback;
    const auto& scenes = pending ? routingChange_->priorScenes : scenes_;
    const auto mode = pending ? routingChange_->priorMode : routeMode_;
    // 场景是用户的选择，实际策略仍只允许前三种。未识别的组合不提供写入口。
    const bool known =
        concreteMode(mode) && std::ranges::all_of(scenes.modes, concreteMode) &&
        (!scenes.selected || (validScene(*scenes.selected) &&
                              scenes.modes[static_cast<std::size_t>(*scenes.selected)] == mode)) &&
        std::ranges::count(view_.profiles, true, &RoutingProfileView::active) == 1;
    // 无配置目录的旧端口只读布局。补同步和原请求查回期间不提前移动所选标记。
    routing.showLayout = !pending && view_.available && view_.profiles.empty();
    view_.routingAvailable =
        routing.showLayout || pending || (known && (view_.available || view_.connection));
    if (!view_.routingAvailable || routing.showLayout)
        return;
    routing.canChangeMode = view_.canActivateProfile && !pending;
    const auto& policy = routing.changingFallback ? routingChange_->fallback->prior : fallback_;
    routing.fallback = policy.enabled;
    if (policy.group)
        routing.fallbackGroupId = policy.group->value;
    const bool selected = view_.selected && *view_.selected &&
                          std::ranges::count(view_.nodes, *view_.selected, &NodeView::id) == 1;
    // 显式组消失时不能回落到当前组。原授权仍可关闭。
    routing.groupsAvailable =
        policy.enabled && selected && (!policy.group || fallbackGroupExists(policy.group->value));
    routing.canChangeFallback = routing.canChangeMode && (policy.enabled || selected);
    const bool online = view_.connection.has_value();
    const bool english = englishFor(view_);
    for (const auto& [option, target] : routeOptions) {
        routing.choices.push_back({routeName(option, english), !scenes.selected && mode == option,
                                   online && mode == option, target});
    }
    for (const auto& option : sceneOptions) {
        const auto mapping = scenes.modes[static_cast<std::size_t>(option.id)];
        const auto mapped = std::ranges::find(routeOptions, mapping, &RouteOption::mode);
        if (mapped != std::end(routeOptions))
            routing.scenes.push_back({option.choice, english ? option.english : option.chinese,
                                      mapped->choice, scenes.selected == option.id});
    }
}

void CatalogClient::publish() {
    // 补查原清空请求时保留已显示行，换实例或关窗时撤销页面。
    view_.activityInstance =
        (synchronized_ || (activityClear_ && activityClear_->pageCurrent)) && !closing_
            ? instance_.value
            : 0;
    if (closing_) {
        // 只读同步和原请求结果仍需消费。内部保留真实目录水位，外层撤销所有写授权。
        if (observe_) {
            auto locked = view_;
            locked.available = locked.canChangePreferences = locked.canToggleConnection = false;
            locked.canSelectOnline = false;
            locked.canPauseConnection = false;
            locked.canAppendHttpOnline = false;
            locked.canAppendSubscriptionOnline = false;
            locked.canCancelSubscription = false;
            locked.canRefreshSubscription = false;
            locked.canActivateProfile = false;
            locked.clearScope.reset();
            locked.subscriptionRemovals.clear();
            locked.interruption.reset();
            locked.routing.canChangeMode = false;
            locked.routing.canChangeFallback = false;
            locked.activatingProfile = false;
            locked.settingDefaultProfile = false;
            locked.refreshBatch = RefreshBatchState::Idle;
            locked.canTestAll = locked.canTestSingle = locked.canCancelMeasurement = false;
            locked.connectionStart = ConnectionStart::Idle;
            locked.busy = true;
            locked.previewName.reset();
            observe_(std::move(locked));
        }
        return;
    }
    view_.busy =
        reading_.has_value() || pending_.has_value() || !tracked_.empty() || view_.disconnecting;
    // 连接中的目录仍然只读。断开单独授权，不能因此开放目录写入。
    view_.canToggleConnection =
        synchronized_ && connectionAvailable_ && !token_ && !view_.disconnecting &&
        ((!view_.busy && ((view_.available && !view_.offline()) || view_.connection ||
                          view_.pause || view_.waitingNetwork)) ||
         (refreshing_ && view_.connection));
    view_.canSelectOnline =
        !view_.busy && view_.canToggleConnection && view_.connection && onlineSelectionAvailable_;
    view_.canPauseConnection = !view_.offline() && !view_.busy && view_.canToggleConnection &&
                               view_.connection && clearScope_ &&
                               clearScope_->generation == view_.connectionGeneration;
    view_.clearScope.reset();
    if (synchronized_ && loaded_ && !view_.busy && !token_ && clearScope_ &&
        (view_.available || (view_.connection && view_.canToggleConnection)))
        view_.clearScope = clearScope_;
    view_.subscriptionRemovals.clear();
    if (view_.clearScope)
        view_.subscriptionRemovals = removalScopes_;
    view_.canAppendHttpOnline = canAppendOnline(OnlineSource::Http);
    view_.canAppendSubscriptionOnline = canAppendOnline(OnlineSource::Subscription);
    view_.canActivateProfile =
        synchronized_ && loaded_ && !view_.busy && !token_ &&
        (view_.available || (view_.connection && onlineProfileActivationAvailable_));
    projectRouting();
    view_.activatingProfile =
        routingChange_ && routingChange_->kind == OperationKind::activateRoutingProfile;
    view_.settingDefaultProfile =
        routingChange_ && routingChange_->kind == OperationKind::setDefaultRoutingProfile;
    view_.canRefreshSubscription =
        synchronized_ && subscriptionRefreshAvailable_ && !view_.busy && !token_ &&
        (view_.available || (view_.connection && onlineSubscriptionAvailable_));
    view_.refreshBatch = RefreshBatchState::Idle;
    if (refreshCancellation_)
        view_.refreshBatch = RefreshBatchState::Cancelling;
    if (refreshing_ && refreshing_->batch) {
        const auto& batch = *refreshing_->batch;
        const bool canCancel =
            synchronized_ && !view_.disconnecting && !refreshing_->checking && batch.cancellable;
        view_.refreshBatch = batch.cancelling ? RefreshBatchState::Cancelling
                             : canCancel      ? RefreshBatchState::Cancellable
                                              : RefreshBatchState::Waiting;
    }
    view_.cancellingSubscription = onlineAppend_ && onlineAppend_->cancellation.has_value();
    view_.canCancelSubscription = pending_ && onlineAppendCurrent() &&
                                  onlineAppend_->source == OnlineSource::Subscription &&
                                  onlineAppend_->cancellable && !view_.cancellingSubscription;
    view_.connectionStart = ConnectionStart::Idle;
    if (synchronized_ && startCancellation_)
        view_.connectionStart = ConnectionStart::Cancelling;
    else if (synchronized_ && connectionIntent_ && connectionIntent_->enabled &&
             !view_.connection && !view_.waitingNetwork)
        view_.connectionStart = canCancelStart_ && tracked_.empty() ? ConnectionStart::Cancellable
                                                                    : ConnectionStart::Submitting;
    view_.canChangePreferences = synchronized_ && !view_.disconnecting && view_.preferences &&
                                 !reading_ && !onlineAppend_ && tracked_.empty() &&
                                 (!pending_ || measuring_);
    if (!observe_)
        return;
    if (routingChange_) {
        // 完整快照可能先于原请求的补查回复到达。两者核对前保留原来的标记和模式。
        auto pending = view_;
        pending.profiles = routingChange_->prior;
        if (pending.connection && routingChange_->targetMode) {
            pending.connection->active = routingChange_->priorActive;
            pending.connection->route = routeName(routingChange_->priorMode, englishFor(view_));
        }
        observe_(std::move(pending));
        return;
    }
    if (refreshing_) {
        // 仅覆盖目标组的在途文字。确认时间、节点与上次刷新事实仍属于 SDK 快照。
        auto pending = view_;
        if (!refreshing_->stopError.empty())
            pending.error = refreshing_->stopError;
        for (auto& group : pending.groups) {
            if (refreshing_->batch) {
                // 未收到逐源事实时不能假定任务已派发。原有故障在重试期间仍可见。
                if (group.subscriptionId &&
                    refreshing_->batch->waiting.contains(SubscriptionId{*group.subscriptionId}) &&
                    group.refresh != GroupRefresh::Failed &&
                    group.refresh != GroupRefresh::Checking)
                    group.refresh = GroupRefresh::Pending;
            } else if (group.subscriptionId == refreshing_->source.value)
                group.refresh = refreshing_->checking   ? GroupRefresh::Checking
                                : refreshing_->retrying ? GroupRefresh::Retrying
                                                        : GroupRefresh::Updating;
        }
        observe_(std::move(pending));
        return;
    }
    if (!measuring_ || measuring_->catalogRevision.value != view_.catalogRevision) {
        observe_(view_);
        return;
    }
    auto pending = view_;
    pending.measurementPending = true;
    pending.canCancelMeasurement =
        (pending.available ||
         (pending.canMeasureOnline && pending.connection && pending.connectionGeneration)) &&
        !pending.disconnecting && !cancelling_;
    std::set<NodeId> targets(measuring_->nodeIds.begin(), measuring_->nodeIds.end());
    const auto testing = englishFor(view_) ? "Testing" : "测试中";
    for (auto& node : pending.nodes)
        if (targets.contains(NodeId{node.id}))
            node.latency = testing;
    observe_(std::move(pending));
}

void CatalogClient::beginShutdown() {
    if (closing_)
        return;
    closing_ = true;
    cancelActivity();
    stopRates();
    ++exportGeneration_;
    cancelDemoList();
    cancelDetails();
    if (!pending_)
        discard();
    publish();
}

// 同步文件框可重入事件循环。即使选择器仍持有强引用，宿主析构也必须立即撤权。
void CatalogClient::detach() noexcept {
    synchronized_ = false;
    cancelActivity();
    stopRates();
    cancelDetails();
    ++exportGeneration_;
    observe_ = {};
    recoveryTimer_.stop();
    if (importInbox_) {
        decltype(ImportInbox::waiting) waiting;
        {
            std::lock_guard lock(importInbox_->mutex);
            importInbox_->closed = true;
            waiting.swap(importInbox_->waiting);
        }
        for (const auto& [_, entry] : waiting) {
            try {
                if (entry.first == instance_)
                    release(entry.second);
            } catch (...) {
                // 关闭期间 SDK 仍会限期回收未领取候选，不重放写操作。
            }
        }
    }
}

void CatalogClient::pause(bool failed) {
    ++exportGeneration_;
    if (failed || !activityClear_ || !activityClear_->pageCurrent)
        cancelActivity();
    cancelDemoList();
    synchronized_ = false;
    canCancelStart_ = false;
    cancelDetails();
    recoveryTimer_.stop();
    for (auto& [id, entry] : tracked_)
        entry = TrackedRequest{};
    if (failed) {
        if (preferenceRequest_)
            finishPreference();
        startCancellation_.reset();
        refreshCancellation_.reset();
        tracked_.clear();
    }
    view_.available = false;
    clearConnection();
    discard();
    if (failed) {
        finish(uiText("无法同步本地目录", "Could not sync the local catalog."));
    } else {
        publish();
    }
}

void CatalogClient::project(const DesktopSnapshot& snapshot, bool confirmedOff) {
    // 偏好回读可独立推进，不能用目录版本去重，也不能让同实例的旧值覆盖新值。
    const auto& stored = snapshot.preferences;
    if (!stored || !stored->preferenceRevision) {
        view_.preferences.reset();
    } else if (stored->preferenceRevision >= preferenceFloor_) {
        const bool advanced = stored->preferenceRevision > preferenceFloor_;
        preferenceFloor_ = stored->preferenceRevision;
        if (!stored->valid()) {
            view_.preferences.reset();
        } else if (advanced || !view_.preferences) {
            view_.preferences = projectPreferences(*stored);
            if (view_.preferences && matchesPreference_ && matchesPreference_(*view_.preferences))
                view_.preferenceSaveUnconfirmed = false;
        }
    }
    const auto changed = snapshot.catalogRevision.value != view_.catalogRevision ||
                         snapshot.runtimeRevision.value != view_.runtimeRevision;
    const bool loadedBefore = loaded_;
    loaded_ = snapshot.catalogAvailable && snapshot.catalogRevision.valid() &&
              snapshot.runtimeRevision.valid();
    view_.available = loaded_ && confirmedOff && snapshot.validPause();
    // 未注入观察时保持原行为。明确离线只收回依赖网络的权限，不能连带封闭本地目录。
    view_.networkStatus.reset();
    if (snapshot.networkStatus)
        view_.networkStatus =
            *snapshot.networkStatus == NetworkAvailability::offline  ? NetworkViewStatus::Offline
            : *snapshot.networkStatus == NetworkAvailability::online ? NetworkViewStatus::Online
                                                                     : NetworkViewStatus::Unknown;
    view_.canTestSingle = view_.canTestAll = !view_.offline() && snapshot.measurementAvailable;
    subscriptionRefreshAvailable_ =
        !view_.offline() && loaded_ && snapshot.subscriptionRefreshAvailable;
    if (changed || !loaded_)
        cancelDetails();
    if (!loaded_) {
        view_.error = uiText("本地目录不可用", "Local catalog unavailable.");
    } else if (!loadedBefore) {
        view_.error.clear();
    }
    view_.catalogRevision = snapshot.catalogRevision.value;
    view_.runtimeRevision = snapshot.runtimeRevision.value;
    const bool english = englishFor(view_);
    view_.profiles.clear();
    if (loaded_) {
        for (const auto& profile : snapshot.routingProfiles) {
            view_.profiles.push_back({profile.id, profile.displayName, profile.updatedAtUtc,
                                      profile.sizeBytes,
                                      profile.id == snapshot.defaultRoutingProfileId,
                                      profile.id == snapshot.activeRoutingProfileId});
        }
    }
    view_.nodes.clear();
    view_.groups.clear();
    if (refreshing_)
        refreshing_->latest.reset();
    for (const auto& group : snapshot.nodeGroups) {
        CatalogGroupView source{group.groupId.value, group.displayName};
        if (group.subscriptionId) {
            source.subscriptionId = group.subscriptionId->value;
            if (group.lastRefresh && group.lastRefresh->valid() &&
                group.lastRefresh->subscriptionId == *group.subscriptionId) {
                source.refresh = refreshState(*group.lastRefresh);
                source.replaceSource =
                    subscriptionRefreshAvailable_ && source.refresh == GroupRefresh::Failed &&
                    (group.lastRefresh->recoveryAction == RecoveryAction::retry ||
                     group.lastRefresh->recoveryAction == RecoveryAction::replaceSource);
                if (refreshing_ && refreshing_->source == group.subscriptionId)
                    refreshing_->latest = source.refresh;
            }
            if (group.updatedAtUtc && group.updatedAtUtc <= 253402300799ULL)
                source.updatedAt = QDateTime::fromSecsSinceEpoch(qint64(group.updatedAtUtc))
                                       .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
                                       .toStdString();
        }
        view_.groups.push_back(std::move(source));
        for (const auto& node : group.nodes) {
            view_.nodes.push_back({node.nodeId.value,
                                   node.displayName,
                                   node.protocolSummary,
                                   node.favorite,
                                   group.groupId.value,
                                   measurementText(node, english),
                                   {},
                                   node.latencyMilliseconds});
        }
    }
    view_.selected.reset();
    if (snapshot.selectedNodeId)
        view_.selected = snapshot.selectedNodeId->value;
    projectConnection(snapshot);
    // 确认对象来自同一份冻结快照。断开状态不能沿用上次运行的代次或出口。
    clearScope_.reset();
    removalScopes_.clear();
    const bool offline = view_.available && !snapshot.connectionEnabled &&
                         !snapshot.runtimeGeneration && !snapshot.activeNodeId;
    // 仅看节点列表会漏掉空订阅组，也会漏掉失去所选后被界面隐藏的运行引用。
    confirmedEmpty_ = offline && snapshot.nodeGroups.empty() && !snapshot.selectedNodeId &&
                      !snapshot.connectedAtUnixMs && !snapshot.interruptedNodeId &&
                      !snapshot.fallbackEnabled && !snapshot.fallbackGroupId;
    // 单次测速超时、网络未知和进程退出都不能推断为上游中断。
    view_.interruption.reset();
    if (offline && connectionAvailable_ && snapshot.routeMode != RouteMode::direct &&
        snapshot.interruptedNodeId && snapshot.interruptedNodeId == snapshot.selectedNodeId &&
        std::ranges::count(view_.nodes, snapshot.interruptedNodeId->value, &NodeView::id) == 1)
        view_.interruption =
            InterruptedConnectionView{instance_.value, snapshot.interruptedNodeId->value};
    if (loaded_ && !view_.nodes.empty() &&
        (offline || (view_.connection && snapshot.connectionEnabled)) &&
        (!view_.selected || (*view_.selected && std::ranges::count(view_.nodes, *view_.selected,
                                                                   &NodeView::id) == 1))) {
        ClearNodesScope scope{instance_.value, view_.catalogRevision, view_.runtimeRevision};
        scope.selected = view_.selected;
        scope.count = static_cast<int>(view_.nodes.size());
        if (snapshot.runtimeGeneration)
            scope.generation = snapshot.runtimeGeneration->value;
        if (snapshot.activeNodeId)
            scope.active = snapshot.activeNodeId->value;
        clearScope_ = scope;
        for (const auto& group : snapshot.nodeGroups) {
            if (!group.subscriptionId || !group.subscriptionId->valid() || !group.groupId.valid() ||
                (group.lastRefresh && group.lastRefresh->refreshStatus == RefreshStatus::checking))
                continue;
            const auto includes = [&group](const auto& id) {
                return id && std::ranges::any_of(
                                 group.nodes, [&](const auto& node) { return node.nodeId == *id; });
            };
            const bool selected = includes(snapshot.selectedNodeId);
            const bool stop = !offline && (selected || includes(snapshot.activeNodeId));
            // 无关的在线组必须能重载当前计划。命中选择或实际出口则先归还。
            if (!offline && !stop && !onlineProfileActivationAvailable_)
                continue;
            removalScopes_.emplace(
                group.groupId.value,
                SubscriptionRemovalScope{scope, group.subscriptionId->value, group.groupId.value,
                                         static_cast<int>(group.nodes.size()), stop, selected});
        }
    }
    if (view_.offline() ||
        (!view_.available && !(view_.connection && onlineSubscriptionAvailable_)))
        for (auto& group : view_.groups)
            group.replaceSource = false;
    // 尚未交付的远程读取和确认令牌随离线失效。已提交的操作仍等原请求终态。
    if (!pending_ && view_.offline() && remoteImport_ && (importCompletion_ || token_))
        discard();
    // 在线预览仍属于原代次与双版本。断开后不能借离线写入权提交旧令牌。
    if (!pending_ && (reading_ || token_ || profilePicker_) &&
        (changed || (replacement_    ? !replacementCurrent()
                     : onlineAppend_ ? !onlineAppendCurrent()
                                     : !view_.available))) {
        discard();
        view_.error = uiText("目录已变化，请重新操作", "The catalog has changed. Try again.");
    }
}

void CatalogClient::clearConnection() {
    stopRates();
    onlineSelectionAvailable_ = false;
    onlineAppendAvailable_ = false;
    onlineSubscriptionAvailable_ = false;
    onlineProfileActivationAvailable_ = false;
    if (readingConnection_)
        cancelDetails();
    view_.connection.reset();
    view_.pause.reset();
    view_.waitingNetwork = false;
    view_.connectionGeneration = 0;
    view_.canMeasureOnline = false;
    activeNode_ = {};
}

void CatalogClient::projectConnection(const DesktopSnapshot& snapshot) {
    view_.pause.reset();
    view_.waitingNetwork = false;
    // 离线也有已保存的选择，只有确认接管后才能称为当前生效模式。
    const bool modeChanged = routeMode_ != snapshot.routeMode;
    routeMode_ = snapshot.routeMode;
    scenes_ = {snapshot.selectedScene, snapshot.sceneModes};
    fallback_ = {snapshot.fallbackEnabled, snapshot.fallbackGroupId};
    const auto selected = snapshot.selectedNodeId;
    // 单组核查仅封闭目录写入。上次确认的组仍在，入口、租约、实际出口继续独立核实。
    const bool checkingRefresh =
        snapshot.catalogVerification &&
        snapshot.catalogVerification->status == CatalogCommitStatus::checking &&
        ((refreshing_ && snapshot.catalogVerification->requestId == pending_) ||
         std::ranges::any_of(snapshot.nodeGroups, [](const auto& group) {
             return group.lastRefresh && group.lastRefresh->valid() &&
                    group.lastRefresh->subscriptionId == group.subscriptionId &&
                    group.lastRefresh->refreshStatus == RefreshStatus::checking;
         }));
    connectionAvailable_ =
        snapshot.validPause() && snapshot.connectionAvailable && (loaded_ || checkingRefresh) &&
        selected && selected->valid() &&
        std::ranges::find(view_.nodes, selected->value, &NodeView::id) != view_.nodes.end();
    if (snapshot.connectionState == ConnectionState::waitingNetwork) {
        // 等待意图只能由 SDK 发布和消费。没有当代出口，开关只允许撤销。
        clearConnection();
        view_.waitingNetwork = connectionAvailable_ && snapshot.connectionEnabled &&
                               !snapshot.runtimeGeneration && !snapshot.activeNodeId &&
                               !snapshot.connectedAtUnixMs && !snapshot.interruptedNodeId &&
                               snapshot.proxyLeaseState == ProxyLeaseState::none &&
                               std::ranges::count(view_.nodes, selected->value, &NodeView::id) == 1;
        return;
    }
    if (snapshot.connectionState == ConnectionState::paused) {
        clearConnection();
        // 只有 SDK 确认归还并给出一次性计划，才显示时刻。到期由 SDK 唤醒。
        if (connectionAvailable_ && std::in_range<qint64>(snapshot.resumeAtUtc)) {
            const auto time = QDateTime::fromMSecsSinceEpoch(qint64(snapshot.resumeAtUtc));
            if (time.isValid())
                view_.pause = ConnectionPauseView{
                    snapshot.pauseId, time.toString(QStringLiteral("HH:mm")).toStdString(),
                    instance_.value};
        }
        return;
    }
    // 直连仍经已持有的本机入口，且不能同时存在代理出口。其他模式必须核实实际出口。
    if (!connectionAvailable_ || snapshot.connectionState != ConnectionState::on ||
        snapshot.proxyLeaseState != ProxyLeaseState::held || !snapshot.runtimeGeneration ||
        !snapshot.runtimeGeneration->valid())
        return clearConnection();
    std::optional<std::string> activeName;
    if (routeMode_ == RouteMode::direct) {
        if (snapshot.activeNodeId)
            return clearConnection();
    } else {
        if (!snapshot.activeNodeId || !snapshot.activeNodeId->valid())
            return clearConnection();
        const auto active =
            std::ranges::find(view_.nodes, snapshot.activeNodeId->value, &NodeView::id);
        if (active == view_.nodes.end())
            return clearConnection();
        activeName = active->name;
    }
    if (view_.connectionGeneration != snapshot.runtimeGeneration->value ||
        activeNode_ != snapshot.activeNodeId || modeChanged) {
        stopRates();
        cancelDetails();
    }
    view_.connectionGeneration = snapshot.runtimeGeneration->value;
    const bool online = snapshot.connectionEnabled && !view_.offline();
    view_.canMeasureOnline =
        online && snapshot.measurementAvailable && snapshot.onlineMeasurementAvailable;
    onlineSelectionAvailable_ = snapshot.onlineSelectionAvailable && online;
    onlineAppendAvailable_ = snapshot.onlineAppendAvailable && online;
    onlineSubscriptionAvailable_ = snapshot.onlineSubscriptionAvailable && online;
    onlineProfileActivationAvailable_ = snapshot.onlineProfileActivationAvailable && online;
    activeNode_ = snapshot.activeNodeId;
    view_.connection = ActiveConnectionDetailsView{
        std::move(activeName), routeName(routeMode_, englishFor(view_)), {}};
    if (activeNode_)
        view_.connection->activeNodeId = activeNode_->value;
}

bool CatalogClient::selectionMatchesExit(NodeId target) const {
    return routeMode_ == RouteMode::direct ? !activeNode_ : activeNode_ == target;
}

void CatalogClient::inheritVerification(const DesktopSnapshot& snapshot) {
    // 先认领与遗留请求关联的核查事实。原请求的失败终态不能覆盖随后确认的落盘结果。
    const auto& fact = snapshot.catalogVerification;
    if (!fact || !fact->requestId.valid() || pending_)
        return;
    if (fact->status != CatalogCommitStatus::checking && !tracked_.contains(fact->requestId))
        return;
    if (onlineAppend_ || replacement_)
        discard();
    pending_ = fact->requestId;
    const auto& history = snapshot.recentRequestResults;
    const auto found = std::ranges::find(history, *pending_, &RequestResult::requestId);
    if (found != history.end() && found->operationKind == OperationKind::clearAllNodes &&
        found->validTerminal())
        view_.clearingNodes = true;
    if (found != history.end() && found->operationKind == OperationKind::deleteNodeSubscription &&
        found->validTerminal() && found->targetSubscriptionId &&
        found->targetSubscriptionId->valid())
        view_.deletingSubscription = found->targetSubscriptionId->value;
    if (found != history.end() &&
        (found->operationKind == OperationKind::refreshNodeSubscription ||
         found->operationKind == OperationKind::replaceNodeSubscriptionSource) &&
        found->validTerminal() && found->targetSubscriptionId &&
        found->targetSubscriptionId->valid())
        refreshing_ =
            PendingRefresh{*found->targetSubscriptionId, snapshot.catalogRevision.value, true};
    else if (found != history.end() &&
             found->operationKind == OperationKind::refreshAllNodeSubscriptions &&
             found->validTerminal() && found->batchId) {
        refreshing_ = PendingRefresh{{}, snapshot.catalogRevision.value, true};
        refreshing_->batch = RefreshBatch{*found->batchId};
    } else if (found == history.end() && fact->status == CatalogCommitStatus::checking) {
        // 旧终态可能已过期。单源核查仍由该组的稳定来源身份确认。
        for (const auto& group : snapshot.nodeGroups)
            if (group.subscriptionId && group.lastRefresh && group.lastRefresh->valid() &&
                group.lastRefresh->subscriptionId == *group.subscriptionId &&
                group.lastRefresh->refreshStatus == RefreshStatus::checking)
                refreshing_ =
                    PendingRefresh{*group.subscriptionId, snapshot.catalogRevision.value, true};
    }
    // 重建时只认领本次核查对应的选线，不把其他目录写入解释成在线切换。
    if (snapshot.onlineSelectionAvailable && snapshot.connectionEnabled) {
        if (found != history.end() && found->operationKind == OperationKind::selectNode &&
            found->validTerminal() && found->targetNodeId && found->targetNodeId->valid())
            onlineSelection_ = found->targetNodeId;
    }
    if (tracked_.erase(*pending_) && tracked_.empty())
        recoveryTimer_.stop();
}

bool CatalogClient::applyVerification(const DesktopSnapshot& snapshot) {
    const auto& fact = snapshot.catalogVerification;
    if (!fact || fact->requestId != pending_)
        return false;
    if (removalPending()) {
        if (fact->status == CatalogCommitStatus::checking || !loaded_) {
            view_.error = uiText("正在核查删除结果", "Checking deletion");
            deferVerification();
        } else if (fact->status != CatalogCommitStatus::committed)
            finish(clearFailure());
        else
            finish(removalVisible() ? "" : clearUnconfirmed());
        return true;
    }
    if (refreshing_) {
        if (fact->status == CatalogCommitStatus::checking || !loaded_) {
            refreshing_->checking = true;
            view_.error.clear();
            deferVerification();
        } else {
            finishRefresh(fact->status == CatalogCommitStatus::committed ? GroupRefresh::Idle
                                                                         : GroupRefresh::Failed);
        }
        return true;
    }
    if (routingChange_) {
        if (fact->status == CatalogCommitStatus::checking || !loaded_) {
            view_.error =
                routingChange_->fallback ? uiText("正在核查回退设置", "Checking fallback settings")
                : routingChange_->targetMode ? uiText("正在核查路由", "Checking routing mode")
                                             : uiText("正在核查配置", "Checking profile.");
            deferVerification();
        } else if (fact->status == CatalogCommitStatus::committed)
            finish(routingChangeVisible() ? "" : routingUnconfirmed(routingChange_->kind));
        else
            finish(routingFailure(routingChange_->kind));
        return true;
    }
    if (fact->status == CatalogCommitStatus::checking || !loaded_) {
        if (onlineAppend_)
            onlineAppend_->cancellable = false;
        // 原请求已经终结，但表单还不能重新保存。仅等独立事实或补读快照。
        awaitingSelectionFact_ = onlineSelection_.has_value();
        if (!onlineSelection_)
            view_.error = uiText("保存结果待核查", "Save not yet confirmed.");
        deferVerification();
    } else if (onlineSelection_) {
        if (fact->status != CatalogCommitStatus::committed)
            finish(selectionFailure());
        else if (view_.selected != onlineSelection_->value ||
                 (view_.connection && !selectionMatchesExit(*onlineSelection_)))
            finish(selectAgain());
        else
            finish({});
    } else if (onlineAppend_ && onlineAppend_->source == OnlineSource::Subscription) {
        if (fact->status != CatalogCommitStatus::committed)
            finish(appendFailure(true));
        else
            finish(appendedSubscriptionVisible()
                       ? ""
                       : uiText("保存结果待核查", "Save not yet confirmed."));
    } else {
        finish(fact->status == CatalogCommitStatus::committed
                   ? ""
                   : uiText("未写入本地目录，请重试",
                            "Could not save to the local catalog. Try again."));
    }
    return true;
}

void CatalogClient::restoreRequests(const DesktopSnapshot& snapshot,
                                    std::optional<RequestId> localStop) {
    // 若旧窗口提交后在发布前关闭，结果可能已在新窗口首个快照中。优先采用同水位事实。
    for (auto id : snapshot.pendingRequestIds) {
        if (id.valid() && id != pending_ && id != localStop &&
            (!onlineAppend_ || id != onlineAppend_->cancellation))
            tracked_.try_emplace(id);
    }
    inheritVerification(snapshot);
    for (const auto& result : snapshot.recentRequestResults) {
        if (tracked_.contains(result.requestId) && result.validTerminal() &&
            (!result.eventSequence || *result.eventSequence <= sequence_))
            resolveTracked(result);
    }
    queryTracked();
}

void CatalogClient::queryTracked() {
    if (tracked_.empty()) {
        recoveryTimer_.stop();
        return;
    }
    // 分批读取，给快照和用户主动查询保留余量。每一轮仅限本实例和本次快照。
    constexpr int maxReading = 4;
    auto active = std::ranges::count_if(
        tracked_, [](const auto& item) { return item.second.query.has_value(); });
    for (auto& [id, entry] : tracked_) {
        if (active >= maxReading)
            break;
        if (entry.query || entry.waitingForEvent)
            continue;
        ++active;
        entry.query = QueryId{nextClientId()};
        entry.handle = queries_.runQuery(
            GetRequestResult{*entry.query, instance_, id},
            onGui<RequestResultReply>([id](CatalogClient& self, const RequestResultReply& reply) {
                auto found = self.tracked_.find(id);
                if (found == self.tracked_.end() || found->second.query != reply.queryId)
                    return;
                const auto* value = std::get_if<RequestResult>(&reply.result);
                if (!reply.protocolVersion.supported() || reply.sdkInstanceId != self.instance_ ||
                    !value || value->requestId != id) {
                    self.resolveTracked({id, RequestStatus::unknown});
                } else if (value->eventSequence && *value->eventSequence > self.sequence_) {
                    return self.resync_();
                } else {
                    self.resolveTracked(*value);
                }
                self.queryTracked();
                self.publish();
            }));
    }
    recoveryTimer_.start(3000);
}

void CatalogClient::resolveTracked(const RequestResult& result) {
    auto item = tracked_.find(result.requestId);
    if (item == tracked_.end())
        return;
    if (result.status == RequestStatus::pending) {
        if (!pending_ && result.operationKind == OperationKind::deleteNodeSubscription &&
            result.validPending() && result.targetSubscriptionId) {
            pending_ = result.requestId;
            view_.deletingSubscription = result.targetSubscriptionId->value;
            tracked_.erase(item);
            timer_.start(3000);
            return;
        }
        if (!pending_ && result.operationKind == OperationKind::refreshAllNodeSubscriptions &&
            result.validPending() && result.batchId) {
            // 重建时没有原批次冻结列表。展示已发布的逐组事实，不用当前目录猜测剩余来源。
            pending_ = result.requestId;
            refreshing_ = PendingRefresh{{}, view_.catalogRevision};
            refreshing_->batch = RefreshBatch{*result.batchId};
            refreshing_->batch->cancellable = result.cancellable;
            tracked_.erase(item);
            timer_.start(3000);
            return;
        }
        if (!pending_ &&
            (result.operationKind == OperationKind::refreshNodeSubscription ||
             result.operationKind == OperationKind::replaceNodeSubscriptionSource) &&
            result.validPending() && result.targetSubscriptionId &&
            std::ranges::any_of(view_.groups, [&](const auto& group) {
                return group.subscriptionId == result.targetSubscriptionId->value;
            })) {
            pending_ = result.requestId;
            refreshing_ = PendingRefresh{*result.targetSubscriptionId, view_.catalogRevision};
            refreshing_->restoredReplacement =
                result.operationKind == OperationKind::replaceNodeSubscriptionSource;
            tracked_.erase(item);
            timer_.start(3000);
            return;
        }
        // 重建窗口只认领可核实的原请求。取消必须指向同一实例和当前所选节点的启动。
        if (!pending_ && result.operationKind == OperationKind::setConnectionEnabled &&
            result.validPending() && result.cancellable && result.targetNodeId &&
            result.targetNodeId->value == view_.selected && connectionAvailable_ &&
            view_.available) {
            pending_ = result.requestId;
            connectionIntent_ = SetConnectionEnabled{true, result.targetNodeId,
                                                     CatalogRevision{view_.catalogRevision},
                                                     RuntimeRevision{view_.runtimeRevision}};
            canCancelStart_ = true;
            tracked_.erase(item);
            timer_.start(3000);
            return;
        }
        if (!pending_ && result.operationKind == OperationKind::testNodeLatency &&
            result.validPending() && result.cancellable && view_.available) {
            pending_ = result.requestId;
            measuring_ = TestNodeLatency{result.targetNodeIds, *result.batchId,
                                         CatalogRevision{view_.catalogRevision}};
            tracked_.erase(item);
            timer_.start(3000);
            return;
        }
        item->second.handle.cancel();
        item->second.query.reset();
        item->second.waitingForEvent = true;
        return;
    }
    if (result.requestId == preferenceRequest_)
        return finishPreference();
    tracked_.erase(item);
    if (result.requestId == refreshCancellation_) {
        refreshCancellation_.reset();
        return;
    }
    if (result.requestId == startCancellation_) {
        // 补快照时取消终态可能先被读取。保留取消意图直至原启动也已结清。
        if (!connectionIntent_)
            startCancellation_.reset();
        if (!result.validTerminal() && view_.error.empty())
            view_.error = uiText("取消结果未确认", "Cancellation unconfirmed.");
        return;
    }
    // 新窗口没有发起项的焦点，偏好失败不能误报为目录冲突。当前偏好仍以新快照为准。
    if (result.operationKind == OperationKind::updateDesktopPreferences && result.validTerminal())
        return;
    if ((result.operationKind == OperationKind::clearAllNodes ||
         result.operationKind == OperationKind::deleteNodeSubscription) &&
        result.validTerminal()) {
        if (result.error)
            view_.error = clearFailure(result.error);
        return;
    }
    if ((result.operationKind == OperationKind::activateRoutingProfile ||
         result.operationKind == OperationKind::setRouteMode ||
         result.operationKind == OperationKind::setSceneRouteMode ||
         result.operationKind == OperationKind::setFallbackPolicy ||
         result.operationKind == OperationKind::setDefaultRoutingProfile) &&
        result.validTerminal()) {
        if (result.error)
            view_.error = routingFailure(*result.operationKind);
        return;
    }
    if (result.operationKind == OperationKind::refreshNodeSubscription ||
        result.operationKind == OperationKind::replaceNodeSubscriptionSource ||
        result.operationKind == OperationKind::refreshAllNodeSubscriptions)
        return; // 重建后的终态以当前组的 lastRefresh 为准，不能覆盖较新的同组事实。
    if (result.operationKind == OperationKind::setConnectionEnabled && result.validTerminal()) {
        if (result.error)
            view_.error = connectionFailure(result.targetNodeId.has_value());
        return;
    }
    if ((result.operationKind == OperationKind::pauseConnection ||
         result.operationKind == OperationKind::resumeConnection) &&
        result.validTerminal()) {
        if (result.error)
            view_.error =
                pauseFailure(result.error, result.operationKind == OperationKind::resumeConnection
                                               ? PauseAction::Resume
                                               : PauseAction::Idle);
        return;
    }
    if (view_.connection && result.operationKind == OperationKind::selectNode && result.error) {
        view_.error = selectionFailure(result.error);
        return;
    }
    if (!result.validTerminal())
        view_.error =
            uiText("未确认操作结果，请核对目录", "Result unconfirmed. Check the catalog.");
    else if (result.error)
        view_.error = feedback(*result.error);
}

void CatalogClient::restore(const DesktopSnapshot& snapshot, bool confirmedOff,
                            std::optional<RequestId> localStop) {
    if (instance_.valid() && instance_ != snapshot.sdkInstanceId) {
        cancelActivity();
        cancelDemoList();
        cancelDetails();
        discard();
        tracked_.clear();
        view_.preferences.reset();
        preferenceFloor_ = 0;
        view_.preferenceSaveUnconfirmed = false;
        preferenceRequest_.reset();
        startCancellation_.reset();
        refreshCancellation_.reset();
        canCancelStart_ = false;
        matchesPreference_ = {};
        view_.error.clear();
        releaseExport();
        submittingList_.reset();
        activityClear_ = {};
        if (pending_) {
            pending_.reset();
            view_.clearingNodes = false;
            clearingRevision_ = 0;
            view_.deletingSubscription.reset();
            removing_.reset();
            connectionIntent_.reset();
            view_.pausing = false;
            view_.pauseAction = PauseAction::Idle;
            pausedSelection_.reset();
            onlineSelection_.reset();
            routingChange_.reset();
            onlineAppend_.reset();
            replacement_.reset();
            refreshing_.reset();
            selectionInSnapshot_ = awaitingSelectionFact_ = false;
            measuring_.reset();
            cancelling_.reset();
            view_.error = uiText("服务已重启，请核对目录", "Service restarted. Check the catalog.");
        }
    }
    synchronized_ = true;
    instance_ = snapshot.sdkInstanceId;
    if (refreshing_ && refreshing_->batch && sequence_ != snapshot.eventSequence) {
        // 发生缺口时，已带组内事实的来源优先显示当前状态。无新事件的定时核对保留等待项。
        for (const auto& group : snapshot.nodeGroups)
            if (group.lastRefresh && group.lastRefresh->valid() &&
                group.lastRefresh->subscriptionId == group.subscriptionId)
                refreshing_->batch->waiting.erase(group.lastRefresh->subscriptionId);
    }
    sequence_ = snapshot.eventSequence;
    project(snapshot, confirmedOff);
    restoreRequests(snapshot, localStop);
    if (applyVerification(snapshot))
        return;
    if (pending_) {
        if (awaitingSelectionFact_)
            return deferVerification();
        const auto inFlight = [&](RequestId id) {
            return std::ranges::find(snapshot.pendingRequestIds, id) !=
                   snapshot.pendingRequestIds.end();
        };
        selectionInSnapshot_ = onlineSelection_ && inFlight(*pending_);
        const auto& history = snapshot.recentRequestResults;
        const auto found = std::ranges::find(history, *pending_, &RequestResult::requestId);
        if (refreshing_ && refreshing_->batch)
            refreshing_->batch->inSnapshot = inFlight(*pending_);
        if (found != history.end())
            return resolve(*found);
        if ((removalPending() || routingChange_ || onlineAppend_ ||
             (refreshing_ && !refreshing_->batch)) &&
            inFlight(*pending_))
            return deferVerification();
        measurementInSnapshot_ = measuring_ && inFlight(*pending_);
        // 快照已确认整批仍在执行，无须为每个超时再增加一次请求。
        // 取消回执丢失时，先核实原任务仍可取消，绝不自动重发。
        if (measurementInSnapshot_ && (!cancelling_ || inFlight(*cancelling_)))
            return deferVerification();
        verify(measurementInSnapshot_ ? cancelling_ : std::nullopt);
    }
    publish();
}

void CatalogClient::receive(const DesktopEvent& event, bool confirmedOff) {
    sequence_ = event.eventSequence;
    if (const auto* fact = std::get_if<SubscriptionRefreshFact>(&event.payload);
        fact && fact->requestId == pending_) {
        if (!event.catalogSnapshot || !refreshing_ || !refreshing_->batch ||
            fact->batchId != refreshing_->batch->id || !fact->source.valid())
            return resync_();
        auto& batch = *refreshing_->batch;
        if (!batch.sources.empty() &&
            std::ranges::find(batch.sources, fact->source.subscriptionId) == batch.sources.end())
            return resync_();
        batch.waiting.erase(fact->source.subscriptionId);
        timer_.start(3000);
    }
    if (event.catalogSnapshot)
        inheritVerification(*event.catalogSnapshot);
    if (const auto* terminal = std::get_if<RequestResult>(&event.payload);
        terminal && tracked_.contains(terminal->requestId)) {
        if (terminal->requestId == preferenceRequest_ &&
            terminal->status == RequestStatus::succeeded && !event.catalogSnapshot)
            return resync_();
        resolveTracked(*terminal);
        queryTracked();
    }
    if (event.catalogSnapshot) {
        project(*event.catalogSnapshot, confirmedOff);
        if (auto message = exitFeedback(event, confirmedOff, view_.interruption.has_value()))
            view_.error = std::move(*message);
        if (applyVerification(*event.catalogSnapshot))
            return;
    } else {
        // 轻量事件没有实际出口。能力开启时，缺少冻结投影的状态变化要先补快照。
        if (connectionAvailable_ &&
            (confirmedOff != view_.available ||
             (event.connectionState == ConnectionState::paused) != view_.pause.has_value() ||
             (event.connectionState == ConnectionState::waitingNetwork) != view_.waitingNetwork ||
             event.catalogRevision.value != view_.catalogRevision ||
             event.runtimeRevision.value != view_.runtimeRevision ||
             (view_.connection &&
              (event.connectionState != ConnectionState::on ||
               event.proxyLeaseState != ProxyLeaseState::held ||
               event.runtimeGeneration != RuntimeGeneration{view_.connectionGeneration}))))
            return resync_();
        view_.available = loaded_ && confirmedOff;
        // 同代次的轻量事件不撤销仍获授权的在线订阅预览。
        if (!view_.available && !pending_ && !onlineAppend_ && !replacementCurrent())
            discard();
    }
    if (auto result = std::get_if<RequestResult>(&event.payload);
        result && result->requestId == pending_) {
        if ((result->status == RequestStatus::succeeded || (refreshing_ && refreshing_->batch)) &&
            !event.catalogSnapshot && !submittingList_ && !exportCount_ && !activityClear_)
            return resync_();
        return resolve(*result);
    }
    publish();
}

bool CatalogClient::writable() const {
    return !closing_ && !view_.disconnecting && view_.available && !pending_ && !reading_ &&
           tracked_.empty();
}

bool CatalogClient::onlineSourceAvailable(OnlineSource source) const {
    return synchronized_ && !closing_ && view_.connection &&
           (source == OnlineSource::Subscription ? onlineSubscriptionAvailable_
                                                 : onlineAppendAvailable_);
}

bool CatalogClient::canAppendOnline(OnlineSource source) const {
    return !view_.disconnecting && onlineSourceAvailable(source) && !pending_ && !reading_ &&
           tracked_.empty();
}

void CatalogClient::bindOnlineAppend(OnlineSource source) {
    onlineAppend_ = OnlineAppend{CatalogRevision{view_.catalogRevision},
                                 RuntimeRevision{view_.runtimeRevision},
                                 RuntimeGeneration{view_.connectionGeneration},
                                 NodeId{*view_.selected},
                                 activeNode_,
                                 view_.nodes.size(),
                                 source,
                                 view_.groups.size()};
}

bool CatalogClient::onlineAppendCurrent() const {
    return onlineAppend_ && onlineSourceAvailable(onlineAppend_->source) &&
           onlineAppend_->catalog.value == view_.catalogRevision &&
           onlineAppend_->runtime.value == view_.runtimeRevision &&
           onlineAppend_->generation.value == view_.connectionGeneration &&
           onlineAppend_->selected.value == view_.selected && onlineAppend_->active == activeNode_;
}

bool CatalogClient::appendedSubscriptionVisible() const {
    if (!onlineAppend_ || !onlineAppend_->summary || !loaded_ ||
        view_.catalogRevision <= onlineAppend_->catalog.value ||
        view_.groups.size() != onlineAppend_->groups + 1)
        return false;
    const auto& group = view_.groups.back();
    const auto& expected = *onlineAppend_->summary;
    return group.id && group.subscriptionId == group.id && !group.updatedAt.empty() &&
           group.name == expected.name &&
           view_.nodes.size() == onlineAppend_->count + expected.nodeCount &&
           std::ranges::count(view_.nodes, group.id, &NodeView::groupId) == expected.nodeCount;
}

void CatalogClient::release(PreviewToken token) {
    // 清理不占用前台等待。退出时 SDK 也会统一清理残存预览。
    commands_.submitCommand({instance_, RequestId{nextClientId()}, ReleaseImportPreview{token}},
                            [](CommandReceipt) {});
}

void CatalogClient::discard() {
    remoteImport_ = false;
    if (!pending_) {
        onlineAppend_.reset();
        replacement_.reset();
    }
    profilePicker_.reset();
    if (auto revoke = std::exchange(revokeProfileFile_, {}))
        revoke();
    importCompletion_ = {};
    timer_.stop();
    reading_.reset();
    query_.cancel();
    if (auto token = std::exchange(token_, {}))
        release(*token);
    view_.previewName.reset();
}

void CatalogClient::cancelActivity() noexcept {
    if (activityClear_)
        activityClear_->pageCurrent = false;
    activityTimer_.stop();
    activityId_.reset();
    showActivity_ = {};
    showStatistics_ = {};
    nextActivityCursor_ = 0;
    activityCursors_.clear();
    firstActivityPage_.reset();
    activityGrant_.reset();
    firstActivityGrant_.reset();
    activityQuery_.cancel();
}

void CatalogClient::finishStatistics(std::optional<TrafficStatsView> stats) {
    auto display = std::exchange(showStatistics_, {});
    cancelActivity();
    if (display)
        display(std::move(stats));
}

void CatalogClient::requestStatistics(TrafficPeriod period, ShowTrafficStats display) {
    if (!display)
        return;
    if (closing_ || !synchronized_ || !instance_.valid() ||
        (period != TrafficPeriod::Today && period != TrafficPeriod::Week))
        return display({});
    // 日志与统计互斥占用同一正文。切换范围直接释放旧读取，独立于高频速率订阅。
    cancelActivity();
    const auto range =
        period == TrafficPeriod::Today ? TrafficRange::today : TrafficRange::lastSevenDays;
    const GetTrafficStats request{QueryId{nextClientId()}, instance_, range};
    activityId_ = request.queryId;
    showStatistics_ = std::move(display);
    activityTimer_.start(3000);
    auto receive = onGui<TrafficStatsReply>([request, period](CatalogClient& self,
                                                              const TrafficStatsReply& reply) {
        if (self.closing_ || !self.synchronized_ || self.activityId_ != request.queryId ||
            self.instance_ != request.sdkInstanceId || reply.queryId != request.queryId ||
            reply.sdkInstanceId != request.sdkInstanceId)
            return;
        const auto* stats = std::get_if<TrafficStats>(&reply.result);
        if (!reply.protocolVersion.supported() || !stats || stats->range != request.range ||
            !stats->valid())
            return self.finishStatistics({});
        TrafficStatsView view{};
        view.period = period;
        view.available = stats->available;
        if (view.available) {
            // 按 SDK 的固定偏移还原本地日期，不能再用机器当前时区做第二次换算。
            const auto localDays =
                stats->startUtcHour / 24 +
                std::uint64_t((int(stats->startUtcHour % 24) + stats->utcOffsetHours) / 24);
            const QDate lastStart(9999, 12, period == TrafficPeriod::Today ? 31 : 25);
            if (localDays > std::uint64_t(QDate(1970, 1, 1).daysTo(lastStart)))
                return self.finishStatistics({});
            view.firstDate =
                QDate(1970, 1, 1).addDays(qint64(localDays)).toString(Qt::ISODate).toStdString();
            view.utcOffsetHours = stats->utcOffsetHours;
            view.uploadBytes = stats->uploadBytes;
            view.downloadBytes = stats->downloadBytes;
            for (const auto& point : stats->buckets)
                view.buckets.push_back(
                    {point.uploadBytes, point.downloadBytes, point.measured, point.gap});
        }
        self.finishStatistics(std::move(view));
    });
    try {
        auto handle = queries_.runQuery(request, std::move(receive));
        if (activityId_ == request.queryId)
            activityQuery_ = std::move(handle);
    } catch (...) {
        if (activityId_ == request.queryId)
            finishStatistics({});
    }
}

void CatalogClient::finishActivity(std::optional<ActivityPageView> page) {
    auto show = std::exchange(showActivity_, {});
    activityTimer_.stop();
    activityId_.reset();
    activityQuery_.cancel();
    if (!page)
        cancelActivity();
    if (show)
        show(std::move(page));
}

void CatalogClient::requestActivity(ActivityCategory category, ActivityNavigation step,
                                    ShowActivityPage display) {
    if (!display)
        return;
    if (closing_ || !synchronized_ || !instance_.valid() ||
        (activityClear_ && activityClear_->category == category) ||
        (step != ActivityNavigation::First && (activityId_ || category != activityCategory_)) ||
        (category != ActivityCategory::Proxy && category != ActivityCategory::Dns))
        return display({});
    // 首次查询没有游标。仅保留第一页脱敏结果，后续页以同一范围的游标回读。
    std::uint64_t cursor{};
    if (step == ActivityNavigation::First) {
        cancelActivity();
    } else if (step == ActivityNavigation::Next && nextActivityCursor_) {
        cursor = nextActivityCursor_;
    } else if (step == ActivityNavigation::Previous && !activityCursors_.empty()) {
        nextActivityCursor_ = activityCursors_.back();
        activityCursors_.pop_back();
        if (activityCursors_.empty()) {
            auto first = firstActivityPage_;
            activityGrant_ = firstActivityGrant_;
            if (first && activityGrant_) {
                activityGrant_->scope = nextClientId();
                first->clearScope = activityGrant_->scope;
            }
            return display(std::move(first));
        }
        cursor = activityCursors_.back();
    } else {
        return display({});
    }
    // 日志不占用目录写入或详情查询。时间、结果与耗时是唯一可交付的记录字段。
    const auto id = QueryId{nextClientId()};
    const auto instance = instance_;
    const auto kind = category == ActivityCategory::Dns ? LogCategory::dns : LogCategory::proxy;
    constexpr std::uint32_t pageSize = 20;
    activityGrant_.reset();
    activityCategory_ = category;
    activityId_ = id;
    showActivity_ = std::move(display);
    activityTimer_.start(3000);
    auto deliver = onGui<ActivityLogReply>(
        [id, instance, kind, cursor, step](CatalogClient& self, const ActivityLogReply& reply) {
            if (self.activityId_ != id || self.instance_ != instance || self.closing_ ||
                !self.synchronized_ || reply.queryId != id || reply.sdkInstanceId != instance)
                return;
            const auto* page = std::get_if<ActivityLogPage>(&reply.result);
            if (!reply.protocolVersion.supported() || !page || page->category != kind ||
                !page->valid() || page->rows.size() > pageSize ||
                (cursor && page->nextCursor == cursor))
                return self.finishActivity({});
            ActivityPageView result{page->available, {}, page->nextCursor != 0, cursor != 0};
            const bool english = englishFor(self.view_);
            for (const auto& row : page->rows) {
                if (!std::in_range<qint64>(row.observedAtUtcMs))
                    return self.finishActivity({});
                const auto time = QDateTime::fromMSecsSinceEpoch(qint64(row.observedAtUtcMs));
                auto label = activityResultName(row.result, english);
                if (!time.isValid() || label.empty())
                    return self.finishActivity({});
                result.rows.push_back(
                    {time.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")).toStdString(),
                     std::move(label), row.durationMs});
            }
            if (page->clearToken) {
                result.clearScope = nextClientId();
                self.activityGrant_ = ActivityGrant{instance, self.activityCategory_,
                                                    result.clearScope, *page->clearToken};
            }
            if (step == ActivityNavigation::First && page->nextCursor) {
                self.firstActivityPage_ = result;
                self.firstActivityGrant_ = self.activityGrant_;
            }
            if (step == ActivityNavigation::Next)
                self.activityCursors_.push_back(cursor);
            self.nextActivityCursor_ = page->nextCursor;
            self.finishActivity(std::move(result));
        });
    QueryHandle handle;
    try {
        if (kind == LogCategory::dns)
            handle =
                queries_.runQuery(ListDnsLogs{id, instance, cursor, pageSize}, std::move(deliver));
        else
            handle = queries_.runQuery(ListProxyLogs{id, instance, cursor, pageSize},
                                       std::move(deliver));
    } catch (...) {
        if (activityId_ == id)
            finishActivity({});
        return;
    }
    if (activityId_ == id)
        activityQuery_ = std::move(handle);
    else
        handle.cancel();
}

void CatalogClient::cancelDetails() {
    detailsTimer_.stop();
    readingConnection_ = false;
    readingProfile_ = false;
    prediction_ = {};
    detailsId_.reset();
    detailsQuery_.cancel();
}

void CatalogClient::stopRates() noexcept {
    // 先撤销已投递到 GUI 的回调，再归还采样需求。同代次重开也不能沿用旧窗口的值。
    ++rateEpoch_;
    showRates_ = {};
    lastSample_ = 0;
    rateSubscription_.release();
}

std::function<void()> CatalogClient::observeRates(ShowConnectionRates display) {
    if (!display || !synchronized_ || closing_ || !view_.connection || view_.busy)
        return {};
    stopRates();
    const auto epoch = rateEpoch_;
    showRates_ = std::move(display);
    const SubscribeToTelemetry request{instance_, RuntimeGeneration{view_.connectionGeneration}};
    rateSubscription_ = events_.subscribeToTelemetry(
        request, onGui<ConnectionRateSample>(
                     [epoch, request](CatalogClient& self, const ConnectionRateSample& sample) {
                         if (self.rateEpoch_ != epoch || !self.showRates_ || !self.synchronized_ ||
                             self.closing_ || !self.view_.connection ||
                             self.instance_ != request.sdkInstanceId ||
                             self.view_.connectionGeneration != request.runtimeGeneration.value ||
                             sample.sdkInstanceId != request.sdkInstanceId ||
                             sample.runtimeGeneration != request.runtimeGeneration ||
                             sample.sampleId <= self.lastSample_)
                             return;
                         // 与可靠事件各有序号。速率只取较新值，允许跳号，未知值清空上一读数。
                         self.lastSample_ = sample.sampleId;
                         const auto deliver = self.showRates_;
                         if (!sample.rates)
                             return deliver({});
                         deliver(TrafficRatesView{sample.rates->uploadBytesPerSecond,
                                                  sample.rates->downloadBytesPerSecond});
                     }));
    return [weak = weak_from_this(), epoch] {
        if (auto self = weak.lock(); self && self->rateEpoch_ == epoch)
            self->stopRates();
    };
}

void CatalogClient::requestConnectionDetails(
    std::function<void(ActiveConnectionDetailsView)> display) {
    cancelDetails();
    if (!display || !synchronized_ || !view_.connection || view_.busy)
        return;
    const GetConnectionDetails query{QueryId{nextClientId()}, instance_,
                                     RuntimeGeneration{view_.connectionGeneration}};
    readingConnection_ = true;
    detailsId_ = query.queryId;
    detailsTimer_.start(3000);
    detailsQuery_ = queries_.runQuery(
        query, onGui<ConnectionDetailsReply>([query, display = std::move(display)](
                                                 CatalogClient& self,
                                                 const ConnectionDetailsReply& reply) {
            if (self.detailsId_ != query.queryId || reply.queryId != query.queryId ||
                self.instance_ != reply.sdkInstanceId || self.instance_ != query.sdkInstanceId)
                return;
            self.cancelDetails();
            const auto* detail = std::get_if<ConnectionDetails>(&reply.result);
            const auto& view = self.view_;
            if (!reply.protocolVersion.supported() || !detail || !view.connection ||
                query.runtimeGeneration.value != view.connectionGeneration ||
                detail->runtimeGeneration != query.runtimeGeneration ||
                detail->selectedNodeId.value != view.selected ||
                detail->activeNodeId != self.activeNode_ || detail->routeMode != self.routeMode_ ||
                view.connection->route.empty()) {
                self.view_.error = uiText("连接详情不可用", "Connection details unavailable.");
                return self.publish();
            }
            auto result = *view.connection;
            result.duration = elapsedTime(detail->elapsedSeconds);
            result.localHttpPort = detail->localHttpPort;
            // 回退时应切回用户选择，不能用历史目标覆盖它。
            if (const auto previous = detail->previousNodeId;
                view.canSelectOnline && self.activeNode_ == detail->selectedNodeId && previous &&
                previous->valid() && *previous != detail->selectedNodeId &&
                std::ranges::find(view.nodes, previous->value, &NodeView::id) != view.nodes.end())
                result.previousNodeId = previous->value;
            display(std::move(result));
        }));
}

void CatalogClient::predictDomainRoute(std::uint64_t id, std::string destination,
                                       ShowRoutePrediction display) {
    if (!display)
        return;
    const auto profile = std::ranges::find(view_.profiles, id, &RoutingProfileView::id);
    const auto queryId = QueryId{nextClientId()};
    const auto catalog = CatalogRevision{view_.catalogRevision};
    const auto runtime = RuntimeRevision{view_.runtimeRevision};
    PredictDomainRoute query{queryId, instance_, id, catalog, runtime, std::move(destination)};
    if (closing_ || !synchronized_ || !loaded_ || view_.busy || token_ || prediction_ ||
        !view_.routingAvailable || (!view_.available && !view_.connection) ||
        profile == view_.profiles.end() || !profile->active ||
        std::ranges::count(view_.profiles, id, &RoutingProfileView::id) != 1 ||
        !query.validEnvelope())
        return display(std::nullopt);

    // 仅目的地交给 SDK。回调和计时器不捕获链接，复测只用受检的规范主机名。
    cancelDetails();
    prediction_ = std::move(display);
    detailsId_ = queryId;
    detailsTimer_.start(3000);
    using Reply = QueryReply<DomainRoutePrediction>;
    detailsQuery_ = queries_.runQuery(
        std::move(query), onGui<Reply>([queryId, instance = instance_, id, catalog,
                                        runtime](CatalogClient& self, const Reply& reply) {
            if (self.detailsId_ != queryId || !self.prediction_ || self.instance_ != instance ||
                reply.queryId != queryId || reply.sdkInstanceId != instance)
                return;
            auto deliver = std::exchange(self.prediction_, {});
            self.cancelDetails();
            const auto* result = std::get_if<DomainRoutePrediction>(&reply.result);
            if (!reply.protocolVersion.supported() || !result || !result->valid() ||
                result->ruleLine > 512 || result->profileId != id ||
                result->catalogRevision != catalog || result->runtimeRevision != runtime ||
                result->routeMode != self.routeMode_ ||
                self.view_.catalogRevision != catalog.value ||
                self.view_.runtimeRevision != runtime.value || !self.view_.routingAvailable)
                return deliver(std::nullopt);
            const auto mode =
                std::ranges::find(routeOptions, result->routeMode, &RouteOption::mode);
            if (mode == std::end(routeOptions))
                return deliver(std::nullopt);
            deliver(RoutePredictionView{id, catalog.value, runtime.value, mode->choice,
                                        result->ruleLine, predictedAction(result->matched),
                                        predictedAction(result->effective), result->host});
        }));
}

void CatalogClient::requestProfileDetails(std::uint64_t id, ShowProfileRules display) {
    if (!id || !display || closing_ || !synchronized_ || !loaded_ || view_.busy || token_ ||
        (!view_.available && !view_.connection) ||
        std::ranges::count(view_.profiles, id, &RoutingProfileView::id) != 1)
        return;
    cancelDetails();
    const GetRoutingProfile query{QueryId{nextClientId()}, instance_, id,
                                  CatalogRevision{view_.catalogRevision}};
    readingProfile_ = true;
    detailsId_ = query.queryId;
    detailsTimer_.start(3000);
    using Reply = QueryReply<RoutingProfileDetails>;
    detailsQuery_ = queries_.runQuery(
        query, onGui<Reply>([query, display = std::move(display)](CatalogClient& self,
                                                                  const Reply& reply) {
            if (self.detailsId_ != query.queryId || reply.queryId != query.queryId ||
                reply.sdkInstanceId != query.sdkInstanceId || self.instance_ != query.sdkInstanceId)
                return;
            self.cancelDetails();
            const auto* detail = std::get_if<RoutingProfileDetails>(&reply.result);
            const auto item =
                std::ranges::find(self.view_.profiles, query.profileId, &RoutingProfileView::id);
            std::size_t bytes{};
            if (!reply.protocolVersion.supported() || !detail ||
                detail->catalogRevision != query.catalogRevision ||
                self.view_.catalogRevision != query.catalogRevision.value ||
                detail->profileId != query.profileId || item == self.view_.profiles.end() ||
                detail->name != item->name || detail->rules.empty() || detail->rules.size() > 512 ||
                std::ranges::any_of(detail->rules, [&](const auto& rule) {
                    bytes += rule.size();
                    return bytes > 32 * 1024 || rule.empty() ||
                           rule.find_first_of("\r\n\0", 0, 3) != std::string::npos ||
                           rule.find("://") != std::string::npos;
                })) {
                self.view_.error = uiText("配置详情不可用", "Profile details unavailable.");
                return self.publish();
            }
            display(detail->rules);
        }));
    if (!view_.error.empty()) {
        view_.error.clear();
        publish();
    }
}

void CatalogClient::requestDetails(std::uint64_t id, ShowNodeDetails display) {
    cancelDetails();
    if (!loaded_ || !display ||
        std::ranges::find(view_.nodes, id, &NodeView::id) == view_.nodes.end())
        return;
    const GetNodeDetails query{QueryId{nextClientId()},
                               instance_,
                               CatalogRevision{view_.catalogRevision},
                               NodeId{id},
                               {},
                               writable()};
    detailsId_ = query.queryId;
    detailsTimer_.start(3000);
    detailsQuery_ = queries_.runQuery(
        query, onGui<NodeDetailsReply>([query, display = std::move(display)](
                                           CatalogClient& self, const NodeDetailsReply& reply) {
            if (self.detailsId_ != query.queryId || reply.queryId != query.queryId ||
                self.instance_ != reply.sdkInstanceId || self.instance_ != query.sdkInstanceId)
                return;
            self.cancelDetails();
            const auto* detail = std::get_if<NodeDetails>(&reply.result);
            const auto node =
                std::ranges::find(self.view_.nodes, query.nodeId.value, &NodeView::id);
            if (!reply.protocolVersion.supported() || !detail ||
                detail->catalogRevision != query.catalogRevision ||
                query.catalogRevision.value != self.view_.catalogRevision ||
                detail->node.nodeId != query.nodeId || node == self.view_.nodes.end() ||
                node->groupId != detail->groupId.value || node->name != detail->node.displayName ||
                node->protocol != detail->node.protocolSummary ||
                node->favorite != detail->node.favorite) {
                self.view_.error = uiText("节点详情不可用", "Node details unavailable.");
                return self.publish();
            }
            NodeDetailsView result{node->id, measurementText(detail->node), detail->udpForwarding,
                                   detail->tcpFastOpen};
            if (query.forEditing && self.writable() && detail->editor) {
                const auto& entry = *detail->editor;
                const auto protocol = std::ranges::find(passwordProtocols, entry.passwordProtocol,
                                                        [](auto pair) { return pair.second; });
                if (protocol == std::end(passwordProtocols) ||
                    (entry.vless && entry.passwordProtocol != PasswordProtocol::Http)) {
                    self.view_.error = uiText("节点详情不可用", "Node details unavailable.");
                    return self.publish();
                }
                result.editor = NodeEditorView{entry.host,
                                               entry.port,
                                               entry.authenticated,
                                               {},
                                               protocol->first,
                                               entry.certificateName,
                                               !entry.vless && detail->tcpFastOpen.value_or(false)};
                if (entry.vless)
                    result.editor->vless = VlessViewOptions{
                        entry.vless->tls, entry.vless->vision, entry.vless->multiplex,
                        entry.vless->tcpFastOpen, entry.vless->xudp};
            }
            display(std::move(result));
        }));
}

void CatalogClient::preview(ManualNodeInput input) {
    const bool online = canAppendOnline(OnlineSource::Http);
    if (token_ || (!writable() && !online) ||
        (online &&
         (input.vless || input.edit || input.passwordProtocol != PasswordViewProtocol::Http)))
        return;
    if (input.vless && input.vless->xudp) {
        view_.error = uiText("UDP 转发不可用", "UDP forwarding is unavailable.");
        return publish();
    }
    const auto protocol = std::ranges::find(passwordProtocols, input.passwordProtocol,
                                            [](auto pair) { return pair.first; });
    if (protocol == std::end(passwordProtocols) ||
        (!input.certificateName.empty() &&
         !(input.vless ? input.vless->tls
                       : input.passwordProtocol == PasswordViewProtocol::TrojanTls)) ||
        (input.vless && (input.passwordProtocol != PasswordViewProtocol::Http ||
                         input.passwordTcpFastOpen || !input.username.empty())) ||
        (!input.vless && ((input.passwordProtocol == PasswordViewProtocol::ShadowsocksAes128Gcm ||
                           input.passwordProtocol == PasswordViewProtocol::TrojanTls)
                              ? (!input.username.empty() || (!input.edit && input.password.empty()))
                              : input.username.empty() != input.password.empty()))) {
        view_.error = uiText("请检查节点类型和认证信息", "Check the node type and credentials.");
        return publish();
    }
    if (online)
        bindOnlineAppend(OnlineSource::Http);
    view_.error.clear();
    reading_ = QueryId{nextClientId()};
    timer_.start(3000);
    PreviewImport request{*reading_, instance_};
    if (input.vless) {
        ManualVless node{std::move(input.host), input.port, std::move(input.remark),
                         std::move(input.password),
                         VlessOptions{input.vless->tls, input.vless->vision, input.vless->multiplex,
                                      input.vless->tcpFastOpen, input.vless->xudp}};
        node.certificateName = std::move(input.certificateName);
        if (input.edit)
            node.edit =
                ManualVless::Target{NodeId{input.edit->id}, CatalogRevision{input.edit->revision},
                                    input.edit->favorite};
        request.source = std::move(node);
    } else if (!input.edit && protocol->second == PasswordProtocol::Http &&
               input.username.empty() && !input.passwordTcpFastOpen) {
        // 旧版匿名 HTTP 没有传输选项。显式快速打开需走有类型的预览。
        request.host = std::move(input.host);
        request.port = input.port;
        request.remark = std::move(input.remark);
    } else {
        ManualPasswordNode fields{std::move(input.host),
                                  input.port,
                                  std::move(input.remark),
                                  std::move(input.username),
                                  std::move(input.password),
                                  protocol->second,
                                  std::move(input.certificateName),
                                  input.passwordTcpFastOpen};
        if (input.edit)
            request.source =
                EditPasswordNode{NodeId{input.edit->id}, CatalogRevision{input.edit->revision},
                                 std::move(fields), input.edit->favorite};
        else
            request.source = std::move(fields);
    }
    query_ = queries_.runQuery(
        std::move(request), onGui<PreviewReply>([](CatalogClient& self, const PreviewReply& reply) {
            if (!reply.protocolVersion.supported() || reply.sdkInstanceId != self.instance_)
                return;
            const auto* value = std::get_if<ImportPreview>(&reply.result);
            if (self.reading_ != reply.queryId) {
                // SDK 已投递而窗口刚好撤销时，普通 cancel 无法回收此令牌。
                if (value && !value->demoNodeCount && !value->demoList && !value->routingProfile &&
                    !value->subscription && value->token.valid() && !(value->token.value >> 62) &&
                    value->token != self.token_)
                    self.release(value->token);
                return;
            }
            self.reading_.reset();
            self.query_.cancel();
            self.timer_.stop();
            if (value && !value->demoNodeCount && !value->demoList && !value->routingProfile &&
                !value->subscription && value->token.valid() && !(value->token.value >> 62)) {
                self.token_ = value->token;
                self.view_.previewName = value->name;
            } else if (auto error = std::get_if<PublicError>(&reply.result)) {
                self.view_.error = feedback(*error);
            } else {
                self.view_.error = uiText("预览无效", "Invalid preview.");
            }
            if (!self.token_)
                self.onlineAppend_.reset();
            self.publish();
        }));
    publish();
}

// 冲突后其他窗口可能只改了语言。版本前进不能代替对本次目标字段的确认。
template <class Change, class T>
void CatalogClient::submitPreference(Change change, T PreferenceView::* field, T value) {
    if (closing_ || !view_.canChangePreferences || !view_.preferences ||
        (*view_.preferences).*field == value)
        return;
    auto before = view_.preferences->revision;
    matchesPreference_ = [before, field, value](const PreferenceView& actual) {
        return actual.revision > before && actual.*field == value;
    };
    // 与测速同时提交时，各自持有请求 ID。偏好回执绝不能结束或顶替当前批次。
    const RequestId id{nextClientId()};
    preferenceRequest_ = id;
    tracked_[id].waitingForEvent = true;
    view_.preferenceSaveUnconfirmed = false;
    recoveryTimer_.start(3000);
    commands_.submitCommand(
        {instance_, id, UpdateDesktopPreferences{before, change}},
        onGui<CommandReceipt>([](CatalogClient& self, const CommandReceipt& receipt) {
            if (receipt.sdkInstanceId != self.instance_ ||
                receipt.requestId != self.preferenceRequest_)
                return;
            if (!receipt.protocolVersion.supported())
                return self.resync_();
            if (!receipt.accepted()) {
                self.finishPreference();
                self.publish();
            }
        }));
    publish();
}

void CatalogClient::finishPreference() {
    tracked_.erase(*preferenceRequest_);
    preferenceRequest_.reset();
    if (tracked_.empty())
        recoveryTimer_.stop();
    view_.preferenceSaveUnconfirmed =
        !view_.preferences || !matchesPreference_ || !matchesPreference_(*view_.preferences);
}

bool CatalogClient::beginProfileChange(std::uint64_t id, CatalogRevision catalog,
                                       RuntimeRevision runtime, OperationKind kind,
                                       bool requireDefault) {
    if (!view_.canActivateProfile || !synchronized_ || !id || pending_ || token_ ||
        catalog.value != view_.catalogRevision || runtime.value != view_.runtimeRevision ||
        std::ranges::count(view_.profiles, id, &RoutingProfileView::id) != 1)
        return false;
    const auto target = std::ranges::find(view_.profiles, id, &RoutingProfileView::id);
    if ((kind == OperationKind::setDefaultRoutingProfile ? target->isDefault : target->active) ||
        (requireDefault &&
         (!target->isDefault ||
          std::ranges::count(view_.profiles, true, &RoutingProfileView::isDefault) != 1)))
        return false;
    cancelDetails();
    routingChange_ = RoutingChange{id, catalog, runtime, kind, view_.profiles};
    return true;
}

bool CatalogClient::beginRouteChange(RouteMode mode, std::optional<SceneId> scene,
                                     CatalogRevision catalog, RuntimeRevision runtime,
                                     OperationKind kind) {
    if (!view_.routing.canChangeMode || !synchronized_ || pending_ || token_ ||
        catalog.value != view_.catalogRevision || runtime.value != view_.runtimeRevision ||
        (scene && !validScene(*scene)))
        return false;
    if (kind == OperationKind::setSceneRouteMode) {
        if (!scene || !concreteMode(mode) ||
            scenes_.modes[static_cast<std::size_t>(*scene)] == mode)
            return false;
    } else if (scene) {
        if (mode != RouteMode::scene || scenes_.selected == scene)
            return false;
    } else if (!concreteMode(mode) || (!scenes_.selected && mode == routeMode_)) {
        return false;
    }
    cancelDetails();
    routingChange_ =
        RoutingChange{std::nullopt,   catalog,
                      runtime,        kind,
                      view_.profiles, mode,
                      routeMode_,     view_.connection ? view_.connection->active : std::nullopt,
                      scene,          scenes_};
    return true;
}

void CatalogClient::clearActivity(ActivityCategory category, std::uint64_t scope,
                                  std::function<void(bool)> done) {
    if (!done)
        return;
    if (closing_ || !synchronized_ || pending_ || reading_ || token_ || view_.busy || activityId_ ||
        activityClear_ || !activityGrant_ || activityGrant_->instance != instance_ ||
        activityGrant_->category != category || activityGrant_->scope != scope)
        return done(false);
    const auto kind = category == ActivityCategory::Dns ? LogCategory::dns : LogCategory::proxy;
    const ClearActivityLogs command{kind, activityGrant_->token};
    // 清理上界由来源签发，派发即消费本页授权。失败后只能重新读页领取。
    activityGrant_.reset();
    firstActivityGrant_.reset();
    if (firstActivityPage_)
        firstActivityPage_->clearScope = 0;
    activityClear_ = PendingActivityClear{category, std::move(done)};
    submit(command);
}

void CatalogClient::submit(CommandPayload payload) {
    if (closing_)
        return;
    if (const auto* command = std::get_if<ClearAllNodes>(&payload)) {
        if (!view_.clearScope || !synchronized_ || pending_ || token_ ||
            *command != clearCommand(*view_.clearScope))
            return;
        cancelDetails();
        view_.clearingNodes = true;
        clearingRevision_ = view_.catalogRevision;
    } else if (const auto* command = std::get_if<DeleteNodeSubscription>(&payload)) {
        const auto id = command->subscriptionId.value;
        const auto group = std::ranges::find(view_.groups, id, &CatalogGroupView::subscriptionId);
        if (!synchronized_ || pending_ || token_ || !view_.clearScope ||
            group == view_.groups.end() ||
            std::ranges::count(view_.groups, id, &CatalogGroupView::subscriptionId) != 1)
            return;
        const auto grant = view_.subscriptionRemovals.find(group->id);
        if (grant == view_.subscriptionRemovals.end() || *command != deleteCommand(grant->second))
            return;
        cancelDetails();
        removing_ = grant->second;
        view_.deletingSubscription = id;
    } else if (const auto* command = std::get_if<SetFallbackPolicy>(&payload)) {
        const FallbackPolicy target{command->fallbackEnabled, command->groupId};
        if (!synchronized_ || pending_ || token_ || !view_.routing.canChangeFallback ||
            command->catalogRevision.value != view_.catalogRevision ||
            command->runtimeRevision.value != view_.runtimeRevision || target == fallback_ ||
            (target.enabled &&
             (!view_.selected || (fallback_.enabled && !view_.routing.groupsAvailable))) ||
            (target.group && (!target.enabled || !fallbackGroupExists(target.group->value))))
            return;
        cancelDetails();
        routingChange_ =
            RoutingChange{std::nullopt,
                          command->catalogRevision,
                          command->runtimeRevision,
                          OperationKind::setFallbackPolicy,
                          view_.profiles,
                          std::nullopt,
                          routeMode_,
                          {},
                          {},
                          scenes_,
                          FallbackWrite{fallback_, target, view_.selected, activeNode_}};
    } else if (const auto* command = std::get_if<SetRouteMode>(&payload)) {
        if (!beginRouteChange(command->routeMode, command->sceneId, command->catalogRevision,
                              command->runtimeRevision, OperationKind::setRouteMode))
            return;
    } else if (const auto* command = std::get_if<SetSceneRouteMode>(&payload)) {
        if (!beginRouteChange(command->routeMode, command->sceneId, command->catalogRevision,
                              command->runtimeRevision, OperationKind::setSceneRouteMode))
            return;
    } else if (const auto* command = std::get_if<ActivateRoutingProfile>(&payload)) {
        if (!beginProfileChange(command->profileId, command->catalogRevision,
                                command->runtimeRevision, OperationKind::activateRoutingProfile,
                                command->requireDefault))
            return;
    } else if (const auto* command = std::get_if<SetDefaultRoutingProfile>(&payload)) {
        if (!beginProfileChange(command->profileId, command->catalogRevision,
                                command->runtimeRevision, OperationKind::setDefaultRoutingProfile,
                                false))
            return;
    } else if (const auto* change = std::get_if<ReplaceNodeSubscriptionSource>(&payload)) {
        if (!replacementCurrent() || pending_ || !replacement_->count ||
            change->subscriptionId != replacement_->source ||
            change->catalogRevision != replacement_->catalog ||
            change->runtimeRevision != replacement_->runtime || change->previewToken != token_ ||
            (change->previewToken.value >> 61) != 7)
            return;
        token_.reset();
        refreshing_ = PendingRefresh{change->subscriptionId, view_.catalogRevision, false, true};
        cancelDetails();
    } else if (const auto* all = std::get_if<RefreshAllNodeSubscriptions>(&payload)) {
        if (!synchronized_ || !view_.canRefreshSubscription || pending_ || token_ ||
            !all->batchId.valid())
            return;
        RefreshBatch batch{all->batchId};
        for (const auto& group : view_.groups) {
            if (!group.subscriptionId)
                continue;
            const SubscriptionId id{*group.subscriptionId};
            if (!id.valid() || group.refresh == GroupRefresh::Checking ||
                !batch.waiting.insert(id).second)
                return;
            batch.sources.push_back(id);
        }
        if (batch.sources.empty())
            return;
        refreshing_ = PendingRefresh{{}, view_.catalogRevision};
        refreshing_->batch = std::move(batch);
        cancelDetails();
    } else if (const auto* refresh = std::get_if<RefreshNodeSubscription>(&payload)) {
        const auto source = refresh->subscriptionId;
        const auto group =
            std::ranges::find(view_.groups, source.value, &CatalogGroupView::subscriptionId);
        if (!synchronized_ || !view_.canRefreshSubscription || pending_ || token_ ||
            !source.valid() || group == view_.groups.end() ||
            group->refresh == GroupRefresh::Checking ||
            std::ranges::count(view_.groups, source.value, &CatalogGroupView::subscriptionId) != 1)
            return;
        refreshing_ = PendingRefresh{source, view_.catalogRevision, false,
                                     group->refresh == GroupRefresh::Failed ||
                                         group->refresh == GroupRefresh::Unconfirmed};
        cancelDetails();
    } else if (const auto* pause = std::get_if<PauseConnection>(&payload)) {
        if (!synchronized_ || !view_.canPauseConnection || pending_ || token_ ||
            pause->runtimeGeneration.value != view_.connectionGeneration ||
            pause->durationSeconds != 300)
            return;
        view_.pausing = true;
        cancelDetails();
    } else if (const auto* resume = std::get_if<ResumeConnection>(&payload)) {
        if (!synchronized_ || view_.offline() || !view_.canToggleConnection || pending_ || token_ ||
            !view_.pause || view_.pause->pauseId != resume->pauseId)
            return;
        view_.pauseAction = PauseAction::Resume;
        pausedSelection_ = view_.selected;
    } else if (const auto* connection = std::get_if<SetConnectionEnabled>(&payload)) {
        if (!synchronized_ || !view_.canToggleConnection || pending_ || token_)
            return;
        if (view_.pause) {
            if (connection->enabled)
                return;
            view_.pauseAction = PauseAction::Cancel;
            pausedSelection_ = view_.selected;
        } else
            connectionIntent_ = *connection;
        canCancelStart_ = false;
        cancelDetails();
    } else if (const auto* selection = std::get_if<SelectNode>(&payload);
               selection && view_.canSelectOnline) {
        // 回退时重选原目标是明确的换线请求。直连和已在使用该目标时仍抑制重复写。
        if (!synchronized_ || pending_ || token_ || !selection->nodeId.valid() ||
            (selection->nodeId.value == view_.selected &&
             selectionMatchesExit(selection->nodeId)) ||
            std::ranges::find(view_.nodes, selection->nodeId.value, &NodeView::id) ==
                view_.nodes.end())
            return;
        onlineSelection_ = selection->nodeId;
        cancelDetails();
    } else if (const auto* commit = std::get_if<CommitImport>(&payload); commit && onlineAppend_) {
        if (!canAppendOnline(onlineAppend_->source) || !onlineAppendCurrent() ||
            commit->token != token_ || commit->catalogRevision != onlineAppend_->catalog ||
            commit->runtimeRevision != onlineAppend_->runtime ||
            commit->subscription != (onlineAppend_->source == OnlineSource::Subscription) ||
            commit->subscription != onlineAppend_->summary.has_value() || commit->routingProfile ||
            commit->demoList)
            return;
        token_.reset();
        view_.previewName.reset();
    } else if (std::holds_alternative<ClearActivityLogs>(payload)) {
        if (!activityClear_)
            return;
    } else if (const auto* test = std::get_if<TestNodeLatency>(&payload)) {
        // 在线测速仍需同步的目录与有效代次。保留普通写命令的断开限制。
        if (!synchronized_ || !loaded_ || view_.busy || token_ || view_.offline() ||
            test->catalogRevision.value != view_.catalogRevision ||
            (!view_.available &&
             (!view_.canMeasureOnline || !view_.connection || !view_.connectionGeneration)))
            return;
    } else if (!writable() || token_) {
        return;
    }
    view_.error.clear();
    pending_ = RequestId{nextClientId()};
    if (const auto* test = std::get_if<TestNodeLatency>(&payload))
        measuring_ = *test;
    std::optional<PreviewToken> submittedToken;
    if (const auto* commit = std::get_if<CommitImport>(&payload))
        submittedToken = commit->token;
    if (const auto* change = std::get_if<ReplaceNodeSubscriptionSource>(&payload))
        submittedToken = change->previewToken;
    timer_.start(3000);
    commands_.submitCommand(
        {instance_, *pending_, std::move(payload)},
        onGui<CommandReceipt>([submittedToken](CatalogClient& self, const CommandReceipt& receipt) {
            if (receipt.sdkInstanceId != self.instance_ || receipt.requestId != self.pending_)
                return;
            if (!receipt.protocolVersion.supported())
                return self.resync_();
            if (receipt.error) {
                // 拒绝发生于核销之前，不能让重复拒绝耗尽有限的预览槽。
                if (submittedToken)
                    self.release(*submittedToken);
                if (self.removalPending())
                    return self.finish(clearFailure(receipt.error));
                if (self.routingChange_)
                    return self.finish(routingFailure(self.routingChange_->kind));
                if (self.onlineSelection_)
                    return self.finish(selectionFailure(receipt.error));
                if (self.view_.pausing || self.pausedSelection_)
                    return self.finish(pauseFailure(receipt.error, self.view_.pauseAction));
                if (self.refreshing_ && self.refreshing_->batch)
                    return self.finish(uiText("更新失败，请重试", "Refresh failed. Try again."));
                if (self.refreshing_)
                    return self.finishRefresh(GroupRefresh::Failed);
                if (self.onlineAppend_)
                    return self.finish(
                        appendFailure(self.onlineAppend_->source == OnlineSource::Subscription));
                self.finish(self.connectionIntent_
                                ? connectionFailure(self.connectionIntent_->enabled)
                                : feedback(*receipt.error));
            } else if (self.refreshing_ && self.refreshing_->batch) {
                self.refreshing_->batch->cancellable = true;
                self.publish();
            } else if (self.connectionIntent_ && self.connectionIntent_->enabled &&
                       !self.startCancellation_) {
                self.canCancelStart_ = true;
                self.publish();
            } else if (self.onlineAppend_ &&
                       self.onlineAppend_->source == OnlineSource::Subscription) {
                self.onlineAppend_->cancellable = true;
                self.publish();
            }
        }));
    publish();
}

void CatalogClient::cancelSubscriptionCommit() {
    if (closing_ || !pending_ || !onlineAppendCurrent() || !view_.canCancelSubscription ||
        onlineAppend_->source != OnlineSource::Subscription || onlineAppend_->cancellation)
        return;
    const RequestId cancel{nextClientId()};
    onlineAppend_->cancellation = cancel;
    // 原提交先终结。取消可能输给落盘，不能用取消命令的受理、成功或冲突替代提交事实。
    commands_.submitCommand(
        {instance_, cancel, CancelRequest{*pending_}},
        onGui<CommandReceipt>([](CatalogClient& self, const CommandReceipt& receipt) {
            if (self.onlineAppend_ && receipt.sdkInstanceId == self.instance_ &&
                receipt.requestId == self.onlineAppend_->cancellation &&
                (!receipt.protocolVersion.supported() || !receipt.accepted()))
                self.resync_();
        }));
    publish();
}

void CatalogClient::cancelConnectionStart() {
    if (closing_ || !synchronized_ || !pending_ || !connectionIntent_ ||
        !connectionIntent_->enabled || !canCancelStart_ || startCancellation_ || !tracked_.empty())
        return;
    canCancelStart_ = false;
    const RequestId cancel{nextClientId()};
    startCancellation_ = cancel;
    tracked_[cancel].waitingForEvent = true;
    recoveryTimer_.start(3000);
    // 取消和原启动各有一个终态。先到的受理或撤销均不能恢复开关。
    commands_.submitCommand(
        {instance_, cancel, CancelRequest{*pending_}},
        onGui<CommandReceipt>([](CatalogClient& self, const CommandReceipt& receipt) {
            if (receipt.sdkInstanceId != self.instance_ ||
                receipt.requestId != self.startCancellation_ ||
                !self.tracked_.contains(receipt.requestId))
                return;
            if (!receipt.protocolVersion.supported())
                return self.resync_();
            if (!receipt.accepted()) {
                self.tracked_.erase(receipt.requestId);
                self.startCancellation_.reset();
                self.resync_();
            }
        }));
    publish();
}

void CatalogClient::cancelRefreshAll() {
    if (closing_ || !synchronized_ || !pending_ || !refreshing_ || !refreshing_->batch ||
        refreshCancellation_ || view_.refreshBatch != RefreshBatchState::Cancellable)
        return;
    const RequestId cancel{nextClientId()};
    refreshCancellation_ = cancel;
    refreshing_->batch->cancelling = true;
    tracked_[cancel].waitingForEvent = true;
    recoveryTimer_.start(3000);
    // 取消有独立的终态。它不能撤回已提交来源，也不能提前结清原批次。
    commands_.submitCommand(
        {instance_, cancel, CancelRequest{*pending_}},
        onGui<CommandReceipt>([](CatalogClient& self, const CommandReceipt& receipt) {
            if (receipt.sdkInstanceId != self.instance_ ||
                receipt.requestId != self.refreshCancellation_)
                return;
            if (!receipt.protocolVersion.supported())
                return self.resync_();
            if (!receipt.accepted()) {
                self.tracked_.erase(receipt.requestId);
                self.refreshCancellation_.reset();
                if (self.refreshing_ && self.refreshing_->batch)
                    self.refreshing_->batch->cancelling = false;
                self.resync_();
            }
        }));
    publish();
}

void CatalogClient::cancelMeasurement() {
    if (closing_ || !pending_ || !measuring_ || cancelling_)
        return;
    cancelling_ = RequestId{nextClientId()};
    // 取消是独立请求。保留原测试的句柄与计时，直到原请求终态到达。
    commands_.submitCommand(
        {instance_, *cancelling_, CancelRequest{*pending_}},
        onGui<CommandReceipt>([](CatalogClient& self, const CommandReceipt& receipt) {
            if (receipt.sdkInstanceId != self.instance_ || receipt.requestId != self.cancelling_)
                return;
            if (!receipt.accepted()) {
                self.cancelling_.reset();
                self.resync_();
            }
        }));
    publish();
}

void CatalogClient::finishRefreshStop(StopState outcome, bool confirmedOff,
                                      bool projectionFollows) {
    view_.disconnecting = false;
    if (!confirmedOff) {
        view_.error = outcome == StopState::Rejected || outcome == StopState::Failed
                          ? connectionFailure(false)
                          : uiText("连接状态未确认", "Connection status unconfirmed.");
        if (refreshing_)
            refreshing_->stopError = view_.error;
    }
    // 同一可靠事件还要投影租约与目录。不能先在上一帧重新授权开关。
    if (!projectionFollows)
        publish();
}

void CatalogClient::finishRefresh(GroupRefresh status) {
    // 批量每组事实取自最新快照。过期汇总或单项失败都不能改写其他组。
    if (status == GroupRefresh::Unconfirmed && refreshing_->batch && refreshing_->batch->inSnapshot)
        return deferVerification();
    if (!refreshing_->batch) {
        for (auto& group : view_.groups)
            if (group.subscriptionId == refreshing_->source.value)
                group.refresh = status;
    }
    finish(std::move(refreshing_->stopError));
}

void CatalogClient::finish(std::string error) {
    auto clearFailed = std::exchange(activityClear_, {});
    view_.clearingNodes = false;
    clearingRevision_ = 0;
    view_.deletingSubscription.reset();
    removing_.reset();
    routingChange_.reset();
    refreshing_.reset();
    replacement_.reset();
    onlineAppend_.reset();
    releaseExport();
    submittingList_.reset();
    pending_.reset();
    connectionIntent_.reset();
    view_.pausing = false;
    view_.pauseAction = PauseAction::Idle;
    pausedSelection_.reset();
    onlineSelection_.reset();
    selectionInSnapshot_ = awaitingSelectionFact_ = false;
    if (startCancellation_ && !tracked_.contains(*startCancellation_))
        startCancellation_.reset();
    canCancelStart_ = false;
    measurementInSnapshot_ = false;
    measuring_.reset();
    cancelling_.reset();
    reading_.reset();
    query_.cancel();
    timer_.stop();
    view_.error = clearFailed ? std::string{} : std::move(error);
    publish();
    view_.demoListResult.reset();
    view_.exportedList.reset();
    view_.subscriptionCancelled = false;
    if (clearFailed)
        clearFailed->done(false);
}

bool CatalogClient::removalPending() const {
    return view_.clearingNodes || view_.deletingSubscription.has_value();
}

bool CatalogClient::removalVisible() const {
    if (view_.clearingNodes)
        return view_.available && confirmedEmpty_ && view_.catalogRevision > clearingRevision_;
    if (!loaded_ || !view_.deletingSubscription ||
        std::ranges::find(view_.groups, view_.deletingSubscription,
                          &CatalogGroupView::subscriptionId) != view_.groups.end())
        return false;
    // 重建只能核对请求与来源。原窗口还持有确认时的组身份、所选及受影响范围。
    if (!removing_)
        return true;
    const auto& scope = *removing_;
    const auto selection = scope.clearsSelection ? std::nullopt : scope.catalog.selected;
    return view_.catalogRevision > scope.catalog.catalogRevision && view_.selected == selection &&
           (!scope.disconnectFirst || view_.available) &&
           std::ranges::find(view_.groups, scope.groupId, &CatalogGroupView::id) ==
               view_.groups.end() &&
           std::ranges::find(view_.nodes, scope.groupId, &NodeView::groupId) == view_.nodes.end();
}

bool CatalogClient::routingChangeVisible() const {
    const auto& change = *routingChange_;
    const bool setting = change.kind == OperationKind::setDefaultRoutingProfile;
    if (!loaded_ || view_.catalogRevision != change.catalog.value + (setting ? 1 : 0) ||
        view_.runtimeRevision != change.runtime.value + (setting ? 0 : 1))
        return false;
    if (change.fallback) {
        const auto& write = *change.fallback;
        return fallback_ == write.target && routeMode_ == change.priorMode &&
               scenes_ == change.priorScenes && view_.profiles == change.prior &&
               view_.selected == write.selected &&
               (!view_.connection || activeNode_ == write.active) &&
               (!fallback_.group || fallbackGroupExists(fallback_.group->value));
    }
    if (change.targetMode) {
        auto expected = change.priorScenes;
        // 非当前场景仅改变自身映射。显式选择当前实际模式也要退出场景。
        auto effective = change.priorMode;
        if (change.kind == OperationKind::setSceneRouteMode) {
            expected.modes[static_cast<std::size_t>(*change.targetScene)] = *change.targetMode;
        } else {
            expected.selected = change.targetScene;
            effective = *change.targetMode;
        }
        if (expected.selected)
            effective = expected.modes[static_cast<std::size_t>(*expected.selected)];
        return (view_.available || view_.connection) && scenes_ == expected &&
               routeMode_ == effective && view_.profiles == change.prior &&
               (!view_.connection || change.priorMode != RouteMode::direct ||
                effective == RouteMode::direct ||
                (activeNode_ && activeNode_->value == view_.selected));
    }
    auto expected = change.prior;
    for (auto& item : expected) {
        if (setting)
            item.isDefault = item.id == change.id;
        else
            item.active = item.id == change.id;
    }
    return expected == view_.profiles;
}

void CatalogClient::resolve(const RequestResult& result) {
    if (result.status == RequestStatus::pending) {
        if (refreshing_ && refreshing_->batch) {
            auto& batch = *refreshing_->batch;
            batch.cancellable =
                result.validPending() && result.cancellable &&
                result.operationKind == OperationKind::refreshAllNodeSubscriptions &&
                result.batchId == batch.id;
        }
        if (onlineAppend_ && onlineAppend_->source == OnlineSource::Subscription)
            onlineAppend_->cancellable = result.validPending() && result.cancellable &&
                                         result.operationKind == OperationKind::commitImport;
        if (connectionIntent_ && connectionIntent_->enabled)
            canCancelStart_ = !startCancellation_ && result.validPending() && result.cancellable &&
                              result.operationKind == OperationKind::setConnectionEnabled &&
                              result.targetNodeId == connectionIntent_->nodeId;
        timer_.start(3000);
        return publish();
    }
    // 无论成功或失败，补查都可能先于冻结投影返回。此时不能用旧目录结束等待。
    if (result.eventSequence && *result.eventSequence > sequence_)
        return resync_();
    if (activityClear_) {
        const bool cleared = result.operationKind == OperationKind::clearActivityLogs &&
                             result.status == RequestStatus::succeeded &&
                             result.clearedLogCount.has_value() && result.validTerminal();
        auto complete = std::exchange(activityClear_, {});
        // 清理可能晚于离页。不能释放后来打开的统计或另一类日志查询。
        if (cleared && complete->pageCurrent)
            cancelActivity();
        finish({});
        return complete->done(cleared);
    }
    if (removalPending()) {
        const auto kind = view_.clearingNodes ? OperationKind::clearAllNodes
                                              : OperationKind::deleteNodeSubscription;
        const auto target = result.targetSubscriptionId
                                ? std::optional{result.targetSubscriptionId->value}
                                : std::nullopt;
        if (!result.validTerminal() || result.operationKind != kind ||
            target != view_.deletingSubscription)
            return finish(clearUnconfirmed());
        if (result.status != RequestStatus::succeeded)
            return finish(clearFailure(result.error));
        return finish(removalVisible() ? "" : clearUnconfirmed());
    }
    if (routingChange_) {
        const auto& fallback = routingChange_->fallback;
        if (!result.validTerminal() || result.operationKind != routingChange_->kind ||
            result.targetProfileId != routingChange_->id ||
            result.targetRouteMode != routingChange_->targetMode ||
            result.targetSceneId != routingChange_->targetScene ||
            (fallback && (result.targetFallbackEnabled != fallback->target.enabled ||
                          result.targetFallbackGroupId != fallback->target.group)) ||
            (result.error && result.error->code == "RUNTIME.UNCONFIRMED"))
            return finish(routingUnconfirmed(routingChange_->kind));
        if (result.status != RequestStatus::succeeded)
            return finish(routingFailure(routingChange_->kind));
        return finish(routingChangeVisible() ? "" : routingUnconfirmed(routingChange_->kind));
    }
    if (refreshing_ && refreshing_->batch) {
        const auto& batch = *refreshing_->batch;
        if (!result.validTerminal() ||
            result.operationKind != OperationKind::refreshAllNodeSubscriptions ||
            result.batchId != batch.id ||
            (!result.refreshResults.empty() && !batch.sources.empty() &&
             !std::ranges::equal(result.refreshResults, batch.sources, {},
                                 &SubscriptionRefreshResult::subscriptionId)))
            return finishRefresh(GroupRefresh::Unconfirmed);
        if (result.refreshResults.empty() && result.status == RequestStatus::failed)
            return finish(uiText("更新失败，请重试", "Refresh failed. Try again."));
        // 汇总结果与快照分别校验。旧批次查询不得覆盖更晚的同组单更及核查事实。
        return finishRefresh(GroupRefresh::Idle);
    }
    if (refreshing_ && (replacement_ || refreshing_->restoredReplacement)) {
        if (!result.validTerminal() ||
            result.operationKind != OperationKind::replaceNodeSubscriptionSource ||
            result.targetSubscriptionId != refreshing_->source)
            return finishRefresh(GroupRefresh::Unconfirmed);
        // 改址已完成后，同一组还可能再次更新。补查只结清旧请求，保留较新快照的组内事实。
        if (result.eventSequence && *result.eventSequence < sequence_ && refreshing_->latest)
            return finish(std::move(refreshing_->stopError));
        if (result.status != RequestStatus::succeeded)
            return finishRefresh(GroupRefresh::Failed);
        const auto group = std::ranges::find(view_.groups, refreshing_->source.value,
                                             &CatalogGroupView::subscriptionId);
        if (!loaded_ || view_.catalogRevision <= refreshing_->catalogRevision ||
            group == view_.groups.end() || group->updatedAt.empty() ||
            group->refresh != GroupRefresh::Idle ||
            (replacement_ &&
             (group->name != replacement_->name || group->updatedAt == replacement_->updatedAt ||
              std::ranges::count(view_.nodes, group->id, &NodeView::groupId) !=
                  replacement_->count)))
            return finishRefresh(GroupRefresh::Unconfirmed);
        return finishRefresh(GroupRefresh::Idle);
    }
    if (refreshing_) {
        if (!result.validTerminal() ||
            result.operationKind != OperationKind::refreshNodeSubscription ||
            result.targetSubscriptionId != refreshing_->source ||
            result.refreshResults.size() != 1 ||
            result.refreshResults.front().subscriptionId != refreshing_->source)
            return finishRefresh(GroupRefresh::Unconfirmed);
        // 补查原请求期间同组可能已有新终态。较早的回复不能覆盖较新快照的来源事实。
        const auto status =
            result.eventSequence && *result.eventSequence < sequence_ && refreshing_->latest
                ? *refreshing_->latest
                : refreshState(result.refreshResults.front());
        if (status == GroupRefresh::Checking) {
            refreshing_->checking = true;
            return deferVerification();
        }
        if (status == GroupRefresh::Idle &&
            (!loaded_ || view_.catalogRevision <= refreshing_->catalogRevision))
            return finishRefresh(GroupRefresh::Unconfirmed);
        return finishRefresh(status);
    }
    if (onlineAppend_) {
        if (!result.validTerminal() || result.operationKind != OperationKind::commitImport ||
            (result.error && result.error->code == "RUNTIME.UNCONFIRMED"))
            return finish(uiText("保存结果待核查", "Save not yet confirmed."));
        if (result.status == RequestStatus::cancelled &&
            onlineAppend_->source == OnlineSource::Subscription) {
            view_.subscriptionCancelled = true;
            return finish({});
        }
        if (result.status != RequestStatus::succeeded)
            return finish(appendFailure(onlineAppend_->source == OnlineSource::Subscription));
        // 确认结果也必须有新增成员的目录事实，不推测连接或替用户切线。
        if (!loaded_ || view_.catalogRevision <= onlineAppend_->catalog.value ||
            view_.nodes.size() <= onlineAppend_->count ||
            (onlineAppend_->source == OnlineSource::Subscription && !appendedSubscriptionVisible()))
            return finish(uiText("保存结果待核查", "Save not yet confirmed."));
        return finish({});
    }
    if (onlineSelection_) {
        if (awaitingSelectionFact_)
            return deferVerification();
        if (!result.validTerminal() || result.operationKind != OperationKind::selectNode ||
            result.targetNodeId != onlineSelection_)
            return uncertainSelection();
        if (result.error && result.error->code == "RUNTIME.UNCONFIRMED") {
            awaitingSelectionFact_ = true;
            return deferVerification();
        }
        if (result.status != RequestStatus::succeeded)
            return finish(selectionFailure(result.error));
        if (!view_.connection || view_.selected != onlineSelection_->value ||
            !selectionMatchesExit(*onlineSelection_))
            return finish(selectAgain());
        return finish({});
    }
    if (pausedSelection_) {
        const bool resume = view_.pauseAction == PauseAction::Resume;
        const auto kind =
            resume ? OperationKind::resumeConnection : OperationKind::setConnectionEnabled;
        if (!result.validTerminal() || result.operationKind != kind || result.targetNodeId)
            return finish(uiText("连接状态未确认", "Connection status unconfirmed."));
        if (result.status != RequestStatus::succeeded)
            return finish(pauseFailure(result.error, view_.pauseAction));
        // 取消须已归还。恢复须核实新的运行事实和原选择，不能借其他目标的启动认领成功。
        if (view_.pause || view_.selected != pausedSelection_ ||
            (resume ? !view_.connection || !selectionMatchesExit(NodeId{*pausedSelection_})
                    : !view_.available))
            return finish(uiText("连接状态未确认", "Connection status unconfirmed."));
        return finish({});
    }
    if (view_.pausing) {
        if (!result.validTerminal() || result.operationKind != OperationKind::pauseConnection)
            return finish(uiText("连接状态未确认", "Connection status unconfirmed."));
        if (result.status != RequestStatus::succeeded)
            return finish(pauseFailure(result.error));
        if (!view_.pause)
            return finish(uiText("连接状态未确认", "Connection status unconfirmed."));
        return finish({});
    }
    if (connectionIntent_) {
        const bool enabling = connectionIntent_->enabled;
        if (startCancellation_ && result.error && result.error->code == "RUNTIME.UNCONFIRMED")
            return finish(restorationUnconfirmed());
        if (!result.validTerminal() ||
            result.operationKind != OperationKind::setConnectionEnabled ||
            result.targetNodeId != connectionIntent_->nodeId ||
            (result.error && result.error->code == "RUNTIME.UNCONFIRMED"))
            return finish(uiText("连接状态未确认", "Connection status unconfirmed."));
        if (enabling && result.status == RequestStatus::cancelled && view_.available)
            return finish({});
        if (result.status != RequestStatus::succeeded)
            return finish(connectionFailure(enabling));
        // 终态不代替冻结快照。启用须见当代持有及其模式对应的出口事实。
        if (enabling ? !view_.connection : !view_.available)
            return finish(uiText("连接状态未确认", "Connection status unconfirmed."));
        return finish({});
    }
    if (measuring_ && result.status == RequestStatus::cancelled)
        return finish({});
    if (measuring_ && result.status != RequestStatus::succeeded)
        return finish(uiText("测速未完成", "Latency test incomplete."));
    if (result.status == RequestStatus::succeeded) {
        if (exportCount_) {
            if (!result.validTerminal() || result.operationKind != OperationKind::exportNodeList ||
                !result.nodeListExport || result.nodeListExport->count != exportCount_)
                return finish(uiText("导出结果未确认", "Export not confirmed."));
            view_.exportedList =
                ExportedListView{static_cast<int>(exportCount_), result.nodeListExport->bytes};
            return finish({});
        }
        if (submittingList_ && loaded_)
            view_.demoListResult = submittingList_;
        return finish(loaded_ ? "" : uiText("保存结果待核查", "Save not yet confirmed."));
    }
    finish(result.error
               ? feedback(*result.error)
               : uiText("未确认保存结果，请核对目录", "Save unconfirmed. Check the catalog."));
}

void CatalogClient::uncertainSelection() {
    // 查询失败不推翻快照已列出的在途请求，也不能结束未明提交的独立核查。
    if (selectionInSnapshot_ || awaitingSelectionFact_)
        return deferVerification();
    finish(uiText("切换结果未确认", "Node switch unconfirmed."));
}

void CatalogClient::deferVerification() {
    reading_.reset();
    query_.cancel();
    if (onlineSelection_)
        view_.error = uiText("正在核查切换结果", "Checking node switch.");
    timer_.start(3000);
    publish();
}

void CatalogClient::verify(std::optional<RequestId> missingCancellation) {
    reading_ = QueryId{nextClientId()};
    timer_.start(3000);
    query_ = queries_.runQuery(
        GetRequestResult{*reading_, instance_, *pending_},
        onGui<RequestResultReply>([missingCancellation](CatalogClient& self,
                                                        const RequestResultReply& reply) {
            if (self.reading_ != reply.queryId || self.instance_ != reply.sdkInstanceId)
                return;
            self.reading_.reset();
            self.query_.cancel();
            const auto* result = std::get_if<RequestResult>(&reply.result);
            if (reply.protocolVersion.supported() && result && result->requestId == self.pending_) {
                if (!self.connectionIntent_ && !self.view_.pausing && !self.pausedSelection_ &&
                    !self.onlineSelection_ && result->error &&
                    !(self.removalPending() && result->error->stage == "stop") &&
                    result->error->code == "RUNTIME.UNCONFIRMED") {
                    // 单次回复不含核查事实。保持原关联，改读同一实例的完整水位。
                    return self.resync_();
                }
                if (missingCancellation && missingCancellation == self.cancelling_ &&
                    self.measuring_ && result->validPending() && result->cancellable &&
                    result->operationKind == OperationKind::testNodeLatency &&
                    result->batchId == self.measuring_->batchId &&
                    result->targetNodeIds == self.measuring_->nodeIds)
                    self.cancelling_.reset();
                self.resolve(*result);
            } else if (self.removalPending()) {
                self.finish(clearUnconfirmed());
            } else if (self.routingChange_) {
                self.finish(routingUnconfirmed(self.routingChange_->kind));
            } else if (self.refreshing_) {
                self.finishRefresh(GroupRefresh::Unconfirmed);
            } else if (self.onlineSelection_) {
                self.uncertainSelection();
            } else if (self.connectionIntent_ || self.view_.pausing || self.pausedSelection_) {
                self.finish(uiText("连接状态未确认", "Connection status unconfirmed."));
            } else if (self.measuring_ && self.measurementInSnapshot_) {
                self.deferVerification();
            } else if (self.measuring_) {
                self.finish(uiText("测速结果未确认", "Latency test unconfirmed."));
            } else {
                self.finish(
                    uiText("未确认保存结果，请核对目录", "Save unconfirmed. Check the catalog."));
            }
        }));
}

void CatalogClient::timeout() {
    if (importCompletion_) {
        auto complete = std::exchange(importCompletion_, {});
        discard();
        publish();
        complete({});
        return;
    }
    if (reading_ && removalPending())
        return finish(clearUnconfirmed());
    if (reading_ && routingChange_)
        return finish(routingUnconfirmed(routingChange_->kind));
    if (reading_ && refreshing_)
        return finishRefresh(GroupRefresh::Unconfirmed);
    if (reading_ && onlineSelection_)
        return uncertainSelection();
    if (reading_ && (connectionIntent_ || view_.pausing || pausedSelection_))
        return finish(uiText("连接状态未确认", "Connection status unconfirmed."));
    if (reading_ && measuring_ && measurementInSnapshot_)
        return deferVerification();
    if (reading_ && measuring_)
        return finish(uiText("测速结果未确认", "Latency test unconfirmed."));
    if (reading_)
        return finish(
            pending_ ? uiText("未确认保存结果，请核对目录", "Save unconfirmed. Check the catalog.")
                     : uiText("预览超时", "Preview timed out."));
    if (pending_)
        resync_();
}

void CatalogClient::releaseExport() noexcept {
    ++exportGeneration_;
    exportCount_ = 0;
    if (auto revoke = std::exchange(revokeExport_, {})) {
        try {
            revoke();
        } catch (...) {
            // 已领取的授权不能重放，未领取的授权由宿主限期回收。
        }
    }
}

void CatalogClient::exportNodeList(const std::shared_ptr<ExportFileSelection>& files) {
    if (choosingExport_ || !files || !synchronized_ || !writable() || token_ ||
        view_.nodes.empty() || view_.nodes.size() > 500)
        return;
    const auto instance = instance_;
    const auto catalog = view_.catalogRevision;
    const auto runtime = view_.runtimeRevision;
    const auto generation = ++exportGeneration_;
    const auto originalNodes = view_.nodes;
    const auto originalGroups = view_.groups;
    choosingExport_ = true;
    std::optional<WriteToken> target;
    try {
        target = files->choose(instance);
    } catch (...) {
        target = WriteToken{};
    }
    choosingExport_ = false;
    if (!target)
        return;
    // 保存框可以重入。期间发生换实例、失步或版本变化时，原确认不再授权写出。
    if (generation != exportGeneration_ || instance != instance_ || !synchronized_ || !writable() ||
        token_ || catalog != view_.catalogRevision || runtime != view_.runtimeRevision ||
        originalGroups != view_.groups ||
        !std::ranges::equal(originalNodes, view_.nodes, [](const auto& before, const auto& after) {
            return before.id == after.id && before.name == after.name &&
                   before.protocol == after.protocol && before.groupId == after.groupId;
        })) {
        if (target->valid()) {
            try {
                files->revoke(*target);
            } catch (...) {
            }
        }
        return;
    }
    if (!target->valid()) {
        view_.error = uiText("无法写入所选文件", "Cannot write to the selected file.");
        publish();
        return;
    }
    revokeExport_ = [files, token = *target] { files->revoke(token); };
    exportCount_ = view_.nodes.size();
    submit(ExportNodeList{*target, CatalogRevision{catalog}});
}

// 宿主负责保存文件路径。嵌套选择过程中可能切页、撤销或换实例，失去资格即撤回授权。
void CatalogClient::chooseProfileFile(const std::shared_ptr<ImportFileSelection>& files,
                                      ProfileFileCompletion complete) {
    if (!complete || profilePicker_)
        return;
    if (!files || !synchronized_ || !writable() || token_ || view_.profiles.empty()) {
        complete({}, false);
        return;
    }
    const auto id = QueryId{nextClientId()};
    profilePicker_ = id;
    auto current = [this, id, sdk = instance_, catalog = view_.catalogRevision,
                    runtime = view_.runtimeRevision] {
        return profilePicker_ == id && synchronized_ && writable() && !token_ && sdk == instance_ &&
               catalog == view_.catalogRevision && runtime == view_.runtimeRevision;
    };
    bool cancelled = false;
    const bool accepted = files->choose(
        instance_, ImportFileKind::RoutingProfile, id, current,
        [&](PreviewImport request) {
            if (!current() || !request.source)
                return false;
            auto token = std::get<RoutingProfileFile>(*request.source).fileToken;
            profilePicker_.reset();
            revokeProfileFile_ = [files, token] { files->revoke(token); };
            prepareProfile(
                std::move(*request.source),
                [complete](auto result) { complete(std::move(result), false); }, id);
            return true;
        },
        &cancelled);
    if (!accepted && profilePicker_ == id) {
        profilePicker_.reset();
        if (synchronized_)
            complete({}, cancelled);
    }
}

// 同一类查询只允许接收与原请求用途一致的摘要，避免用配置结果替代订阅。
void CatalogClient::prepareProfile(ImportSource input, ProfileCompletion complete, QueryId id) {
    if (!complete)
        return;
    prepareImport(
        std::move(input),
        [complete = std::move(complete)](const ImportPreview* value) {
            if (!value)
                return complete({});
            const auto& summary = *value->routingProfile;
            complete(ProfilePreviewView{summary.name, summary.ruleCount, summary.sizeBytes});
        },
        id);
}

// 共享查询、关闭时未领令牌的回收和目录时序，凭据用途由原请求确定。
void CatalogClient::prepareImport(ImportSource input, ImportCompletion complete, QueryId id) {
    const auto* replacement = std::get_if<SubscriptionReplacement>(&input);
    const bool subscription = replacement || std::holds_alternative<SubscriptionSource>(input);
    const bool remote = subscription || std::holds_alternative<RemoteRoutingProfile>(input);
    const bool online = subscription && canAppendOnline(OnlineSource::Subscription);
    if (!synchronized_ || (remote && view_.offline()) || (!writable() && !online) || token_ ||
        (!subscription && view_.profiles.empty())) {
        complete(nullptr);
        return;
    }
    if (replacement) {
        const auto source = replacement->subscriptionId;
        const auto group =
            std::ranges::find(view_.groups, source.value, &CatalogGroupView::subscriptionId);
        if (!source.valid() || !view_.canRefreshSubscription || group == view_.groups.end() ||
            !group->replaceSource || group->refresh != GroupRefresh::Failed ||
            std::ranges::count(view_.groups, source.value, &CatalogGroupView::subscriptionId) !=
                1) {
            complete(nullptr);
            return;
        }
        replacement_ = Replacement{source,
                                   CatalogRevision{view_.catalogRevision},
                                   RuntimeRevision{view_.runtimeRevision},
                                   view_.connectionGeneration,
                                   group->name,
                                   group->updatedAt};
    } else if (online)
        bindOnlineAppend(OnlineSource::Subscription);
    readingSubscription_ = subscription;
    remoteImport_ = remote;
    view_.error.clear();
    importCompletion_ = std::move(complete);
    if (!id.valid())
        id = QueryId{nextClientId()};
    reading_ = id;
    // 远程读取有独立的 15 秒总预算，留出工作队列及 GUI 投递时间。
    timer_.start(remote ? 18000 : 3000);
    PreviewImport request{id, instance_};
    request.source = std::move(input);
    if (!importInbox_)
        importInbox_ = std::make_shared<ImportInbox>();
    auto deliver = onGui<PreviewReply>([id, subscription, replacing = replacement != nullptr,
                                        instance = instance_](CatalogClient& self,
                                                              const PreviewReply& reply) {
        {
            std::lock_guard lock(self.importInbox_->mutex);
            if (self.importInbox_->closed)
                return;
            if (reply.queryId == id && reply.sdkInstanceId == instance)
                self.importInbox_->waiting.erase(id);
        }
        if (reply.queryId != id || instance != self.instance_ || reply.sdkInstanceId != instance)
            return;
        const auto* value = std::get_if<ImportPreview>(&reply.result);
        const PreviewToken result = value && reply.protocolVersion.supported()
                                        ? ImportInbox::validatedToken(*value, subscription)
                                        : PreviewToken{};
        if (self.reading_ != id || !self.importCompletion_) {
            if (result.valid() && result != self.token_)
                self.release(result);
            return;
        }
        if (auto revoke = std::exchange(self.revokeProfileFile_, {}))
            revoke();
        auto complete = std::exchange(self.importCompletion_, {});
        self.reading_.reset();
        self.timer_.stop();
        self.query_.cancel();
        const bool allowed =
            replacing ? self.replacementCurrent() && value && value->subscription &&
                            value->subscription->name == self.replacement_->name
            : self.onlineAppend_ ? subscription && self.onlineAppendCurrent() &&
                                       self.canAppendOnline(OnlineSource::Subscription)
                                 : self.writable();
        const bool purpose = !subscription || (result.value >> 61) == (replacing ? 7u : 6u);
        if (!result.valid() || !self.synchronized_ || !allowed || !purpose) {
            self.remoteImport_ = false;
            self.replacement_.reset();
            self.onlineAppend_.reset();
            if (result.valid())
                self.release(result);
            self.publish();
            complete({});
            return;
        }
        if (self.replacement_)
            self.replacement_->count = value->subscription->nodeCount;
        if (self.onlineAppend_) {
            const auto& summary = *value->subscription;
            self.onlineAppend_->summary = SubscriptionPreviewView{summary.name, summary.nodeCount};
        }
        self.token_ = result;
        self.publish();
        if (self.token_ == result && self.synchronized_)
            complete(value);
    });
    QueryHandle query;
    try {
        query = queries_.runQuery(
            std::move(request), [id, subscription, instance = instance_, inbox = importInbox_,
                                 deliver = std::move(deliver)](PreviewReply reply) {
                const auto* value = std::get_if<ImportPreview>(&reply.result);
                if (reply.queryId == id && reply.sdkInstanceId == instance &&
                    reply.protocolVersion.supported() && value &&
                    ImportInbox::validatedToken(*value, subscription).valid()) {
                    std::lock_guard lock(inbox->mutex);
                    // M26 捕获未能投递的回调，并在串行工作者上优先回收令牌。
                    if (inbox->closed)
                        throw std::bad_weak_ptr{};
                    inbox->waiting.emplace(
                        id, std::pair{instance, ImportInbox::validatedToken(*value, subscription)});
                }
                deliver(std::move(reply));
            });
    } catch (...) {
        // 选择器交付后由本层独占撤销。同步拒绝不能等到计时器或再次让选择器核销。
        if (reading_ == id && importCompletion_) {
            auto failed = std::exchange(importCompletion_, {});
            discard();
            publish();
            failed({});
        }
        return;
    }
    if (reading_ == id)
        query_ = std::move(query);
    else
        query.cancel();
    publish();
}

void CatalogClient::resolveProfile(bool confirm) {
    profilePicker_.reset();
    const bool ready = token_ && (token_->value >> 62) == 1;
    if (!ready && (!importCompletion_ || readingSubscription_))
        return;
    if (!confirm || !ready || !synchronized_ || !writable()) {
        discard();
        publish();
        return;
    }
    remoteImport_ = false;
    const auto token = *std::exchange(token_, {});
    submit(CommitImport{token, CatalogRevision{view_.catalogRevision},
                        RuntimeRevision{view_.runtimeRevision}, false, true});
}

void CatalogClient::resolveSubscription(bool confirm) {
    if (replacement_)
        return;
    const bool ready = token_ && (token_->value >> 61) == 6;
    if (!ready && (!importCompletion_ || !readingSubscription_))
        return;
    const bool allowed = onlineAppend_ ? onlineAppend_->source == OnlineSource::Subscription &&
                                             canAppendOnline(OnlineSource::Subscription) &&
                                             onlineAppendCurrent()
                                       : writable();
    if (!confirm || !ready || !synchronized_ || !allowed) {
        discard();
        publish();
        return;
    }
    remoteImport_ = false;
    if (onlineAppend_) {
        submit(CommitImport{*token_, onlineAppend_->catalog, onlineAppend_->runtime, false, false,
                            true});
        return;
    }
    const auto token = *std::exchange(token_, {});
    submit(CommitImport{token, CatalogRevision{view_.catalogRevision},
                        RuntimeRevision{view_.runtimeRevision}, false, false, true});
}

bool CatalogClient::replacementCurrent() const {
    if (!replacement_ || closing_ || !synchronized_ || !loaded_ || !subscriptionRefreshAvailable_ ||
        view_.catalogRevision != replacement_->catalog.value ||
        view_.runtimeRevision != replacement_->runtime.value ||
        view_.connectionGeneration != replacement_->generation ||
        !(view_.available || (view_.connection && onlineSubscriptionAvailable_)))
        return false;
    const auto group = std::ranges::find(view_.groups, replacement_->source.value,
                                         &CatalogGroupView::subscriptionId);
    return group != view_.groups.end() && group->replaceSource &&
           group->refresh == GroupRefresh::Failed && group->name == replacement_->name &&
           group->updatedAt == replacement_->updatedAt;
}

void CatalogClient::resolveSubscriptionReplacement(bool confirm) {
    if (!replacement_ || pending_)
        return;
    if (!confirm || !token_ || (token_->value >> 61) != 7 || !replacementCurrent() ||
        !replacement_->count || reading_ || !tracked_.empty()) {
        discard();
        publish();
        return;
    }
    remoteImport_ = false;
    submit(ReplaceNodeSubscriptionSource{replacement_->source, *token_, replacement_->catalog,
                                         replacement_->runtime});
}

void CatalogClient::cancelDemoList() {
    listId_.reset();
    listQuery_.cancel();
    if (auto revoke = std::exchange(revokeFile_, {}))
        revoke();
    if (auto preview = std::exchange(preparedList_, {})) {
        try {
            release(preview->token);
        } catch (...) {
            // 关闭时 SDK 限期回收候选，不得因清理失败重试提交。
        }
    }
}

void CatalogClient::resolveDemoList(bool confirm) {
    if (!confirm || !preparedList_ || !synchronized_ || !writable() || token_) {
        cancelDemoList();
        return;
    }
    const auto prepared = *std::exchange(preparedList_, {});
    submittingList_ = prepared.counts;
    submit(CommitImport{prepared.token, prepared.catalog, prepared.runtime, true});
}

// 文件选择会运行嵌套事件循环。旧窗口或已撤销的页面既不能发起查询也不能接收预览。
void CatalogClient::prepareDemoList(std::shared_ptr<ImportFileSelection> files,
                                    DemoListPolicy policy, DemoCompletion finish) {
    cancelDemoList();
    if (!finish)
        return;
    NodeListConflictPolicy conflict{};
    switch (policy) {
    case DemoListPolicy::Skip:
        conflict = NodeListConflictPolicy::skip;
        break;
    case DemoListPolicy::Overwrite:
        conflict = NodeListConflictPolicy::overwriteProtocol;
        break;
    case DemoListPolicy::Rename:
        conflict = NodeListConflictPolicy::autoRename;
        break;
    default:
        finish(DemoListCounts{-1});
        return;
    }
    if (!synchronized_ || !writable() || token_) {
        finish(DemoListCounts{-1});
        return;
    }
    const auto id = QueryId{nextClientId()};
    listId_ = id;
    const auto current = [this, id, instance = instance_] {
        return synchronized_ && writable() && listId_ == id && instance_ == instance;
    };
    bool cancelled = false;
    auto deliver = [&](PreviewImport request) {
        auto query = queries_.runQuery(
            std::move(request),
            onGui<PreviewReply>([id, finish, catalog = CatalogRevision{view_.catalogRevision},
                                 runtime = RuntimeRevision{view_.runtimeRevision}](
                                    CatalogClient& self, const PreviewReply& reply) {
                const auto* result = std::get_if<ImportPreview>(&reply.result);
                const bool valid = reply.queryId == id && reply.sdkInstanceId == self.instance_ &&
                                   reply.protocolVersion.supported() && result &&
                                   result->validDemoNodeList();
                if (self.listId_ != id) {
                    // 查询完成后在 GUI 队列中遇到切页，SDK 已交付，M12 负责释放。
                    if (valid && (!self.preparedList_ ||
                                  self.preparedList_->token != result->demoList->token))
                        self.release(result->demoList->token);
                    return;
                }
                self.cancelDemoList();
                if (!valid || !self.writable() || self.token_ ||
                    self.view_.catalogRevision != catalog.value ||
                    self.view_.runtimeRevision != runtime.value) {
                    if (valid)
                        self.release(result->demoList->token);
                    finish(DemoListCounts{-1});
                    return;
                }
                const auto& plan = *result->demoList;
                const DemoListCounts counts{
                    static_cast<int>(plan.added), static_cast<int>(plan.overwritten),
                    static_cast<int>(plan.skipped), static_cast<int>(plan.renamed)};
                self.preparedList_ = PreparedList{plan.token, catalog, runtime, counts};
                finish(counts);
            }));
        if (!current() || query.queryId() != id)
            return false;
        listQuery_ = std::move(query);
        return true;
    };
    bool delivered = false;
    if (files) {
        delivered = files->choose(
            instance_, ImportFileKind::NodeList, id, current,
            [&](PreviewImport request) {
                auto* source =
                    request.source ? std::get_if<NodeListFile>(&*request.source) : nullptr;
                if (!source)
                    return false;
                source->conflictPolicy = conflict;
                const auto grant = source->fileToken;
                if (!deliver(std::move(request)))
                    return false;
                revokeFile_ = [files, grant] { files->revoke(grant); };
                return true;
            },
            &cancelled);
    } else {
        // 模拟接收是单独的受限来源，不能借用文件授权或在取消选择后退回样例。
        PreviewImport sample{id, instance_};
        sample.source = DemoListSample{conflict};
        try {
            delivered = deliver(std::move(sample));
        } catch (...) {
            delivered = false;
        }
    }
    if (!delivered && listId_ == id) {
        cancelDemoList();
        finish(cancelled ? std::nullopt : std::optional{DemoListCounts{-1}});
    }
}

CatalogActions CatalogClient::actions(std::shared_ptr<ImportFileSelection> files,
                                      std::shared_ptr<ExportFileSelection> exports) {
    const auto weak = weak_from_this();
    auto action = [weak](auto make) {
        return [weak, make](auto... args) {
            if (auto self = weak.lock(); self && self->writable() && !self->token_) {
                self->submit(make(CatalogRevision{self->view_.catalogRevision},
                                  RuntimeRevision{self->view_.runtimeRevision}, args...));
            }
        };
    };
    CatalogActions actions{
        [weak](ManualNodeInput input) {
            if (auto self = weak.lock())
                self->preview(std::move(input));
        },
        [weak] {
            auto self = weak.lock();
            if (!self || !self->token_ || self->token_->value >> 62)
                return;
            if (self->onlineAppend_) {
                self->submit(CommitImport{*self->token_, self->onlineAppend_->catalog,
                                          self->onlineAppend_->runtime});
            } else if (self->writable()) {
                const auto token = *self->token_;
                self->token_.reset();
                self->view_.previewName.reset();
                self->submit(CommitImport{token, CatalogRevision{self->view_.catalogRevision},
                                          RuntimeRevision{self->view_.runtimeRevision}});
            }
        },
        [weak] {
            if (auto self = weak.lock(); self && !self->pending_) {
                self->discard();
                self->view_.error.clear();
                self->publish();
            }
        },
        [weak](std::uint64_t id) {
            if (auto self = weak.lock())
                self->submit(SelectNode{NodeId{id}, CatalogRevision{self->view_.catalogRevision},
                                        RuntimeRevision{self->view_.runtimeRevision}});
        },
        action([](auto catalog, auto runtime, std::uint64_t id, bool favorite) {
            return SetNodeFavorite{NodeId{id}, favorite, catalog, runtime};
        }),
        [weak](ClearNodesScope scope) {
            if (auto self = weak.lock();
                self && self->instance_.value == scope.instance && self->view_.clearScope == scope)
                self->submit(clearCommand(scope));
        }};
    actions.requestActivity = [weak](ActivityCategory category, ActivityNavigation step,
                                     ShowActivityPage display) {
        if (auto self = weak.lock())
            self->requestActivity(category, step, std::move(display));
    };
    actions.cancelActivity = [weak] {
        if (auto self = weak.lock())
            self->cancelActivity();
    };
    actions.requestStatistics = [weak](TrafficPeriod period, ShowTrafficStats display) {
        if (auto self = weak.lock())
            self->requestStatistics(period, std::move(display));
    };
    actions.clearActivity = [weak](ActivityCategory category, std::uint64_t scope,
                                   std::function<void(bool)> done) {
        if (auto self = weak.lock())
            self->clearActivity(category, scope, std::move(done));
        else if (done)
            done(false);
    };
    actions.deleteSubscription = [weak](SubscriptionRemovalScope scope) {
        if (auto self = weak.lock(); self && self->instance_.value == scope.catalog.instance &&
                                     self->view_.clearScope == scope.catalog) {
            const auto& grants = self->view_.subscriptionRemovals;
            const auto grant = grants.find(scope.groupId);
            if (grant != grants.end() && grant->second == scope)
                self->submit(deleteCommand(scope));
        }
    };
    actions.refreshSubscription = [weak](std::uint64_t id) {
        if (auto self = weak.lock())
            self->submit(RefreshNodeSubscription{SubscriptionId{id},
                                                 CatalogRevision{self->view_.catalogRevision},
                                                 RuntimeRevision{self->view_.runtimeRevision}});
    };
    actions.refreshAll = [weak] {
        if (auto self = weak.lock())
            self->submit(RefreshAllNodeSubscriptions{BatchId{nextClientId()},
                                                     CatalogRevision{self->view_.catalogRevision},
                                                     RuntimeRevision{self->view_.runtimeRevision}});
    };
    actions.cancelRefreshAll = [weak] {
        if (auto self = weak.lock())
            self->cancelRefreshAll();
    };
    actions.renameSubscription = [weak](std::uint64_t id, std::string name, std::uint64_t catalog,
                                        std::uint64_t runtime) {
        const auto self = weak.lock();
        if (!self || !self->synchronized_ || !self->writable() || self->token_)
            return;
        const auto& groups = self->view_.groups;
        if (catalog != self->view_.catalogRevision || runtime != self->view_.runtimeRevision ||
            !id || std::ranges::none_of(groups, [id](const auto& group) {
                return group.subscriptionId == id;
            })) {
            self->view_.error = uiText("目录已更改，请重新打开订阅",
                                       "The catalog changed. Reopen the subscription.");
            self->publish();
            return;
        }
        self->submit(RenameNodeSubscription{SubscriptionId{id}, std::move(name),
                                            CatalogRevision{catalog}, RuntimeRevision{runtime}});
    };
    actions.testAll = [weak] {
        if (auto self = weak.lock(); self && self->view_.canTestAll && !self->view_.nodes.empty()) {
            std::vector<NodeId> ids;
            ids.reserve(self->view_.nodes.size());
            for (const auto& node : self->view_.nodes)
                ids.push_back(NodeId{node.id});
            self->submit(TestNodeLatency{std::move(ids), BatchId{nextClientId()},
                                         CatalogRevision{self->view_.catalogRevision}});
        }
    };
    actions.cancelMeasurement = [weak] {
        if (auto self = weak.lock())
            self->cancelMeasurement();
    };
    actions.testLatency = [weak](std::uint64_t id) {
        if (auto self = weak.lock(); self && self->view_.canTestSingle)
            self->submit(TestNodeLatency{{NodeId{id}},
                                         BatchId{nextClientId()},
                                         CatalogRevision{self->view_.catalogRevision}});
    };
    actions.requestDetails = [weak](std::uint64_t id, ShowNodeDetails display) {
        if (auto self = weak.lock())
            self->requestDetails(id, std::move(display));
    };
    actions.pauseConnection = [weak](std::uint64_t generation) {
        if (auto self = weak.lock())
            self->submit(PauseConnection{RuntimeGeneration{generation}, 300});
    };
    actions.resolvePause = [weak](ConnectionPauseView plan, PauseAction action) {
        const auto self = weak.lock();
        if (!self || !self->synchronized_ || !self->view_.canToggleConnection ||
            self->instance_.value != plan.instance || self->view_.pause != plan || !plan.pauseId ||
            !self->view_.selected)
            return;
        if (action == PauseAction::Resume)
            self->submit(ResumeConnection{plan.pauseId});
        else if (action == PauseAction::Cancel)
            self->submit(SetConnectionEnabled{false});
    };
    actions.toggleConnection = [weak] {
        const auto self = weak.lock();
        if (!self || self->closing_ || !self->synchronized_ || self->view_.disconnecting ||
            self->view_.pause || !self->view_.canToggleConnection || !self->view_.selected)
            return;
        const auto& view = self->view_;
        if (self->refreshing_ && view.connection) {
            // 让停止走独立的请求、截止时间和结果查询，原刷新继续等待原始终态及核查。
            self->view_.disconnecting = true;
            self->refreshing_->stopError.clear();
            self->view_.error.clear();
            if (!self->disconnect_())
                self->view_.disconnecting = false;
            self->publish();
            return;
        }
        if (view.connection || view.waitingNetwork)
            self->submit(SetConnectionEnabled{false});
        else
            self->submit(SetConnectionEnabled{true, NodeId{*view.selected},
                                              CatalogRevision{view.catalogRevision},
                                              RuntimeRevision{view.runtimeRevision}});
    };
    actions.cancelConnectionStart = [weak] {
        if (auto self = weak.lock())
            self->cancelConnectionStart();
    };
    actions.cancelSubscriptionCommit = [weak] {
        if (auto self = weak.lock())
            self->cancelSubscriptionCommit();
    };
    actions.requestConnectionDetails =
        [weak](std::function<void(ActiveConnectionDetailsView)> display) {
            if (auto self = weak.lock())
                self->requestConnectionDetails(std::move(display));
        };
    actions.observeRates = [weak](ShowConnectionRates display) -> std::function<void()> {
        if (auto self = weak.lock())
            return self->observeRates(std::move(display));
        return {};
    };
    actions.cancelDetails = [weak] {
        if (auto self = weak.lock())
            self->cancelDetails();
    };
    actions.requestProfileDetails = [weak](std::uint64_t id, ShowProfileRules display) {
        if (auto self = weak.lock())
            self->requestProfileDetails(id, std::move(display));
    };
    actions.predictDomainRoute = [weak](std::uint64_t id, std::string destination,
                                        ShowRoutePrediction display) {
        if (auto self = weak.lock())
            self->predictDomainRoute(id, std::move(destination), std::move(display));
    };
    actions.activateProfile = [weak](std::uint64_t id, std::uint64_t catalog,
                                     std::uint64_t runtime) {
        if (auto self = weak.lock())
            self->submit(
                ActivateRoutingProfile{id, CatalogRevision{catalog}, RuntimeRevision{runtime}});
    };
    actions.setDefaultProfile = [weak](std::uint64_t id, std::uint64_t catalog,
                                       std::uint64_t runtime) {
        if (auto self = weak.lock())
            self->submit(
                SetDefaultRoutingProfile{id, CatalogRevision{catalog}, RuntimeRevision{runtime}});
    };
    actions.restoreDefaultProfile = [weak](std::uint64_t id, std::uint64_t catalog,
                                           std::uint64_t runtime) {
        if (auto self = weak.lock())
            self->submit(ActivateRoutingProfile{id, CatalogRevision{catalog},
                                                RuntimeRevision{runtime}, true});
    };
    actions.setFallbackPolicy = [weak](bool enabled, std::optional<std::uint64_t> group,
                                       std::uint64_t catalog, std::uint64_t runtime) {
        if (auto self = weak.lock())
            self->submit(SetFallbackPolicy{enabled,
                                           group ? std::optional{GroupId{*group}} : std::nullopt,
                                           CatalogRevision{catalog}, RuntimeRevision{runtime}});
    };
    actions.selectScene = [weak](SceneViewId scene, std::uint64_t catalog, std::uint64_t runtime) {
        const auto option = std::ranges::find(sceneOptions, scene, &SceneOption::choice);
        if (auto self = weak.lock(); self && option != std::end(sceneOptions))
            self->submit(SetRouteMode{RouteMode::scene, CatalogRevision{catalog},
                                      RuntimeRevision{runtime}, option->id});
    };
    actions.setSceneMode = [weak](SceneViewId scene, RouteViewMode mode, std::uint64_t catalog,
                                  std::uint64_t runtime) {
        const auto option = std::ranges::find(sceneOptions, scene, &SceneOption::choice);
        const auto policy = std::ranges::find(routeOptions, mode, &RouteOption::choice);
        if (auto self = weak.lock();
            self && option != std::end(sceneOptions) && policy != std::end(routeOptions))
            self->submit(SetSceneRouteMode{option->id, policy->mode, CatalogRevision{catalog},
                                           RuntimeRevision{runtime}});
    };
    actions.setRouteMode = [weak](RouteViewMode mode, std::uint64_t catalog,
                                  std::uint64_t runtime) {
        const auto option = std::ranges::find(routeOptions, mode, &RouteOption::choice);
        if (option == std::end(routeOptions))
            return;
        if (auto self = weak.lock())
            self->submit(
                SetRouteMode{option->mode, CatalogRevision{catalog}, RuntimeRevision{runtime}});
    };
    actions.changeLanguage = [weak](LanguageChoice choice) {
        if (auto self = weak.lock();
            self && self->view_.preferences && self->view_.preferences->language != choice) {
            DesktopLanguage language{};
            switch (choice) {
            case LanguageChoice::Default:
                language = DesktopLanguage::Default;
                break;
            case LanguageChoice::SimplifiedChinese:
                language = DesktopLanguage::SimplifiedChinese;
                break;
            case LanguageChoice::English:
                language = DesktopLanguage::English;
                break;
            default:
                return;
            }
            self->submitPreference(language, &PreferenceView::language, choice);
        }
    };
    actions.changeUpdateFrequency = [weak](UpdateTarget target, UpdateFrequency choice) {
        auto self = weak.lock();
        if (!self || !self->view_.preferences || !self->view_.canChangePreferences)
            return;
        UpdateFrequency PreferenceView::* field{};
        SetUpdateFrequency change{};
        switch (target) {
        case UpdateTarget::Profiles:
            field = &PreferenceView::profileUpdate;
            change.target = contract::UpdateTarget::Profiles;
            break;
        case UpdateTarget::Subscriptions:
            field = &PreferenceView::subscriptionUpdate;
            change.target = contract::UpdateTarget::Subscriptions;
            break;
        case UpdateTarget::RegionDatabase:
            field = &PreferenceView::regionDatabaseUpdate;
            change.target = contract::UpdateTarget::RegionDatabase;
            break;
        default:
            return;
        }
        switch (choice) {
        case UpdateFrequency::Manual:
            change.frequency = DesktopUpdateFrequency::Manual;
            break;
        case UpdateFrequency::Hours6:
            change.frequency = DesktopUpdateFrequency::Hours6;
            break;
        case UpdateFrequency::Daily:
            change.frequency = DesktopUpdateFrequency::Daily;
            break;
        case UpdateFrequency::Weekly:
            change.frequency = DesktopUpdateFrequency::Weekly;
            break;
        default:
            return;
        }
        self->submitPreference(change, field, choice);
    };
    actions.changePreferenceSwitch = [weak](PreferenceSwitch field, bool enabled) {
        auto self = weak.lock();
        if (!self || !self->view_.canChangePreferences || !self->view_.preferences)
            return;
        bool PreferenceView::* member{};
        contract::PreferenceSwitch key{};
        switch (field) {
        case PreferenceSwitch::VpnReminder:
            member = &PreferenceView::vpnReminder;
            key = contract::PreferenceSwitch::VpnReminder;
            break;
        case PreferenceSwitch::GentlePolicy:
            member = &PreferenceView::gentlePolicy;
            key = contract::PreferenceSwitch::GentlePolicy;
            break;
        case PreferenceSwitch::ExcludeRoute:
            member = &PreferenceView::excludeRoute;
            key = contract::PreferenceSwitch::ExcludeRoute;
            break;
        case PreferenceSwitch::LightMode:
            member = &PreferenceView::lightMode;
            key = contract::PreferenceSwitch::LightMode;
            break;
        default:
            return;
        }
        self->submitPreference(SetPreferenceSwitch{key, enabled}, member, enabled);
    };
    actions.changeLogRetention = [weak](RetentionChoice choice) {
        auto self = weak.lock();
        if (!self || !self->view_.canChangePreferences || !self->view_.preferences)
            return;
        for (const auto& [value, key] : retentionChoices) {
            if (choice == value) {
                self->submitPreference(key, &PreferenceView::logRetention, choice);
                return;
            }
        }
    };
    actions.changeProbeMethod = [weak](ProbeChoice choice) {
        if (auto self = weak.lock()) {
            for (const auto& [value, key] : probeChoices) {
                if (choice == value) {
                    self->submitPreference(key, &PreferenceView::probeMethod, choice);
                    return;
                }
            }
        }
    };
    if (files) {
        actions.prepareProfileFile = [weak, files](ProfileFileCompletion complete) {
            if (auto self = weak.lock())
                self->chooseProfileFile(files, std::move(complete));
        };
        actions.prepareDemoList = [weak, files](DemoListPolicy policy, DemoCompletion finish) {
            if (auto self = weak.lock())
                self->prepareDemoList(files, policy, std::move(finish));
        };
        actions.receiveDemoList = [weak](DemoListPolicy policy, DemoCompletion finish) {
            if (auto self = weak.lock())
                self->prepareDemoList({}, policy, std::move(finish));
        };
        actions.resolveDemoList = [weak](bool confirm) {
            if (auto self = weak.lock())
                self->resolveDemoList(confirm);
        };
        actions.cancelDemoList = [weak] {
            if (auto self = weak.lock())
                self->cancelDemoList();
        };
    }
    if (exports && exports->choose && exports->revoke)
        actions.exportNodeList = [weak, exports = std::move(exports)] {
            if (auto self = weak.lock())
                self->exportNodeList(exports);
        };
    actions.prepareProfile = [weak](std::string name, std::string rules,
                                    ProfileCompletion complete) {
        if (auto self = weak.lock())
            self->prepareProfile(NewRoutingProfile{std::move(name), std::move(rules)},
                                 std::move(complete));
    };
    actions.prepareProfileUrl = [weak](std::string name, std::string url,
                                       ProfileCompletion complete) {
        if (auto self = weak.lock())
            self->prepareProfile(RemoteRoutingProfile{std::move(name), std::move(url)},
                                 std::move(complete));
    };
    actions.prepareSubscription =
        [weak](SubscriptionDraft draft,
               std::function<void(std::optional<SubscriptionPreviewView>)> complete) {
            if (auto self = weak.lock(); self && complete) {
                self->prepareImport(
                    SubscriptionSource{std::move(draft.name), std::move(draft.url),
                                       std::move(draft.userAgent), std::move(draft.filter),
                                       draft.limit},
                    [complete = std::move(complete)](const ImportPreview* value) {
                        if (!value)
                            return complete({});
                        const auto& summary = *value->subscription;
                        complete(SubscriptionPreviewView{summary.name, summary.nodeCount});
                    });
            }
        };
    actions.resolveSubscription = [weak](bool confirm) {
        if (auto self = weak.lock())
            self->resolveSubscription(confirm);
    };
    actions.prepareSubscriptionReplacement =
        [weak](std::uint64_t id, std::string url,
               std::function<void(std::optional<SubscriptionPreviewView>)> complete) {
            if (auto self = weak.lock(); self && complete)
                self->prepareImport(
                    SubscriptionReplacement{SubscriptionId{id}, std::move(url)},
                    [complete = std::move(complete)](const ImportPreview* value) {
                        if (!value)
                            return complete({});
                        const auto& summary = *value->subscription;
                        complete(SubscriptionPreviewView{summary.name, summary.nodeCount});
                    });
        };
    actions.resolveSubscriptionReplacement = [weak](bool confirm) {
        if (auto self = weak.lock())
            self->resolveSubscriptionReplacement(confirm);
    };
    actions.resolveProfile = [weak](bool confirm) {
        if (auto self = weak.lock())
            self->resolveProfile(confirm);
    };
    return actions;
}
} // namespace nuclearboat::ui::presentation
