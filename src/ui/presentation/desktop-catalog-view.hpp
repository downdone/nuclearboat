// M11 ↔ M12 · GUI 线程传递的目录值与用户意图。见 I1、B04，不包含令牌和 SDK 类型。
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace nuclearboat::ui::presentation {
struct NodeView {
    std::uint64_t id{};
    std::string name;
    std::string protocol;
    bool favorite{};
    std::uint64_t groupId{};
    std::string latency{};
    std::string regionCode{};
    std::optional<std::uint32_t> latencyMs{};
    bool operator==(const NodeView&) const = default;
};
enum class GroupRefresh {
    Idle,
    Pending,
    Updating,
    Retrying,
    Checking,
    Failed,
    Cancelled,
    Skipped,
    Unconfirmed
};
enum class RefreshBatchState { Idle, Waiting, Cancellable, Cancelling };
// 打开弹窗时按值捕获，不允许在确认时补取新实例、出口或版本。
struct ClearNodesScope {
    std::uint64_t instance{}, catalogRevision{}, runtimeRevision{};
    std::optional<std::uint64_t> generation{}, selected{}, active{};
    int count{};
    bool operator==(const ClearNodesScope&) const = default;
};
// 单组授权另绑来源、分组与实际成员，不从筛选列表推断删除数量或影响。
struct SubscriptionRemovalScope {
    ClearNodesScope catalog;
    std::uint64_t subscriptionId{}, groupId{};
    int count{};
    bool disconnectFirst{}, clearsSelection{};
    bool operator==(const SubscriptionRemovalScope&) const = default;
};
struct CatalogGroupView {
    std::uint64_t id;
    std::string name;
    std::optional<std::uint64_t> subscriptionId{};
    std::string updatedAt{};
    GroupRefresh refresh{GroupRefresh::Idle};
    bool replaceSource{};
    bool operator==(const CatalogGroupView&) const = default;
};
struct NodeEditTarget {
    std::uint64_t id;
    std::uint64_t revision;
    bool favorite;
};
struct VlessViewOptions {
    bool tls{true};
    bool vision{};
    bool multiplex{};
    bool tcpFastOpen{};
    bool xudp{};
    bool operator==(const VlessViewOptions&) const = default;
};

enum class PasswordViewProtocol { Http, Socks5, ShadowsocksAes128Gcm, TrojanTls };
struct ManualNodeInput {
    std::string host;
    int port{};
    std::string remark;
    std::string username{};
    std::string password{};
    std::optional<NodeEditTarget> edit{};
    std::optional<VlessViewOptions> vless{};
    PasswordViewProtocol passwordProtocol{PasswordViewProtocol::Http};
    std::string certificateName{};
    bool passwordTcpFastOpen{}; // VLESS 继续使用自身选项，两个来源互斥。
};
struct TrafficRatesView {
    std::uint64_t uploadBytesPerSecond{}, downloadBytesPerSecond{};
};
using ShowConnectionRates = std::function<void(std::optional<TrafficRatesView>)>;
struct ActiveConnectionDetailsView {
    std::optional<std::string> active; // 直连仍持有入口，没有代理出口。
    std::string route;
    std::string duration;
    std::optional<std::uint64_t> previousNodeId{};
    std::optional<std::uint64_t> activeNodeId{}; // 同名出口也按 ID 区分，直连留空。
    std::uint16_t localHttpPort{};
    bool operator==(const ActiveConnectionDetailsView&) const = default;
};
struct ConnectionPauseView {
    std::uint64_t pauseId{};
    std::string resumeTime; // 快照中的恢复时刻，按本地时间显示。
    std::uint64_t instance{};
    bool operator==(const ConnectionPauseView&) const = default;
};
enum class PauseAction { Idle, Resume, Cancel };
enum class NetworkViewStatus { Unknown, Online, Offline };
enum class ActivityCategory { Proxy, Dns };
enum class ActivityNavigation { First, Previous, Next };
struct ActivityRowView {
    std::string localTime;
    std::string result;
    std::uint32_t durationMs{};
};
struct ActivityPageView {
    bool available{};
    std::vector<ActivityRowView> rows;
    bool hasNext{}, hasPrevious{};
    // 当前页的本地授权标识，清理凭据和日志上界始终留在 SDK 边界。
    std::uint64_t clearScope{};
};
using ShowActivityPage = std::function<void(std::optional<ActivityPageView>)>;
enum class TrafficPeriod { Today, Week };
struct TrafficBucketView {
    std::uint64_t uploadBytes{}, downloadBytes{};
    bool measured{}, gap{};
};
struct TrafficStatsView {
    TrafficPeriod period{};
    bool available{};
    std::string firstDate;
    int utcOffsetHours{};
    std::uint64_t uploadBytes{}, downloadBytes{};
    std::vector<TrafficBucketView> buckets;
};
using ShowTrafficStats = std::function<void(std::optional<TrafficStatsView>)>;
enum class RouteViewMode { Profile, Proxy, Direct };
enum class SceneViewId { Home, Office, PublicNetwork };
struct SceneView {
    SceneViewId id;
    std::string name;
    RouteViewMode mode;
    bool selected{};
    bool operator==(const SceneView&) const = default;
};
enum class PredictedAction { Proxy, Direct, Reject, Unknown };
struct RoutePredictionView {
    std::uint64_t profileId;
    std::uint64_t catalogRevision;
    std::uint64_t runtimeRevision;
    RouteViewMode mode;
    std::uint32_t ruleLine;
    PredictedAction matched;
    PredictedAction effective;
    std::string host;
};
using ShowRoutePrediction = std::function<void(std::optional<RoutePredictionView>)>;
// 仅含快照已经授予显示的模式。未确认实际生效时不推断它与所选一致。
struct RouteChoiceView {
    std::string name;
    bool selected{};
    bool effective{};
    std::optional<RouteViewMode> mode{};
    bool operator==(const RouteChoiceView&) const = default;
};
struct RoutingView {
    std::vector<RouteChoiceView> choices;
    std::optional<bool> fallback{};
    bool groupsAvailable{};
    bool showLayout{}; // 仅供查看，未收到的值保持未知。
    bool canChangeMode{};
    bool changingMode{};
    std::vector<SceneView> scenes{};
    std::optional<std::uint64_t> fallbackGroupId{};
    bool canChangeFallback{}, changingFallback{};
    bool operator==(const RoutingView&) const = default;
};
enum class LanguageChoice { Default, SimplifiedChinese, English };
enum class ProbeChoice { Tcp, Http, Icmp };
enum class RetentionChoice { Off, Hours24, Days7, Days30 };
enum class PreferenceSwitch { VpnReminder, GentlePolicy, ExcludeRoute, LightMode };
enum class UpdateTarget { Profiles, Subscriptions, RegionDatabase };
enum class UpdateFrequency { Manual, Hours6, Daily, Weekly };
struct PreferenceView {
    std::uint64_t revision{};
    LanguageChoice language{};
    UpdateFrequency profileUpdate{}, subscriptionUpdate{}, regionDatabaseUpdate{};
    bool vpnReminder{false}, gentlePolicy{true}, excludeRoute{false};
    RetentionChoice logRetention{RetentionChoice::Off};
    ProbeChoice probeMethod{ProbeChoice::Tcp};
    bool lightMode{};
    bool operator==(const PreferenceView&) const = default;
};
enum class DemoListPolicy { Skip, Overwrite, Rename };
struct DemoListCounts {
    int added{}, overwritten{}, skipped{}, renamed{};
    bool operator==(const DemoListCounts&) const = default;
};
struct ExportedListView {
    int count{};
    std::uint64_t bytes{};
    bool operator==(const ExportedListView&) const = default;
};
// 配置正文只存在于本次输入和 SDK 候选中，列表与确认回调均不带规则。
struct RoutingProfileView {
    std::uint64_t id;
    std::string name;
    std::uint64_t updatedAtUtc;
    std::uint64_t sizeBytes;
    bool isDefault;
    bool active;
    bool operator==(const RoutingProfileView&) const = default;
};
// 仅由编辑器构造并移动至本次预览，不能缓存到 CatalogView 或写入诊断。
struct SubscriptionDraft {
    std::string name;
    std::string url;
    std::string userAgent;
    std::string filter;
    std::uint32_t limit = 500;
};
struct SubscriptionPreviewView {
    std::string name;
    std::uint32_t nodeCount;
    bool operator==(const SubscriptionPreviewView&) const = default;
};
struct ProfilePreviewView {
    std::string name;
    std::uint32_t ruleCount;
    std::uint64_t sizeBytes;
    bool operator==(const ProfilePreviewView&) const = default;
};
enum class ConnectionStart { Idle, Submitting, Cancellable, Cancelling };
struct InterruptedConnectionView {
    std::uint64_t instance{}, nodeId{};
    bool operator==(const InterruptedConnectionView&) const = default;
};
struct CatalogView {
    bool available{};
    bool busy{};
    std::vector<NodeView> nodes;
    std::optional<std::uint64_t> selected;
    std::optional<std::string> previewName;
    std::string error;
    std::uint64_t catalogRevision{};
    std::uint64_t runtimeRevision{};
    std::vector<CatalogGroupView> groups{};
    // 只表示已经提供可查看的路由页，不授予写策略的权限。
    bool routingAvailable{};
    std::optional<ActiveConnectionDetailsView> connection{};
    // 意图授权与连接事实独立。未接入的客户端默认不开放任一动作。
    bool canToggleConnection{};
    bool canTestAll{};
    bool canTestSingle{};
    bool canMeasureOnline{};
    bool measurementPending{};
    bool canCancelMeasurement{};
    RoutingView routing{};
    std::optional<PreferenceView> preferences{};
    bool canChangePreferences{};
    bool preferenceSaveUnconfirmed{};
    std::optional<DemoListCounts> demoListResult{};
    std::optional<ExportedListView> exportedList{};
    std::vector<RoutingProfileView> profiles{};
    std::uint64_t connectionGeneration{};
    ConnectionStart connectionStart{ConnectionStart::Idle};
    bool canSelectOnline{};
    bool canAppendHttpOnline{};
    bool canAppendSubscriptionOnline{};
    bool canCancelSubscription{};
    bool cancellingSubscription{};
    bool subscriptionCancelled{};
    bool canRefreshSubscription{};
    bool disconnecting{};
    RefreshBatchState refreshBatch{RefreshBatchState::Idle};
    bool canActivateProfile{};
    bool activatingProfile{};
    bool settingDefaultProfile{};
    std::optional<ClearNodesScope> clearScope{};
    bool clearingNodes{};
    std::optional<std::uint64_t> deletingSubscription{};
    // 独立动作授权随忙闲变化，不能改写无关组的刷新结果或分组相等性。
    std::map<std::uint64_t, SubscriptionRemovalScope> subscriptionRemovals{};
    std::optional<InterruptedConnectionView> interruption{};
    std::optional<ConnectionPauseView> pause{};
    bool canPauseConnection{}, pausing{};
    PauseAction pauseAction{PauseAction::Idle};
    std::optional<NetworkViewStatus> networkStatus{};
    bool waitingNetwork{};
    std::uint64_t activityInstance{};
    [[nodiscard]] bool offline() const { return networkStatus == NetworkViewStatus::Offline; }
    bool operator==(const CatalogView&) const = default;
};
// 仅显式编辑时短暂交付，禁止并入目录、日志或窗口恢复记录。
struct NodeEditorView {
    std::string host;
    int port;
    bool authenticated;
    std::optional<VlessViewOptions> vless{};
    PasswordViewProtocol passwordProtocol{PasswordViewProtocol::Http};
    std::string certificateName{};
    bool passwordTcpFastOpen{}; // VLESS 继续使用自身选项，两个来源互斥。
};
struct NodeDetailsView {
    std::uint64_t id{};
    std::string latency;
    std::optional<bool> udpForwarding;
    std::optional<bool> tcpFastOpen;
    std::optional<NodeEditorView> editor{};
};
using ShowNodeDetails = std::function<void(NodeDetailsView)>;
using ShowProfileRules = std::function<void(std::vector<std::string>)>;

struct CatalogActions {
    std::function<void(ManualNodeInput)> preview;
    std::function<void()> confirm;
    std::function<void()> discard;
    std::function<void(std::uint64_t)> select;
    std::function<void(std::uint64_t, bool)> favorite;
    std::function<void(ClearNodesScope)> clear;
    std::function<void(std::uint64_t)> testLatency{};
    std::function<void(std::uint64_t)> refreshSubscription{};
    std::function<void()> refreshAll{};
    // 每次详情订阅返回本次释放动作。关闭、撤回或切页均需释放。
    std::function<std::function<void()>(ShowConnectionRates)> observeRates{};
    std::function<void()> toggleConnection{};
    std::function<void()> testAll{};
    std::function<void(std::uint64_t, ShowNodeDetails)> requestDetails{};
    std::function<void()> cancelDetails{};
    std::function<void()> cancelMeasurement{};
    std::function<void(LanguageChoice)> changeLanguage{};
    std::function<void(UpdateTarget, UpdateFrequency)> changeUpdateFrequency{};
    std::function<void(PreferenceSwitch, bool)> changePreferenceSwitch{};
    std::function<void(RetentionChoice)> changeLogRetention{};
    std::function<void(ProbeChoice)> changeProbeMethod{};
    // 演示清单不颁发真实节点的提交权限。正值为条数，零为取消，负值为失败。
    std::function<void(std::function<void(int)>)> previewDemoList{};
    std::function<void()> cancelDemoList{};
    std::function<void(DemoListPolicy, std::function<void(std::optional<DemoListCounts>)>)>
        prepareDemoList{};
    std::function<void(bool)> resolveDemoList{};
    std::function<void(DemoListPolicy, std::function<void(std::optional<DemoListCounts>)>)>
        receiveDemoList{};
    std::function<void()> exportNodeList{};
    std::function<void(std::string, std::string,
                       std::function<void(std::optional<ProfilePreviewView>)>)>
        prepareProfile{};
    std::function<void(bool)> resolveProfile{};
    // 仅取消选取时第二个参数为 true，读取或解析失败使用空摘要。
    std::function<void(std::function<void(std::optional<ProfilePreviewView>, bool)>)>
        prepareProfileFile{};
    // 名称和一次性 HTTPS 地址只进入本次查询。结果仅包含配置摘要。
    std::function<void(std::string, std::string,
                       std::function<void(std::optional<ProfilePreviewView>)>)>
        prepareProfileUrl{};
    std::function<void(SubscriptionDraft,
                       std::function<void(std::optional<SubscriptionPreviewView>)>)>
        prepareSubscription{};
    std::function<void(bool)> resolveSubscription{};
    // 使用打开弹窗时的目录与运行修订，旧弹窗不能覆盖新数据。
    std::function<void(std::uint64_t, std::string, std::uint64_t, std::uint64_t)>
        renameSubscription{};
    std::function<void(std::function<void(ActiveConnectionDetailsView)>)>
        requestConnectionDetails{};
    std::function<void()> cancelConnectionStart{};
    std::function<void()> cancelSubscriptionCommit{};
    std::function<void()> cancelRefreshAll{};
    std::function<void(std::uint64_t, std::string,
                       std::function<void(std::optional<SubscriptionPreviewView>)>)>
        prepareSubscriptionReplacement{};
    std::function<void(bool)> resolveSubscriptionReplacement{};
    std::function<void(std::uint64_t, ShowProfileRules)> requestProfileDetails{};
    std::function<void(std::uint64_t, std::uint64_t, std::uint64_t)> activateProfile{};
    std::function<void(std::uint64_t, std::uint64_t, std::uint64_t)> setDefaultProfile{};
    std::function<void(std::uint64_t, std::uint64_t, std::uint64_t)> restoreDefaultProfile{};
    std::function<void(RouteViewMode, std::uint64_t, std::uint64_t)> setRouteMode{};
    std::function<void(std::uint64_t, std::string, ShowRoutePrediction)> predictDomainRoute{};
    std::function<void(SubscriptionRemovalScope)> deleteSubscription{};
    std::function<void(SceneViewId, std::uint64_t, std::uint64_t)> selectScene{};
    std::function<void(SceneViewId, RouteViewMode, std::uint64_t, std::uint64_t)> setSceneMode{};
    std::function<void(bool, std::optional<std::uint64_t>, std::uint64_t, std::uint64_t)>
        setFallbackPolicy{};
    std::function<void(std::uint64_t runtimeGeneration)> pauseConnection{};
    std::function<void(ConnectionPauseView, PauseAction)> resolvePause{};
    std::function<void(ActivityCategory, ActivityNavigation, ShowActivityPage)> requestActivity{};
    std::function<void()> cancelActivity{};
    std::function<void(ActivityCategory, std::uint64_t, std::function<void(bool)>)> clearActivity{};
    std::function<void(TrafficPeriod, ShowTrafficStats)> requestStatistics{};
};
} // namespace nuclearboat::ui::presentation
