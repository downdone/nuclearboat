// M15 · 串行目录工作者使用。仅显式在线选择端口可切换既有服务，不启动连接。
// 验证　tests/sdk/application/connection-session/connection-session.unit-tests.cpp、B07
#pragma once

#include "demo-list-catalog.hpp"
#include "error-codes.hpp"
#include "ports/export-node-list-port.hpp"
#include "ports/local-catalog-store.hpp"
#include "ports/managed-route-plan.hpp"
#include "ports/online-reload-port.hpp"
#include "ports/online-selection-port.hpp"
#include "ports/remote-source-port.hpp"
#include "route-policy.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace nuclearboat::sdk::application {

struct OfflineNode {
    std::uint64_t id;
    std::string name;
    bool favorite;
    std::optional<LocalVlessOptions> vless{};
    LocalPasswordProtocol passwordProtocol{LocalPasswordProtocol::Http};
    std::uint64_t subscriptionId{};
    bool operator==(const OfflineNode&) const = default;
};

struct OfflineProfile {
    std::uint64_t id;
    std::string name;
    std::uint64_t updatedAtUtc;
    std::uint64_t sizeBytes;
    bool operator==(const OfflineProfile&) const = default;
};

struct OfflineSubscription {
    std::uint64_t id;
    std::string name;
    std::uint64_t updatedAtUtc;
    bool operator==(const OfflineSubscription&) const = default;
};

// 无网络读写的单次预测。只允许已校验的主机名返回给视图。
enum class LocalRouteAction { proxy, direct, reject, unknown };
struct LocalRoutePrediction {
    ControlMode mode;
    std::uint32_t ruleLine{};
    LocalRouteAction matched{LocalRouteAction::unknown};
    LocalRouteAction effective{LocalRouteAction::unknown};
    std::string host{};
};

struct OfflineSnapshot {
    std::uint64_t catalogRevision;
    std::uint64_t runtimeRevision;
    std::vector<OfflineNode> nodes;
    std::optional<std::uint64_t> selected;
    std::optional<CommitState> verifiedCommit{};
    std::vector<OfflineProfile> profiles{};
    std::vector<OfflineSubscription> subscriptions{};
    std::uint64_t activeProfileId{1};
    std::uint64_t defaultProfileId{1};
    ControlMode routeMode{ControlMode::Rule};
    std::optional<std::size_t> selectedScene{};
    std::array<ControlMode, 3> sceneModes{};
    bool fallbackEnabled{};
    std::optional<std::uint64_t> fallbackGroupId{};
    bool operator==(const OfflineSnapshot&) const = default;
};

struct OfflineNodeDetails {
    std::uint64_t revision;
    OfflineNode node;
    std::optional<bool> udpForwarding;
    std::optional<bool> tcpFastOpen;
    std::string host{};
    int port{};
    bool authenticated{};
    std::string certificateName{};
};

struct HttpPreview {
    std::uint64_t token;
    std::string name;
    std::uint32_t ruleCount{};
    std::uint64_t sizeBytes{};
    std::uint32_t nodeCount{};
};

using OfflineResult = std::variant<OfflineSnapshot, foundation::ErrorCode>;
using PreviewResult = std::variant<HttpPreview, foundation::ErrorCode>;

class LocalFileReader;
class ManualCatalog;

class OfflineCatalog final {
public:
    explicit OfflineCatalog(std::unique_ptr<LocalCatalogStore> store,
                            std::shared_ptr<LocalFileReader> files = {},
                            std::shared_ptr<NodeListExportWriter> exporter = {},
                            std::shared_ptr<RemoteSourceReader> remote = {},
                            OnlineSelectionPort* selection = nullptr,
                            OnlineReloadPort* reload = nullptr);
    ~OfflineCatalog();

    [[nodiscard]] OfflineResult load();
    [[nodiscard]] std::variant<LocalRoutePrediction, foundation::ErrorCode>
    predictDomainRoute(std::uint64_t profileId, CatalogVersions expected,
                       std::string_view destination) const;
    [[nodiscard]] std::variant<std::string, foundation::ErrorCode>
    profileRules(std::uint64_t profileId, std::uint64_t catalogRevision) const;
    [[nodiscard]] OfflineResult activateProfile(std::uint64_t profileId, CatalogVersions expected,
                                                std::uint64_t generation, std::stop_token stop,
                                                std::stop_token cancel);
    [[nodiscard]] OfflineResult setDefaultProfile(std::uint64_t profileId,
                                                  CatalogVersions expected);
    [[nodiscard]] OfflineResult setRouteMode(ControlMode mode, CatalogVersions expected,
                                             std::uint64_t generation, std::stop_token stop,
                                             std::stop_token cancel,
                                             std::optional<std::size_t> scene = {});
    [[nodiscard]] OfflineResult setSceneRouteMode(std::size_t scene, ControlMode mode,
                                                  CatalogVersions expected,
                                                  std::uint64_t generation, std::stop_token stop,
                                                  std::stop_token cancel);
    [[nodiscard]] OfflineResult setFallbackPolicy(bool enabled, std::optional<std::uint64_t> group,
                                                  CatalogVersions expected,
                                                  std::uint64_t generation, std::stop_token stop,
                                                  std::stop_token cancel);
    // D10.1 仅供后续显式预览调用。成功返回完整字节，读取本身不改变目录或运行状态。
    [[nodiscard]] RemoteReadResult readRemote(const RemoteSource& source,
                                              std::stop_token stop) const noexcept;
    [[nodiscard]] bool canExport() const noexcept { return exporter_ != nullptr; }
    // 确认版本只限定公开清单，写授权与读文件、手动候选互不通用。
    [[nodiscard]] std::variant<ExportReceipt, foundation::ErrorCode>
    exportNodes(AuthorizedExport target, std::uint64_t revision, std::stop_token stop) const;
    [[nodiscard]] std::variant<ManagedRoutePlan, foundation::ErrorCode>
    prepareRouting(CatalogVersions expected, std::uint64_t ruleRevision) const;
    [[nodiscard]] domain::RoutingReferences routing() const;
    [[nodiscard]] std::variant<OfflineNodeDetails, foundation::ErrorCode>
    details(std::uint64_t revision, std::uint64_t nodeId) const;
    [[nodiscard]] PreviewResult
    preview(std::string host, int port, std::string remark, std::string_view username = {},
            std::string_view password = {}, std::optional<LocalNodeEdit> edit = {},
            std::optional<LocalVlessOptions> vless = {},
            LocalPasswordProtocol passwordProtocol = LocalPasswordProtocol::Http,
            std::string certificateName = {}, bool passwordTcpFastOpen = false,
            std::uint64_t onlineGeneration = 0);
    [[nodiscard]] PreviewResult previewProfile(std::string name, std::string rules);
    [[nodiscard]] PreviewResult previewProfileFile(std::uint64_t fileToken, std::uint64_t instance,
                                                   std::stop_token stop);
    [[nodiscard]] PreviewResult previewRemoteProfile(std::string name, const RemoteSource& source,
                                                     std::stop_token stop);
    // 只交付摘要和专用令牌，用户确认后才写入。
    [[nodiscard]] PreviewResult previewSubscription(std::string name, RemoteSource source,
                                                    std::string filter, std::uint32_t limit,
                                                    std::stop_token stop,
                                                    std::uint64_t onlineGeneration = 0);
    [[nodiscard]] OfflineResult commitProfile(std::uint64_t token, CatalogVersions expected);
    [[nodiscard]] OfflineResult commitSubscription(std::uint64_t token, CatalogVersions expected);
    [[nodiscard]] bool canSubscribeOnline() const noexcept { return reload_ && remote_; }
    [[nodiscard]] bool canRefreshSubscriptions() const noexcept { return remote_ != nullptr; }
    [[nodiscard]] PreviewResult previewReplacement(std::uint64_t subscriptionId, std::string url,
                                                   CatalogVersions expected, std::stop_token stop,
                                                   std::uint64_t generation = 0);
    [[nodiscard]] OfflineResult replaceSubscription(std::uint64_t subscriptionId,
                                                    std::uint64_t token, CatalogVersions expected,
                                                    std::uint64_t generation, std::stop_token stop,
                                                    std::stop_token cancel);
    [[nodiscard]] OfflineResult refreshSubscription(std::uint64_t subscriptionId,
                                                    CatalogVersions expected,
                                                    std::uint64_t generation, std::stop_token stop,
                                                    std::stop_token cancel);
    [[nodiscard]] OfflineResult commitSubscriptionOnline(std::uint64_t token,
                                                         CatalogVersions expected,
                                                         std::uint64_t generation,
                                                         std::stop_token stop,
                                                         std::stop_token cancel = {});
    [[nodiscard]] OfflineResult renameSubscription(std::uint64_t id, std::string name,
                                                   CatalogVersions expected);
    // M26 已复核确认范围，命中选择或出口时须先核实归还再传零代次。
    [[nodiscard]] OfflineResult deleteSubscription(std::uint64_t subscriptionId,
                                                   CatalogVersions expected,
                                                   std::uint64_t generation, std::stop_token stop,
                                                   std::stop_token cancel);
    // 演示候选只在此 SDK 实例中保留。即使预先取消也交给 M16 核销读授权。
    [[nodiscard]] std::variant<DemoPlan, foundation::ErrorCode>
    previewDemoNodeList(std::uint64_t fileToken, std::uint64_t instance, std::stop_token stop,
                        DemoPolicy policy = DemoPolicy::Skip);
    // 模拟接收只使用 M16 的固定样例，不能从文件端口或设备取得内容。
    [[nodiscard]] std::variant<DemoPlan, foundation::ErrorCode>
    previewDemoSample(DemoPolicy policy, std::stop_token stop);
    [[nodiscard]] std::optional<foundation::ErrorCode> commitDemoNodeList(std::uint64_t token,
                                                                          CatalogVersions expected);
    bool discard(std::uint64_t token);
    void discardPreviews() noexcept;

    [[nodiscard]] OfflineResult commit(std::uint64_t token, CatalogVersions expected);
    [[nodiscard]] bool canReloadOnline() const noexcept { return reload_ != nullptr; }
    [[nodiscard]] OfflineResult commitOnline(std::uint64_t token, CatalogVersions expected,
                                             std::uint64_t generation, std::stop_token stop);
    [[nodiscard]] OfflineResult select(std::uint64_t id, CatalogVersions expected);
    [[nodiscard]] OfflineResult selectDirect(std::uint64_t id, CatalogVersions expected,
                                             std::uint64_t generation, std::stop_token stop);
    [[nodiscard]] bool canSelectOnline() const noexcept { return selection_ != nullptr; }
    // 只捕获由宿主持有的线程安全端口。回调不跨线程读取目录或访问提交状态。
    [[nodiscard]] std::function<bool(OnlineSelection, std::stop_token)> selectionPreflight() const;
    [[nodiscard]] bool applyFallback(OnlineSelection change, std::stop_token stop) noexcept;
    [[nodiscard]] OfflineResult selectOnline(std::uint64_t id, CatalogVersions expected,
                                             std::uint64_t generation, std::stop_token stop,
                                             std::optional<OnlineSelection> prepared = {});
    [[nodiscard]] OfflineResult favorite(std::uint64_t id, bool enabled, CatalogVersions expected);
    // 仅接收 M26 核验过当前全量范围的确认。
    [[nodiscard]] OfflineResult clear(CatalogVersions expected);

    [[nodiscard]] bool settled() const noexcept;
    [[nodiscard]] OfflineResult reconcile();
    // 仅在已确认提交、原终态不可查时重建同一次发布内容。不能借此重做命令。
    [[nodiscard]] OfflineResult rebuildPublication(CatalogVersions committed);

private:
    [[nodiscard]] PreviewResult previewReadProfile(std::string name, std::string rules,
                                                   std::stop_token stop);
    [[nodiscard]] std::variant<DemoPlan, foundation::ErrorCode>
    prepareDemoList(std::optional<DemoNodeList> nodes, DemoPolicy policy, std::stop_token stop);
    [[nodiscard]] OfflineSnapshot snapshot() const;
    [[nodiscard]] OfflineResult authorize(LocalCatalog candidate);
    [[nodiscard]] OfflineResult applyRouteChoice(LocalCatalog candidate, std::uint64_t generation,
                                                 std::stop_token stop, std::stop_token cancel);
    [[nodiscard]] OfflineResult commitRefresh(LocalCatalog candidate, std::uint64_t subscriptionId,
                                              std::uint64_t generation, std::stop_token stop,
                                              std::stop_token cancel, bool replaceSource);
    [[nodiscard]] OfflineResult commitReload(LocalCatalog candidate, std::uint64_t generation,
                                             std::stop_token stop, std::stop_token cancel = {},
                                             std::uint64_t refreshId = 0,
                                             bool replaceSource = false,
                                             std::uint64_t deletionId = 0);
    struct PendingSelection {
        OnlineSelection change;
        std::stop_token stop;
    };
    struct PendingReload {
        LeaseBinding binding;
        ManagedRoutePlan original, proposed;
        std::stop_token stop;
    };
    // 未改变生效模式的场景编辑和直连改选均不重载。仅认可本代确切的旧计划版本。
    struct LoadedPlan {
        std::uint64_t generation, runtimeRevision;
        std::optional<LeaseBinding> binding{};
        std::optional<std::uint64_t> directSelection{};
    };
    [[nodiscard]] bool matchLoadedPlan(ManagedRoutePlan& plan, const OnlineReloadFacts& facts,
                                       std::uint64_t generation) const;
    [[nodiscard]] bool restoreReload() noexcept;
    [[nodiscard]] bool restoreSelection() noexcept;
    void confirmSelection() noexcept;
    void confirmReload() noexcept;
    [[nodiscard]] std::optional<std::uint64_t> fallbackFor(std::uint64_t generation) const noexcept;
    [[nodiscard]] bool awaitingVerification() const noexcept {
        return verifyingPublication_ || pendingSelection_ || pendingReload_;
    }
    const domain::RoutingReferences routing_;
    std::unique_ptr<ManualCatalog> catalog_;
    std::shared_ptr<LocalFileReader> files_;
    std::shared_ptr<NodeListExportWriter> exporter_;
    std::shared_ptr<RemoteSourceReader> remote_;
    OnlineSelectionPort* selection_{};
    std::optional<PendingSelection> pendingSelection_;
    OnlineReloadPort* reload_{};
    std::optional<PendingReload> pendingReload_;
    std::optional<LoadedPlan> loadedPlan_;
    struct FallbackExit {
        std::uint64_t generation, nodeId;
    };
    std::optional<FallbackExit> fallbackExit_;
    DemoListCatalog demo_;
    std::optional<CatalogVersions> verifyingPublication_;
};

} // namespace nuclearboat::sdk::application
