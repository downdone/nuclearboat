// M12 · 独立跟踪目录操作，不占用安全停止通道。所有入口只在 GUI 线程调用。验证见 U12、B04。
#pragma once
#include "desktop-commands.hpp"
#include "desktop-events.hpp"
#include "desktop-queries.hpp"
#include "sdk-client.hpp"

#include <QTimer>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace nuclearboat::ui::presentation {

class CatalogClient final : public std::enable_shared_from_this<CatalogClient> {
public:
    CatalogClient(contract::DesktopCommands& commands, contract::DesktopQueries& queries,
                  contract::DesktopEvents& events, SdkClient::Post post,
                  std::function<void()> resync, std::function<bool()> disconnect);
    ~CatalogClient();
    [[nodiscard]] CatalogActions actions(std::shared_ptr<ImportFileSelection> files = {},
                                         std::shared_ptr<ExportFileSelection> exports = {});
    void observe(std::function<void(CatalogView)> callback);
    void detach() noexcept;
    void beginShutdown();
    void pause(bool failed);
    void restore(const contract::DesktopSnapshot& snapshot, bool confirmedOff,
                 std::optional<contract::RequestId> localStop);
    void receive(const contract::DesktopEvent& event, bool confirmedOff);
    void finishRefreshStop(StopState outcome, bool confirmedOff, bool projectionFollows);

private:
    // 本窗独立的偏好请求与旧窗口遗留请求共用按 ID 补查机制，不占用测量取消权。
    struct TrackedRequest {
        std::optional<contract::QueryId> query;
        contract::QueryHandle handle;
        bool waitingForEvent{};
    };
    void restoreRequests(const contract::DesktopSnapshot&,
                         std::optional<contract::RequestId> localStop);
    void queryTracked();
    void resolveTracked(const contract::RequestResult&);
    void project(const contract::DesktopSnapshot& snapshot, bool confirmedOff);
    void inheritVerification(const contract::DesktopSnapshot& snapshot);
    bool applyVerification(const contract::DesktopSnapshot& snapshot);
    void publish();
    void projectRouting();
    void requestActivity(ActivityCategory category, ActivityNavigation step,
                         ShowActivityPage display);
    void cancelActivity() noexcept;
    void finishActivity(std::optional<ActivityPageView> page);
    void requestStatistics(TrafficPeriod period, ShowTrafficStats display);
    void finishStatistics(std::optional<TrafficStatsView> stats);
    void clearActivity(ActivityCategory category, std::uint64_t scope,
                       std::function<void(bool)> done);
    void preview(ManualNodeInput input);
    enum class OnlineSource { Http, Subscription };
    struct OnlineAppend {
        contract::CatalogRevision catalog;
        contract::RuntimeRevision runtime;
        contract::RuntimeGeneration generation;
        contract::NodeId selected;
        std::optional<contract::NodeId> active;
        std::size_t count;
        OnlineSource source;
        std::size_t groups;
        std::optional<SubscriptionPreviewView> summary{};
        bool cancellable{};
        std::optional<contract::RequestId> cancellation{};
    };
    void bindOnlineAppend(OnlineSource source);
    [[nodiscard]] bool onlineSourceAvailable(OnlineSource source) const;
    [[nodiscard]] bool onlineAppendCurrent() const;
    [[nodiscard]] bool canAppendOnline(OnlineSource source) const;
    [[nodiscard]] bool appendedSubscriptionVisible() const;
    void requestDetails(std::uint64_t id, ShowNodeDetails display);
    void requestProfileDetails(std::uint64_t id, ShowProfileRules display);
    void predictDomainRoute(std::uint64_t id, std::string destination, ShowRoutePrediction display);
    [[nodiscard]] bool beginProfileChange(std::uint64_t id, contract::CatalogRevision catalog,
                                          contract::RuntimeRevision runtime,
                                          contract::OperationKind kind, bool requireDefault);
    [[nodiscard]] bool routingChangeVisible() const;
    [[nodiscard]] bool fallbackGroupExists(std::uint64_t group) const;
    bool beginRouteChange(contract::RouteMode mode, std::optional<contract::SceneId> scene,
                          contract::CatalogRevision catalog, contract::RuntimeRevision runtime,
                          contract::OperationKind kind);
    [[nodiscard]] bool removalPending() const;
    [[nodiscard]] bool removalVisible() const;
    void requestConnectionDetails(std::function<void(ActiveConnectionDetailsView)> display);
    std::function<void()> observeRates(ShowConnectionRates display);
    void stopRates() noexcept;
    void projectConnection(const contract::DesktopSnapshot& snapshot);
    [[nodiscard]] bool selectionMatchesExit(contract::NodeId target) const;
    void clearConnection();
    void cancelConnectionStart();
    void cancelSubscriptionCommit();
    void cancelRefreshAll();
    void cancelDetails();
    using DemoCompletion = std::function<void(std::optional<DemoListCounts>)>;
    void prepareDemoList(std::shared_ptr<ImportFileSelection> files, DemoListPolicy policy,
                         DemoCompletion finish);
    void resolveDemoList(bool confirm);
    struct PreparedList {
        contract::PreviewToken token;
        contract::CatalogRevision catalog;
        contract::RuntimeRevision runtime;
        DemoListCounts counts;
    };
    std::optional<PreparedList> preparedList_;
    std::optional<DemoListCounts> submittingList_;
    using ProfileCompletion = std::function<void(std::optional<ProfilePreviewView>)>;
    using ImportCompletion = std::function<void(const contract::ImportPreview*)>;
    ImportCompletion importCompletion_;
    bool readingSubscription_{};
    bool remoteImport_{};
    void prepareImport(contract::ImportSource input, ImportCompletion complete,
                       contract::QueryId id = {});
    void resolveSubscription(bool confirm);
    void resolveSubscriptionReplacement(bool confirm);
    [[nodiscard]] bool replacementCurrent() const;
    struct Replacement {
        contract::SubscriptionId source;
        contract::CatalogRevision catalog;
        contract::RuntimeRevision runtime;
        std::uint64_t generation;
        std::string name;
        std::string updatedAt;
        std::uint32_t count{};
    };
    std::optional<Replacement> replacement_;
    struct ImportInbox;
    std::shared_ptr<ImportInbox> importInbox_;
    using ProfileFileCompletion = std::function<void(std::optional<ProfilePreviewView>, bool)>;
    std::optional<contract::QueryId> profilePicker_;
    std::function<void()> revokeProfileFile_;
    void chooseProfileFile(const std::shared_ptr<ImportFileSelection>& files,
                           ProfileFileCompletion complete);
    void prepareProfile(contract::ImportSource input, ProfileCompletion complete,
                        contract::QueryId id = {});
    void resolveProfile(bool confirm);
    void cancelDemoList();
    void exportNodeList(const std::shared_ptr<ExportFileSelection>& files);
    void releaseExport() noexcept;
    std::function<void()> revokeExport_;
    std::size_t exportCount_{};
    std::uint64_t exportGeneration_{};
    bool choosingExport_{};
    std::optional<contract::QueryId> listId_;
    contract::QueryHandle listQuery_;
    std::function<void()> revokeFile_;
    void release(contract::PreviewToken token);
    void discard();
    template <class Change, class T>
    void submitPreference(Change change, T PreferenceView::* field, T value);
    void submit(contract::CommandPayload payload);
    void verify(std::optional<contract::RequestId> missingCancellation);
    void deferVerification();
    void finishRefresh(GroupRefresh status);
    void uncertainSelection();
    void finish(std::string error);
    void resolve(const contract::RequestResult& result);
    void timeout();
    [[nodiscard]] bool writable() const;
    template <class Value, class Callback> auto onGui(Callback callback);
    contract::DesktopCommands& commands_;
    contract::DesktopQueries& queries_;
    contract::DesktopEvents& events_;
    SdkClient::Post post_;
    std::function<void()> resync_;
    std::function<bool()> disconnect_;
    std::function<void(CatalogView)> observe_;
    CatalogView view_;
    contract::SdkInstanceId instance_;
    std::uint64_t sequence_{};
    std::optional<contract::RequestId> pending_;
    std::optional<contract::SetConnectionEnabled> connectionIntent_;
    std::optional<std::uint64_t> pausedSelection_;
    std::optional<contract::RequestId> startCancellation_;
    bool canCancelStart_{};
    bool connectionAvailable_{};
    bool onlineSelectionAvailable_{};
    bool onlineAppendAvailable_{};
    bool onlineSubscriptionAvailable_{};
    bool onlineProfileActivationAvailable_{};
    std::optional<ClearNodesScope> clearScope_{};
    std::uint64_t clearingRevision_{};
    bool confirmedEmpty_{};
    std::map<std::uint64_t, SubscriptionRemovalScope> removalScopes_;
    std::optional<SubscriptionRemovalScope> removing_{};
    struct SceneSettings {
        std::optional<contract::SceneId> selected{};
        std::array<contract::RouteMode, 3> modes{};
        bool operator==(const SceneSettings&) const = default;
    };
    SceneSettings scenes_;
    struct FallbackPolicy {
        bool enabled{};
        std::optional<contract::GroupId> group{};
        bool operator==(const FallbackPolicy&) const = default;
    };
    FallbackPolicy fallback_;
    struct FallbackWrite {
        FallbackPolicy prior;
        FallbackPolicy target;
        std::optional<std::uint64_t> selected;
        std::optional<contract::NodeId> active;
    };
    struct RoutingChange {
        std::optional<std::uint64_t> id;
        contract::CatalogRevision catalog;
        contract::RuntimeRevision runtime;
        contract::OperationKind kind;
        std::vector<RoutingProfileView> prior;
        std::optional<contract::RouteMode> targetMode{};
        contract::RouteMode priorMode{contract::RouteMode::profile};
        std::optional<std::string> priorActive{};
        std::optional<contract::SceneId> targetScene{};
        SceneSettings priorScenes{};
        std::optional<FallbackWrite> fallback{};
    };
    std::optional<RoutingChange> routingChange_;
    bool subscriptionRefreshAvailable_{};
    struct RefreshBatch {
        contract::BatchId id;
        std::vector<contract::SubscriptionId> sources{};
        std::set<contract::SubscriptionId> waiting{};
        bool cancellable{};
        bool cancelling{};
        bool inSnapshot{};
    };
    struct PendingRefresh {
        contract::SubscriptionId source;
        std::uint64_t catalogRevision;
        bool checking{};
        bool retrying{};
        std::optional<GroupRefresh> latest{};
        std::string stopError{};
        std::optional<RefreshBatch> batch{};
        bool restoredReplacement{};
    };
    std::optional<PendingRefresh> refreshing_;
    std::optional<contract::RequestId> refreshCancellation_;
    std::optional<OnlineAppend> onlineAppend_;
    std::optional<contract::NodeId> onlineSelection_;
    bool selectionInSnapshot_{};
    bool awaitingSelectionFact_{};
    std::optional<contract::NodeId> activeNode_{};
    contract::RouteMode routeMode_{contract::RouteMode::profile};
    bool readingConnection_{};
    bool readingProfile_{};
    ShowRoutePrediction prediction_{};
    contract::Subscription rateSubscription_;
    ShowConnectionRates showRates_;
    std::uint64_t rateEpoch_{}, lastSample_{};
    std::optional<contract::TestNodeLatency> measuring_;
    std::optional<contract::RequestId> cancelling_;
    bool measurementInSnapshot_{};
    void cancelMeasurement();
    std::optional<contract::PreviewToken> token_;
    std::optional<contract::QueryId> reading_;
    contract::QueryHandle query_;
    QTimer timer_;
    std::optional<contract::QueryId> detailsId_;
    contract::QueryHandle detailsQuery_;
    QTimer detailsTimer_;
    std::optional<contract::QueryId> activityId_;
    contract::QueryHandle activityQuery_;
    QTimer activityTimer_;
    ShowActivityPage showActivity_;
    ShowTrafficStats showStatistics_;
    ActivityCategory activityCategory_{};
    std::uint64_t nextActivityCursor_{};
    std::vector<std::uint64_t> activityCursors_;
    std::optional<ActivityPageView> firstActivityPage_;
    struct ActivityGrant {
        contract::SdkInstanceId instance;
        ActivityCategory category;
        std::uint64_t scope;
        contract::ClearToken token;
    };
    std::optional<ActivityGrant> activityGrant_, firstActivityGrant_;
    struct PendingActivityClear {
        ActivityCategory category;
        std::function<void(bool)> done;
        bool pageCurrent{true};
    };
    std::optional<PendingActivityClear> activityClear_;
    std::map<contract::RequestId, TrackedRequest> tracked_;
    QTimer recoveryTimer_;
    bool loaded_{};
    bool synchronized_{};
    bool closing_{};
    // 即使暂时失去可读快照，也不能向同一实例的更低版本重新授权。
    std::uint64_t preferenceFloor_{};
    std::optional<contract::RequestId> preferenceRequest_;
    void finishPreference();
    std::function<bool(const PreferenceView&)> matchesPreference_;
};

// M12 唯一的进程内请求/查询身份来源，跨窗口不复用。
[[nodiscard]] std::uint64_t nextClientId();
} // namespace nuclearboat::ui::presentation
