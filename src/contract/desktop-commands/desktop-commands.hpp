// M13 · 写入请求与受理结果。受理不承诺执行成功，不含实际出口。
// 验证　desktop-commands.unit-tests.cpp、contract.integration-tests.cpp
#pragma once

#include "desktop-events.hpp"

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace nuclearboat::contract {

struct SelectNode {
    NodeId nodeId;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool operator==(const SelectNode&) const = default;
};

struct SetConnectionEnabled {
    bool enabled;
    std::optional<NodeId> nodeId{};
    std::optional<CatalogRevision> catalogRevision{};
    std::optional<RuntimeRevision> runtimeRevision{};
    bool operator==(const SetConnectionEnabled&) const = default;
};

// 只暂停签发时的运行代次。关闭开关单独撤销恢复意图。
struct PauseConnection {
    RuntimeGeneration runtimeGeneration;
    std::uint32_t durationSeconds{300};
    bool operator==(const PauseConnection&) const = default;
};

struct ResumeConnection {
    std::uint64_t pauseId{};
    bool operator==(const ResumeConnection&) const = default;
};

// 启用已有配置，运行版本与目录版本均需来自同一份快照。
struct ActivateRoutingProfile {
    std::uint64_t profileId;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool requireDefault{};
    bool operator==(const ActivateRoutingProfile&) const = default;
};

// 只变更恢复默认的引用，不触发运行计划切换。
struct SetDefaultRoutingProfile {
    std::uint64_t profileId;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool operator==(const SetDefaultRoutingProfile&) const = default;
};

// 仅请求复核当前归还责任，不授权恢复任意目标或系统值。
struct RetryProxyRelease {
    bool operator==(const RetryProxyRelease&) const = default;
};

struct CancelRequest {
    RequestId targetRequestId;
    bool operator==(const CancelRequest&) const = default;
};

struct CommitImport {
    PreviewToken token;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool demoList{};
    bool routingProfile{};
    bool subscription{};
    bool operator==(const CommitImport&) const = default;
};

struct ReleaseImportPreview {
    PreviewToken token;
    bool operator==(const ReleaseImportPreview&) const = default;
};

struct SetNodeFavorite {
    NodeId nodeId;
    bool favorite;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool operator==(const SetNodeFavorite&) const = default;
};

// 在确认窗口打开时冻结。命令外层还绑定 SDK 实例，禁止将单组确认替换为清空。
struct NodeRemovalConfirmation {
    std::optional<SubscriptionId> subscriptionId{};
    CatalogRevision catalogRevision{};
    RuntimeRevision runtimeRevision{};
    std::optional<RuntimeGeneration> generation{};
    std::optional<NodeId> selectedNodeId{};
    std::optional<NodeId> activeNodeId{};
    bool operator==(const NodeRemovalConfirmation&) const = default;
    [[nodiscard]] bool matches(std::optional<SubscriptionId> scope, CatalogRevision catalog,
                               RuntimeRevision runtime) const {
        return scope == subscriptionId && (!scope || scope->value > 1) && catalog.valid() &&
               runtime.valid() && catalogRevision == catalog && runtimeRevision == runtime &&
               (!generation || (generation->valid() && selectedNodeId)) &&
               (!selectedNodeId || selectedNodeId->valid()) &&
               (!activeNodeId || (generation && activeNodeId->valid()));
    }
};

struct ClearAllNodes {
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    NodeRemovalConfirmation confirmation{};
    bool operator==(const ClearAllNodes&) const = default;
};

// 手测只能引用已发布目录中的节点。方法和实际端点由执行方核实。
struct TestNodeLatency {
    std::vector<NodeId> nodeIds;
    BatchId batchId;
    CatalogRevision catalogRevision;
    bool operator==(const TestNodeLatency&) const = default;
};

struct RefreshNodeSubscription {
    SubscriptionId subscriptionId;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool operator==(const RefreshNodeSubscription&) const = default;
};

struct RefreshAllNodeSubscriptions {
    BatchId batchId;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool operator==(const RefreshAllNodeSubscriptions&) const = default;
};

struct RenameNodeSubscription {
    SubscriptionId subscriptionId;
    std::string displayName;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool operator==(const RenameNodeSubscription&) const = default;
};

struct DeleteNodeSubscription {
    SubscriptionId subscriptionId;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    NodeRemovalConfirmation confirmation{};
    bool operator==(const DeleteNodeSubscription&) const = default;
};

struct ReplaceNodeSubscriptionSource {
    SubscriptionId subscriptionId;
    PreviewToken previewToken;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool operator==(const ReplaceNodeSubscriptionSource&) const = default;
};

// 直接选择全局路由模式，场景绑定有独立的命令和版本检查。
struct SetRouteMode {
    RouteMode routeMode;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    std::optional<SceneId> sceneId{};
    bool operator==(const SetRouteMode&) const = default;
};

struct SetSceneRouteMode {
    SceneId sceneId;
    RouteMode routeMode;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool operator==(const SetSceneRouteMode&) const = default;
};

struct SetFallbackPolicy {
    bool fallbackEnabled{};
    // 开启时省略组 ID 仅授权当前目标所在组。关闭时撤销授权，不携带组。
    std::optional<GroupId> groupId;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    bool operator==(const SetFallbackPolicy&) const = default;
};

struct ClearActivityLogs {
    LogCategory logCategory;
    ClearToken clearToken;
    bool operator==(const ClearActivityLogs&) const = default;
};

struct ExportNodeList {
    WriteToken writeToken;
    CatalogRevision catalogRevision;
    bool operator==(const ExportNodeList&) const = default;
};

enum class UpdateTarget { Profiles, Subscriptions, RegionDatabase };
struct SetUpdateFrequency {
    UpdateTarget target;
    DesktopUpdateFrequency frequency;
    bool operator==(const SetUpdateFrequency&) const = default;
};

enum class PreferenceSwitch { VpnReminder, GentlePolicy, ExcludeRoute, LightMode };
struct SetPreferenceSwitch {
    PreferenceSwitch target;
    bool enabled;
    bool operator==(const SetPreferenceSwitch&) const = default;
};

// 每次只传一处修改，禁止用表单中的旧值整行覆盖其他设置。
struct UpdateDesktopPreferences {
    std::uint64_t expectedPreferenceRevision{};
    std::variant<DesktopLanguage, SetUpdateFrequency, SetPreferenceSwitch, DesktopLogRetention,
                 DesktopProbeMethod>
        change{};

    [[nodiscard]] bool valid() const noexcept {
        if (!expectedPreferenceRevision)
            return false;
        if (const auto* language = std::get_if<DesktopLanguage>(&change))
            return *language >= DesktopLanguage::Default && *language <= DesktopLanguage::English;
        if (const auto* setting = std::get_if<SetUpdateFrequency>(&change))
            return setting->target >= UpdateTarget::Profiles &&
                   setting->target <= UpdateTarget::RegionDatabase &&
                   validUpdateFrequency(setting->frequency);
        if (const auto* option = std::get_if<SetPreferenceSwitch>(&change))
            return option->target >= PreferenceSwitch::VpnReminder &&
                   option->target <= PreferenceSwitch::LightMode;
        if (const auto* retention = std::get_if<DesktopLogRetention>(&change))
            return validLogRetention(*retention);
        if (const auto* method = std::get_if<DesktopProbeMethod>(&change))
            return validProbeMethod(*method);
        return false;
    }
    bool operator==(const UpdateDesktopPreferences&) const = default;
};
using CommandPayload =
    std::variant<SetConnectionEnabled, SelectNode, CancelRequest, CommitImport,
                 ReleaseImportPreview, SetNodeFavorite, ClearAllNodes, TestNodeLatency,
                 RefreshNodeSubscription, RefreshAllNodeSubscriptions, RenameNodeSubscription,
                 DeleteNodeSubscription, ReplaceNodeSubscriptionSource, SetSceneRouteMode,
                 SetFallbackPolicy, ClearActivityLogs, ExportNodeList, UpdateDesktopPreferences,
                 RetryProxyRelease, ActivateRoutingProfile, SetDefaultRoutingProfile, SetRouteMode,
                 PauseConnection, ResumeConnection>;

struct DesktopCommand {
    SdkInstanceId sdkInstanceId;
    RequestId requestId;
    CommandPayload payload;
    ProtocolVersion protocolVersion{};

    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && sdkInstanceId.valid() && requestId.valid();
    }

    [[nodiscard]] bool isStop() const {
        auto connection = std::get_if<SetConnectionEnabled>(&payload);
        return (connection && !connection->enabled) ||
               std::holds_alternative<RetryProxyRelease>(payload);
    }

    // 只校验可由消息自身判断的条件。当前版本、能力和令牌归属由执行方复核。
    [[nodiscard]] bool validPayload() const {
        if (auto pause = std::get_if<PauseConnection>(&payload))
            return pause->runtimeGeneration.valid() && pause->durationSeconds == 300;
        if (auto resume = std::get_if<ResumeConnection>(&payload))
            return resume->pauseId != 0;
        if (std::holds_alternative<RetryProxyRelease>(payload))
            return true;
        if (auto cancel = std::get_if<CancelRequest>(&payload)) {
            return cancel->targetRequestId.valid() && cancel->targetRequestId != requestId;
        }
        if (auto release = std::get_if<ReleaseImportPreview>(&payload)) {
            return release->token.valid();
        }
        // 关闭同时撤销恢复意图，不能要求尚持有某个目标或匹配旧版本。
        if (auto connection = std::get_if<SetConnectionEnabled>(&payload)) {
            return !connection->enabled ||
                   (connection->nodeId && connection->nodeId->valid() &&
                    connection->catalogRevision && connection->catalogRevision->valid() &&
                    connection->runtimeRevision && connection->runtimeRevision->valid());
        }
        const auto versions = [](const auto& operation) {
            return operation.catalogRevision.valid() && operation.runtimeRevision.valid();
        };
        if (auto mode = std::get_if<SetRouteMode>(&payload))
            return versions(*mode) && (mode->sceneId ? validScene(*mode->sceneId) &&
                                                           mode->routeMode == RouteMode::scene
                                                     : concreteMode(mode->routeMode));
        if (auto change = std::get_if<SetDefaultRoutingProfile>(&payload))
            return change->profileId && versions(*change);
        if (auto profile = std::get_if<ActivateRoutingProfile>(&payload))
            return profile->profileId && versions(*profile);
        if (auto selection = std::get_if<SelectNode>(&payload)) {
            return selection->nodeId.valid() && versions(*selection);
        }
        if (auto favorite = std::get_if<SetNodeFavorite>(&payload)) {
            return favorite->nodeId.valid() && versions(*favorite);
        }
        if (auto commit = std::get_if<CommitImport>(&payload)) {
            // 高两位区分预览类别。订阅再区分新增 110 与改址 111，后者只允许专用命令核销。
            const auto kind = commit->token.value >> 62;
            return (commit->token.value >> 61) != 7 && commit->token.valid() && versions(*commit) &&
                   commit->demoList == (kind == 2) && commit->routingProfile == (kind == 1) &&
                   commit->subscription == (kind == 3);
        }
        if (auto clear = std::get_if<ClearAllNodes>(&payload)) {
            return clear->confirmation.matches({}, clear->catalogRevision, clear->runtimeRevision);
        }
        if (auto test = std::get_if<TestNodeLatency>(&payload)) {
            return test->batchId.valid() && test->catalogRevision.valid() &&
                   !test->nodeIds.empty() && std::ranges::all_of(test->nodeIds, &NodeId::valid);
        }
        if (auto refresh = std::get_if<RefreshNodeSubscription>(&payload)) {
            return refresh->subscriptionId.valid() && versions(*refresh);
        }
        if (auto batch = std::get_if<RefreshAllNodeSubscriptions>(&payload)) {
            return batch->batchId.valid() && versions(*batch);
        }
        if (auto rename = std::get_if<RenameNodeSubscription>(&payload)) {
            return rename->subscriptionId.value > 1 && versions(*rename) &&
                   rename->displayName.size() <= 128 &&
                   rename->displayName.find("://") == std::string::npos &&
                   rename->displayName.find_first_not_of(" \t\r\n\v\f") != std::string::npos &&
                   !std::ranges::any_of(rename->displayName,
                                        [](unsigned char ch) { return ch < 0x20 || ch == 0x7f; });
        }
        if (auto remove = std::get_if<DeleteNodeSubscription>(&payload)) {
            return remove->confirmation.matches(remove->subscriptionId, remove->catalogRevision,
                                                remove->runtimeRevision);
        }
        if (auto replace = std::get_if<ReplaceNodeSubscriptionSource>(&payload)) {
            return replace->subscriptionId.value > 1 && (replace->previewToken.value >> 61) == 7 &&
                   versions(*replace);
        }
        if (auto scene = std::get_if<SetSceneRouteMode>(&payload)) {
            const auto id = scene->sceneId;
            const auto mode = scene->routeMode;
            return versions(*scene) && validScene(id) && concreteMode(mode);
        }
        if (auto policy = std::get_if<SetFallbackPolicy>(&payload)) {
            return versions(*policy) &&
                   (!policy->groupId || (policy->fallbackEnabled && policy->groupId->valid()));
        }
        if (auto logs = std::get_if<ClearActivityLogs>(&payload)) {
            return logs->clearToken.valid() && (logs->logCategory == LogCategory::proxy ||
                                                logs->logCategory == LogCategory::dns);
        }
        if (auto change = std::get_if<UpdateDesktopPreferences>(&payload)) {
            return change->valid();
        }
        if (auto list = std::get_if<ExportNodeList>(&payload)) {
            return list->writeToken.valid() && list->catalogRevision.valid();
        }
        return false;
    }
};

struct CommandReceipt {
    SdkInstanceId sdkInstanceId;
    RequestId requestId;
    std::optional<PublicError> error{};
    ProtocolVersion protocolVersion{};

    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && sdkInstanceId.valid() && requestId.valid() &&
               (!error || (error->valid() && error->requestId == requestId));
    }

    [[nodiscard]] bool accepted() const { return validEnvelope() && !error; }
};

class DesktopCommands {
public:
    virtual ~DesktopCommands() = default;
    // 回执只交付一次。正常异步，通知额度耗尽时可同步交付拒绝或既有回执。
    // 调用前建立关联。拒绝无后续终态，已受理的结果按原标识查询。
    virtual void submitCommand(DesktopCommand command,
                               std::function<void(CommandReceipt)> receive) = 0;
};

} // namespace nuclearboat::contract
