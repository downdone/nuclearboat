// M01 · ui/pages/home · SYS-01、HOME-01　交付共用窗口与空目录、添加正文、订阅模态。
// 验证　tests/ui/pages/home/home.unit-tests.cpp
#pragma once

#include "page-content.hpp"

#include <QString>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace nuclearboat::ui::pages {
// 单次交付给表现层，不属于可恢复的页面状态。
struct VlessPageOptions {
    bool tls{true};
    bool vision{};
    bool multiplex{};
    bool tcpFastOpen{};
    bool xudp{};
    bool operator==(const VlessPageOptions&) const = default;
};

enum class PasswordPageProtocol { Http, Socks5, ShadowsocksAes128Gcm, TrojanTls };
struct NodeSubmission {
    QString server;
    int port;
    QString remark;
    QString username;
    QString password;
    bool favorite{};
    std::optional<VlessPageOptions> vless{};
    bool favoriteOnly{};
    PasswordPageProtocol passwordProtocol{PasswordPageProtocol::Http};
    QString certificateName{};
    bool passwordTcpFastOpen{};
};

enum class NodeEditorStart {
    Subscription,
    Manual,
    ScanSample,
    OnlineHttp,
    OnlineSubscription,
    OnlineSubscriptionAndHttp
};

struct SubscriptionSubmission {
    QString name;
    QString url;
    QString userAgent;
    QString filter;
    std::uint32_t limit;
};

struct DemoListSummary {
    int added{}, overwritten{}, skipped{}, renamed{};
};

struct HomeActions {
    std::function<void()> addNode;
    std::function<void()> addSubscription;
    std::function<void()> manualNode{};
    std::function<void()> importDemoList{};
    std::function<void()> scanSample{};
};

struct HomePosition {
    std::uint64_t groupId{}, nodeId{};
    int column{}, offset{};
};

struct ConnectionRates {
    std::uint64_t uploadBytesPerSecond{}, downloadBytesPerSecond{};
};

struct ConnectionDetails {
    QString selected;
    std::optional<QString> active;
    QString route;
    QString duration;
    std::optional<std::uint64_t> switchTarget{};
    bool returnToSelection{};
    std::uint16_t localHttpPort{};
};

struct HomeNode {
    std::uint64_t id;
    QString name;
    QString protocol;
    bool favorite;
    bool selected;
    QString latency{};
    QString groupName{};
    QString regionCode{};
    std::optional<bool> udpForwarding{};
    std::optional<bool> tcpFastOpen{};
    std::optional<std::uint32_t> latencyMs{};
};

struct LocalNodeEditor {
    HomeNode node;
    QString host;
    int port;
    bool authenticated;
    std::optional<VlessPageOptions> vless{};
    PasswordPageProtocol passwordProtocol{PasswordPageProtocol::Http};
    QString certificateName{};
    bool passwordTcpFastOpen{};
};

struct HomeNodeGroup {
    std::uint64_t id;
    QString name;
    std::vector<HomeNode> rows{};
    int total{};
    bool expanded{true};
    bool subscription{};
    QString updatedAt{};
    QString refreshStatus{};
    bool refreshPending{}, retryRefresh{};
    bool canReplaceSource{};
    bool canDeleteSubscription{};
};

enum class HomeOrder { Source, Name, Latency };

struct HomeCatalog {
    std::vector<HomeNode> nodes;
    int total = 0;
    QString target;
    QString query;
    bool expanded = true;
    bool favoritesOnly = false;
    HomeOrder order{HomeOrder::Source};
    bool canWrite = false;
    bool canLocate = false;
    std::vector<HomeNodeGroup> groups{};
    bool canSelect = true;
    bool canMeasure = true;
    bool measurementPending{};
    bool canRefreshGroup = true;
    bool canRefreshAll = true;
    bool connected = false;
    QString routeName{};
    bool listEditing{};
    bool canEditList{};
    std::set<std::uint64_t> markedNodes{};
    QString probeMethod{};
    bool canRenameSubscription{};
    bool canCancelConnection{};
    bool canSelectOnline{};
    bool canAppendHttpOnline{};
    bool canAppendSubscriptionOnline{};
    QString batchAction{};
    bool paused{};
    bool waitingNetwork{};
};

struct CatalogPageActions {
    std::function<void()> addNode;
    std::function<void(std::uint64_t)> select;
    std::function<void(std::uint64_t)> details;
    std::function<void(QString)> search;
    std::function<void(HomeOrder)> sort;
    std::function<void(bool)> filterFavorites;
    std::function<void(bool)> expand;
    std::function<void()> locate;
    std::function<void(std::uint64_t)> testLatency{};
    std::function<void(std::uint64_t)> refreshGroup{};
    std::function<void()> refreshAll{};
    std::function<void(std::uint64_t, bool)> expandGroup{};
    std::function<void()> showConnection{};
    std::function<void()> toggleConnection{};
    std::function<void()> showRouting{};
    std::function<void()> testAll{};
    std::function<void(bool)> editList{};
    std::function<void(std::vector<std::uint64_t>, bool)> markNodes{};
    std::function<void()> chooseMethod{};
    std::function<void(std::uint64_t)> renameSubscription{};
};

struct RoutingChoice {
    QString name;
    bool selected{};
    bool effective{};
    std::function<void()> choose{};
    QString value{};
    bool opensPage{};
    std::function<void()> edit{};
};
struct FallbackActions {
    bool enabled{};
    std::function<void()> toggle{};
    QString scope{};
    std::function<void()> openScope{};
    int focusRow{-1};
};
class HomePage final {
public:
    [[nodiscard]] static PageContent emptyCatalog(HomeActions actions);
    [[nodiscard]] static PageContent addNode(std::function<void()> back);
    [[nodiscard]] static PageContent routing(std::function<void()> back,
                                             std::function<void()> openGroups,
                                             std::vector<RoutingChoice> choices = {},
                                             std::optional<bool> fallback = {},
                                             bool showLayout = false, bool focusScene = false);
    [[nodiscard]] static PageContent sceneRouting(std::function<void()> back,
                                                  std::vector<RoutingChoice> choices,
                                                  QString sceneName = {}, int editRow = -1);
    [[nodiscard]] static PageContent withFallback(PageContent routing, FallbackActions policy);
    [[nodiscard]] static PageContent groups(std::function<void()> back,
                                            std::vector<RoutingChoice> scopes = {});
};

enum class LogCategory { Proxy, Dns };

class DesktopPages final {
public:
    DesktopPages(std::function<void(RootPage)> navigate, std::function<void()> requestClose);
    ~DesktopPages();
    void retranslate();
    void present(PageContent page);
    void presentNodes(HomeCatalog catalog, CatalogPageActions actions);
    // M11 离页前采集，完成新投影后恢复。不保留索引、控件或敏感输入。
    [[nodiscard]] HomePosition position() const;
    void restorePosition(HomePosition position);
    void focusRouting();
    void focusProbeMethod();
    [[nodiscard]] QString editorRemark() const;
    void setEditorRemark(const QString& remark);
    void locateNode(std::uint64_t id);
    void editNode(NodeEditorStart start, std::function<void()> back,
                  std::function<void(NodeSubmission)> preview,
                  std::optional<LocalNodeEditor> existing = {});
    void setCanEdit(bool enabled, std::function<void()> importDemoList = {},
                    std::function<void()> cancelDemoList = {},
                    std::function<void(SubscriptionSubmission)> previewSubscription = {});
    void setFeedback(const QString& message);
    void setProgress(const QString& message);
    void previewNode(const QString& name, std::function<void(bool)> finish);
    void showDetails(const HomeNode& node, std::function<void()> favorite);
    void showInterruptedConnection(const QString& name, const std::vector<HomeNode>& alternatives,
                                   std::function<void()> retry,
                                   std::function<void(std::uint64_t)> select);
    void dismissInterruption();
    // 仅实际打开时返回 true，M11 据此订阅速率。用户关闭或撤销都会释放本次展示需求。
    bool showConnectionDetails(const ConnectionDetails& details,
                               std::function<void(std::uint64_t)> switchNode,
                               std::function<void()> closed = {}, std::function<void()> pause = {});
    void setConnectionRates(std::optional<ConnectionRates> rates);
    void revokeConnectionSwitch();
    // 每次确认只绑定创建时的用途与范围。切页时由 present 撤下，结果过期由 M11 主动撤下。
    // 未提供确认回调时只读。零表示取消，负数展示不含文件信息的错误。
    void previewDemoList(int count, std::function<void(bool)> finish = {});
    // 只有预览绑定确认动作。成功结果只可关闭，已有模态时拒绝替换。
    [[nodiscard]] bool showDemoListSummary(DemoListSummary counts,
                                           std::function<void(bool)> finish = {});
    // 确认只交付选择目标的意图。收到成功终态后才展示实际条数和字节数。
    void confirmExportNodeList(int count, std::function<void()> proceed);
    void showExportedNodeList(int count, std::uint64_t bytes);
    [[nodiscard]] bool testRules(std::function<void(QString)> predict,
                                 std::function<void(bool)> finish, bool retesting = false);
    void showPredictionError();
    void showPrediction(const QString& summary, bool offerRetest);
    [[nodiscard]] bool editProfile(std::function<void(QString, QString)> prepare,
                                   std::function<void(bool)> finish, bool fromUrl = false);
    void showProfileError();
    void showProfilePreview(const QString& name, std::uint32_t ruleCount, std::uint64_t bytes);
    void showProfileDetails(const QString& name, const QString& rules,
                            std::function<void()> activate, std::function<void()> setDefault = {});
    void confirmRestoreProfile(const QString& name, std::function<void()> restore);
    void setCanAddProfile(bool enabled);
    void showProfileFileError();
    [[nodiscard]] bool previewProfileFile(const QString& name, std::uint32_t ruleCount,
                                          std::uint64_t bytes, std::function<void(bool)> finish);
    void previewConfig(const QString& name, std::function<void(bool)> finish);
    void confirmClearLogs(LogCategory category, std::uint64_t scope,
                          std::function<void(LogCategory, std::uint64_t)> clear);
    void confirmClear(int count, bool disconnectFirst, std::function<void()> clear);
    void dismissNodeClear();
    void dismissConfirmation();
    void openSubscription(std::function<void(bool)> finish = {});
    bool editSubscription(std::function<void(SubscriptionSubmission)> preview,
                          std::function<void()> cancel, std::optional<QString> retryRemark = {},
                          bool replacement = false);
    bool readSubscription(std::function<void()> cancel);
    void showSubscriptionError();
    void setSubscriptionCancellation(std::function<void()> request);
    void showSubscriptionPreview(const QString& name, std::uint32_t nodeCount,
                                 std::function<void()> save);
    void renameSubscription(QString name, std::vector<QString> otherNames,
                            std::function<void(QString)> save, std::function<void()> replace = {},
                            std::function<void()> remove = {});
    void confirmDeleteSubscription(const QString& name, int count, bool disconnectFirst,
                                   std::function<void()> remove);
    void dismissSubscriptionName();
    void allowClose();
    void setCloseRetry(std::function<void()> retry);
    void setCloseFailure(bool failed);
    [[nodiscard]] QWidget* window() const;

private:
    class Window;
    std::unique_ptr<Window> window_;
};
} // namespace nuclearboat::ui::pages
