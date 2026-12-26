// M15 · 串行授权选择与目录写入。在线换线先验证出口，再条件保存。验证 U15、I6-2。
// 验证　tests/sdk/application/connection-session/connection-session.unit-tests.cpp、B07
#include "offline-catalog.hpp"

#include "demo-node-fields.hpp"
#include "demo-node-list.hpp"
#include "export-node-list.hpp"
#include "manual-catalog.hpp"
#include "ports/import-source-port.hpp"
#include "proxy-catalog.hpp"
#include "read-remote-source.hpp"
#include "subscription-nodes.hpp"

#include <algorithm>
#include <chrono>
#include <limits>
#include <utility>

namespace nuclearboat::sdk::application {

using foundation::ErrorCode;
using Clock = std::chrono::steady_clock;

namespace {
std::optional<std::string_view> rulesFor(const LocalCatalog& catalog, std::uint64_t id) {
    if (id == 1)
        return domain::builtinRoutingRules;
    const auto found = std::ranges::find(catalog.profiles, id, &LocalRoutingProfile::id);
    if (found == catalog.profiles.end())
        return {};
    return found->rules;
}

bool matchesRouting(const OnlineReloadFacts& facts, const ManagedRoutePlan& plan) {
    if (facts.routeMode != plan.routeMode ||
        facts.ruleMode != (plan.routeMode == ControlMode::Rule) ||
        (!facts.localControlVerified &&
         facts.probeNodeId != (facts.probeAction == "PROXY" ? plan.selectorId() : 0)) ||
        facts.activeProfileId != plan.activeProfileId || facts.routingRules != plan.routingRules)
        return false;
    auto rules = std::string_view{plan.routingRules};
    if (rules.ends_with('\n'))
        rules.remove_suffix(1);
    if (rules.ends_with('\r'))
        rules.remove_suffix(1);
    if (facts.finalMatchSelectsGroup != rules.ends_with("MATCH,PROXY"))
        return false;
    if (facts.localControlVerified)
        return !facts.requestSucceeded && facts.probeAction.empty() && !facts.proxyHits &&
               !facts.probeNodeId && !facts.probeRuleLine;
    // 全局代理绕过规则，但仍须核对已加载的规则和末条，避免返回配置时切到另一份文件。
    if (plan.routeMode == ControlMode::Global)
        return facts.probeRuleLine == 0 && facts.probeAction == "PROXY";
    if (plan.routeMode == ControlMode::Direct)
        return facts.probeRuleLine == 0 && facts.probeAction == "DIRECT" && facts.proxyHits == 0;
    if (plan.routeMode != ControlMode::Rule)
        return false;
    const auto decision = domain::evaluateProfile(plan.routingRules, routingProbeDomain);
    if (!decision || decision->line != facts.probeRuleLine)
        return false;
    switch (decision->action) {
    case domain::RuleAction::proxy:
        return facts.probeAction == "PROXY";
    case domain::RuleAction::direct:
        return facts.probeAction == "DIRECT";
    case domain::RuleAction::reject:
        return facts.probeAction == "REJECT";
    }
    return false;
}

bool matchesReload(const OnlineReloadFacts& facts, const ManagedRoutePlan& plan) {
    const auto& binding = facts.binding;
    const bool localBinding = !binding.leaseId && !binding.watchId && binding.generation &&
                              binding.controlPort != binding.httpPort;
    if (!(facts.localControlVerified ? localBinding : binding.valid()) ||
        facts.binding.controlPort < 1024 || facts.binding.httpPort < 1024 || !facts.loopbackOwned ||
        !facts.held || facts.stopped || !facts.rejectFirst || !facts.globalSelectsGroup ||
        (!facts.requestSucceeded && !facts.localControlVerified) || !matchesRouting(facts, plan) ||
        facts.catalogRevision != plan.catalogRevision ||
        facts.runtimeRevision != plan.runtimeRevision ||
        facts.builtinRevision != plan.builtinRevision || facts.selectedId != plan.selectedId ||
        facts.activeNodeId != (plan.routeMode == ControlMode::Direct ? 0 : plan.selectorId()) ||
        facts.memberIds.size() != plan.members.size())
        return false;
    for (std::size_t i = 0; i < plan.members.size(); ++i)
        if (facts.memberIds[i] != plan.members[i].id)
            return false;
    return true;
}

std::optional<std::uint64_t> utcSeconds() {
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
    if (seconds <= 0 || static_cast<std::uint64_t>(seconds) > maxProfileUpdatedAtUtc)
        return {};
    return static_cast<std::uint64_t>(seconds);
}

ErrorCode readError(ReadFailure failure) noexcept {
    switch (failure) {
    case ReadFailure::Cancelled:
        return ErrorCode::Cancelled;
    case ReadFailure::Expired:
        return ErrorCode::RequestExpired;
    case ReadFailure::Unavailable:
        return ErrorCode::Unavailable;
    case ReadFailure::Unsupported:
        return ErrorCode::Unsupported;
    case ReadFailure::Unauthorized:
    case ReadFailure::TooLarge:
    case ReadFailure::InvalidInput:
        return ErrorCode::InvalidInput;
    }
    return ErrorCode::Internal;
}

ErrorCode readError(RemoteReadFailure failure) noexcept {
    switch (failure) {
    case RemoteReadFailure::Cancelled:
        return ErrorCode::Cancelled;
    case RemoteReadFailure::Expired:
        return ErrorCode::RequestExpired;
    case RemoteReadFailure::Unavailable:
        return ErrorCode::Unavailable;
    case RemoteReadFailure::Unauthorized:
    case RemoteReadFailure::TooLarge:
    case RemoteReadFailure::InvalidInput:
        return ErrorCode::InvalidInput;
    }
    return ErrorCode::Internal;
}
} // namespace

OfflineCatalog::OfflineCatalog(std::unique_ptr<LocalCatalogStore> store,
                               std::shared_ptr<LocalFileReader> files,
                               std::shared_ptr<NodeListExportWriter> exporter,
                               std::shared_ptr<RemoteSourceReader> remote,
                               OnlineSelectionPort* selection, OnlineReloadPort* reload)
    : catalog_(std::make_unique<ManualCatalog>(std::move(store))), files_(std::move(files)),
      exporter_(std::move(exporter)), remote_(std::move(remote)), selection_(selection),
      reload_(reload) {
}

OfflineCatalog::~OfflineCatalog() = default;

RemoteReadResult OfflineCatalog::readRemote(const RemoteSource& source,
                                            std::stop_token stop) const noexcept {
    if (!remote_)
        return RemoteReadFailure::Unavailable;
    return readRemoteSource(*remote_, source, stop);
}

OfflineSnapshot OfflineCatalog::snapshot() const {
    const auto& catalog = catalog_->current();
    OfflineSnapshot result{
        catalog.versions.catalogRevision, catalog.versions.runtimeRevision, {}, catalog.selected};
    result.activeProfileId = catalog.activeProfileId;
    result.defaultProfileId = catalog.defaultProfileId;
    result.routeMode = catalog.routeMode;
    result.selectedScene = catalog.selectedScene;
    result.sceneModes = catalog.sceneModes;
    result.fallbackEnabled = catalog.fallbackEnabled;
    result.fallbackGroupId = catalog.fallbackGroupId;
    result.nodes.reserve(catalog.nodes.size());
    for (const auto& node : catalog.nodes) {
        result.nodes.push_back({node.id, node.name, node.favorite, node.vless,
                                node.passwordProtocol, node.subscriptionId});
    }
    result.subscriptions.reserve(catalog.subscriptions.size());
    for (const auto& group : catalog.subscriptions)
        result.subscriptions.push_back({group.id, group.name, group.updatedAtUtc});
    result.profiles.reserve(catalog.profiles.size() + 1);
    result.profiles.push_back(
        {1, std::string{domain::builtinProfileName}, 0, domain::builtinRoutingRules.size()});
    for (const auto& profile : catalog.profiles)
        result.profiles.push_back(
            {profile.id, profile.name, profile.updatedAtUtc, profile.rules.size()});
    return result;
}

OfflineResult OfflineCatalog::load() {
    if (awaitingVerification())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->load()) {
        return *error;
    }
    demo_.clearPreviews();
    return snapshot();
}

domain::RoutingReferences OfflineCatalog::routing() const {
    auto references = routing_;
    if (catalog_->loaded() && catalog_->current().activeProfileId != 1)
        references.enabledId = std::to_string(catalog_->current().activeProfileId);
    if (catalog_->loaded() && catalog_->current().defaultProfileId != 1)
        references.defaultId = std::to_string(catalog_->current().defaultProfileId);
    return references;
}

std::variant<std::string, ErrorCode>
OfflineCatalog::profileRules(std::uint64_t profileId, std::uint64_t catalogRevision) const {
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (!catalog_->loaded())
        return ErrorCode::Unavailable;
    const auto& current = catalog_->current();
    if (catalogRevision != current.versions.catalogRevision)
        return ErrorCode::StaleCatalog;
    const auto rules = rulesFor(current, profileId);
    if (!rules)
        return ErrorCode::InvalidInput;
    return std::string{*rules};
}

std::variant<LocalRoutePrediction, ErrorCode>
OfflineCatalog::predictDomainRoute(std::uint64_t profileId, CatalogVersions expected,
                                   std::string_view destination) const {
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected))
        return *error;
    const auto& state = catalog_->current();
    if (!profileId || state.activeProfileId != profileId)
        return ErrorCode::Conflict;
    const auto rules = rulesFor(state, profileId);
    if (!rules)
        return ErrorCode::InvalidInput;
    // 查找和覆盖共用同一份已确认配置。未识别的目标没有可复测主机。
    auto host = domain::routingHost(destination);
    if (!host)
        return LocalRoutePrediction{state.routeMode};
    const auto decision = domain::evaluateProfile(*rules, *host);
    if (!decision)
        return LocalRoutePrediction{state.routeMode};
    const auto mode = state.routeMode == ControlMode::Direct   ? domain::RouteOverride::direct
                      : state.routeMode == ControlMode::Global ? domain::RouteOverride::proxy
                                                               : domain::RouteOverride::profile;
    const auto effective = domain::effectiveRoute(decision->action, mode);
    if (!effective)
        return ErrorCode::Internal;
    const auto action = [](domain::RuleAction value) {
        switch (value) {
        case domain::RuleAction::direct:
            return LocalRouteAction::direct;
        case domain::RuleAction::proxy:
            return LocalRouteAction::proxy;
        case domain::RuleAction::reject:
            return LocalRouteAction::reject;
        }
        return LocalRouteAction::unknown;
    };
    return LocalRoutePrediction{state.routeMode, decision->line, action(decision->action),
                                action(*effective), std::move(*host)};
}

OfflineResult OfflineCatalog::setDefaultProfile(std::uint64_t profileId, CatalogVersions expected) {
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected))
        return *error;
    const auto& current = catalog_->current();
    if (current.defaultProfileId == profileId)
        return ErrorCode::Conflict;
    if (!rulesFor(current, profileId))
        return ErrorCode::InvalidInput;
    auto candidate = current;
    candidate.defaultProfileId = profileId;
    return authorize(std::move(candidate));
}

OfflineResult OfflineCatalog::setRouteMode(ControlMode mode, CatalogVersions expected,
                                           std::uint64_t generation, std::stop_token stop,
                                           std::stop_token cancel,
                                           std::optional<std::size_t> scene) {
    if (!validControlMode(mode) ||
        (scene && !domain::validSceneMapping(*scene, static_cast<unsigned>(mode))))
        return ErrorCode::InvalidInput;
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected))
        return *error;
    const auto& current = catalog_->current();
    if (scene && current.sceneModes[*scene] != mode)
        return ErrorCode::InvalidInput;
    if (current.routeMode == mode && current.selectedScene == scene)
        return ErrorCode::Conflict;
    auto candidate = current;
    candidate.routeMode = mode;
    candidate.selectedScene = scene;
    return applyRouteChoice(std::move(candidate), generation, stop, cancel);
}

OfflineResult OfflineCatalog::setSceneRouteMode(std::size_t scene, ControlMode mode,
                                                CatalogVersions expected, std::uint64_t generation,
                                                std::stop_token stop, std::stop_token cancel) {
    if (!domain::validSceneMapping(scene, static_cast<unsigned>(mode)))
        return ErrorCode::InvalidInput;
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected))
        return *error;
    auto candidate = catalog_->current();
    if (candidate.sceneModes[scene] == mode)
        return ErrorCode::Conflict;
    candidate.sceneModes[scene] = mode;
    if (candidate.selectedScene == scene)
        candidate.routeMode = mode;
    return applyRouteChoice(std::move(candidate), generation, stop, cancel);
}

OfflineResult OfflineCatalog::setFallbackPolicy(bool enabled, std::optional<std::uint64_t> group,
                                                CatalogVersions expected, std::uint64_t generation,
                                                std::stop_token stop, std::stop_token cancel) {
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected))
        return *error;
    auto candidate = catalog_->current();
    candidate.fallbackEnabled = enabled;
    candidate.fallbackGroupId = group;
    if (!validFallbackScope(candidate))
        return ErrorCode::InvalidInput;
    if (!fallbackPolicyChanged(catalog_->current(), candidate))
        return ErrorCode::Conflict;
    return applyRouteChoice(std::move(candidate), generation, stop, cancel);
}

OfflineResult OfflineCatalog::applyRouteChoice(LocalCatalog candidate, std::uint64_t generation,
                                               std::stop_token stop, std::stop_token cancel) {
    if (candidate.versions.runtimeRevision == std::numeric_limits<std::int64_t>::max())
        return ErrorCode::Busy;
    if (stop.stop_requested() || cancel.stop_requested())
        return ErrorCode::Cancelled;
    if (!generation)
        return authorize(std::move(candidate));
    const auto& current = catalog_->current();
    if (candidate.routeMode != current.routeMode) {
        if (!reload_)
            return ErrorCode::Unsupported;
        return commitReload(std::move(candidate), generation, stop, cancel);
    }

    // 改回退授权和非当前映射都不重载。选入或退出同一生效模式时仍应独立核实在用出口。
    if (candidate.selectedScene != current.selectedScene) {
        if (!reload_)
            return ErrorCode::Unsupported;
        auto prepared = prepareRouting(candidate.versions, routing_.revision);
        if (const auto* error = std::get_if<ErrorCode>(&prepared))
            return *error;
        try {
            const auto facts = reload_->inspectReload(stop);
            if (stop.stop_requested() || cancel.stop_requested())
                return ErrorCode::Cancelled;
            auto& plan = std::get<ManagedRoutePlan>(prepared);
            if (!matchLoadedPlan(plan, facts, generation))
                return ErrorCode::StaleRuntime;
            loadedPlan_ =
                LoadedPlan{generation, plan.runtimeRevision, facts.binding,
                           plan.routeMode == ControlMode::Direct ? std::optional{plan.selectedId}
                                                                 : std::nullopt};
        } catch (...) {
            return stop.stop_requested() || cancel.stop_requested() ? ErrorCode::Cancelled
                                                                    : ErrorCode::Unavailable;
        }
    } else if (!loadedPlan_ || loadedPlan_->generation != generation) {
        loadedPlan_ = LoadedPlan{generation, current.versions.runtimeRevision};
    }
    return authorize(std::move(candidate));
}

OfflineResult OfflineCatalog::activateProfile(std::uint64_t profileId, CatalogVersions expected,
                                              std::uint64_t generation, std::stop_token stop,
                                              std::stop_token cancel) {
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected))
        return *error;
    const auto& current = catalog_->current();
    if (current.activeProfileId == profileId)
        return ErrorCode::Conflict;
    if (!rulesFor(current, profileId))
        return ErrorCode::InvalidInput;
    if (expected.runtimeRevision == std::numeric_limits<std::int64_t>::max())
        return ErrorCode::Busy;
    if (generation && !reload_)
        return ErrorCode::Unsupported;
    auto candidate = current;
    candidate.activeProfileId = profileId;
    if (stop.stop_requested() || cancel.stop_requested())
        return ErrorCode::Cancelled;
    if (generation)
        return commitReload(std::move(candidate), generation, stop, cancel);
    return authorize(std::move(candidate));
}

std::variant<ExportReceipt, ErrorCode> OfflineCatalog::exportNodes(AuthorizedExport target,
                                                                   std::uint64_t revision,
                                                                   std::stop_token stop) const {
    if (!exporter_)
        return ErrorCode::Unsupported;
    if (!settled() || !catalog_->loaded())
        return ErrorCode::Unavailable;
    const auto& catalog = catalog_->current();
    if (catalog.versions.catalogRevision != revision)
        return ErrorCode::StaleCatalog;
    std::vector<PublicExportNode> nodes;
    nodes.reserve(catalog.nodes.size());
    for (const auto& node : catalog.nodes) {
        const std::string protocol =
            node.vless ? "VLESS" : passwordProtocolName(node.passwordProtocol);
        // 以回读时可见的名称判断端点，避免首尾 Unicode 空格绕过检查。普通备注仍按原文导出。
        const auto local = domain::localDemoNode({node.name, protocol, "Local"});
        const auto port = ":" + std::to_string(node.port);
        const bool useDefault = !local || local->name == node.host ||
                                local->name == node.host + port ||
                                local->name == "[" + node.host + "]" + port;
        std::string group = "Local";
        if (node.subscriptionId) {
            const auto found = std::ranges::find(catalog.subscriptions, node.subscriptionId,
                                                 &LocalSubscription::id);
            if (found == catalog.subscriptions.end())
                return ErrorCode::Unavailable;
            group = found->name;
        }
        nodes.push_back({useDefault ? protocol + " #" + std::to_string(node.id) : node.name,
                         protocol, std::move(group)});
    }
    return exportNodeList(*exporter_, target, nodes, stop);
}

std::variant<OfflineNodeDetails, ErrorCode> OfflineCatalog::details(std::uint64_t revision,
                                                                    std::uint64_t nodeId) const {
    if (!settled())
        return ErrorCode::Unconfirmed;
    auto result = catalog_->details(revision, nodeId);
    if (auto* value = std::get_if<ManualNodeDetails>(&result))
        return OfflineNodeDetails{value->revision,
                                  {value->id, std::move(value->name), value->favorite, value->vless,
                                   value->passwordProtocol, value->subscriptionId},
                                  value->udpForwarding,
                                  value->tcpFastOpen,
                                  std::move(value->host),
                                  value->port,
                                  value->authenticated,
                                  std::move(value->certificateName)};
    return std::get<ErrorCode>(result);
}

namespace {
// 正常启动、手动追加和订阅追加沿用相同的成员映射。订阅来源不进入运行计划。
std::variant<ManagedRoutePlan, ErrorCode> compileRouting(const LocalCatalog& current,
                                                         std::uint64_t catalogRevision,
                                                         std::uint64_t ruleRevision) {
    if (!current.selected)
        return ErrorCode::Unavailable;
    ManagedRoutePlan plan{
        catalogRevision, current.versions.runtimeRevision, ruleRevision, *current.selected, {}};
    const auto rules = rulesFor(current, current.activeProfileId);
    if (!rules || !domain::parseRoutingRules(*rules))
        return ErrorCode::InvalidInput;
    plan.activeProfileId = current.activeProfileId;
    plan.routingRules = *rules;
    plan.routeMode = current.routeMode;
    plan.members.reserve(current.nodes.size());
    for (const auto& node : current.nodes) {
        // 保留旧记录以便逐项编辑。计划会载入整个目录，不能在编译时悄悄移除选项。
        if (node.vless && node.vless->xudp)
            return ErrorCode::Unsupported;
        if (node.authentication.size() > maxProtectedBytes)
            return ErrorCode::InvalidInput;
        plan.members.push_back({node.id, node.host, node.port, node.authentication});
        plan.members.back().certificateName = node.certificateName;
        plan.members.back().passwordTcpFastOpen = node.passwordTcpFastOpen;
        switch (node.passwordProtocol) {
        case LocalPasswordProtocol::Http:
            break;
        case LocalPasswordProtocol::Socks5:
            plan.members.back().passwordProtocol = ManagedPasswordProtocol::Socks5;
            break;
        case LocalPasswordProtocol::ShadowsocksAes128Gcm:
            plan.members.back().passwordProtocol = ManagedPasswordProtocol::ShadowsocksAes128Gcm;
            break;
        case LocalPasswordProtocol::TrojanTls:
            plan.members.back().passwordProtocol = ManagedPasswordProtocol::TrojanTls;
            break;
        default:
            return ErrorCode::Unsupported;
        }
        if (node.vless)
            plan.members.back().vless =
                ManagedVlessOptions{node.vless->tls, node.vless->vision, node.vless->multiplex,
                                    node.vless->tcpFastOpen, node.vless->xudp};
    }
    return plan;
}
} // namespace

std::variant<ManagedRoutePlan, ErrorCode>
OfflineCatalog::prepareRouting(CatalogVersions expected, std::uint64_t ruleRevision) const {
    if (awaitingVerification())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected))
        return *error;
    const auto& current = catalog_->current();
    if (ruleRevision != routing_.revision ||
        (current.activeProfileId == 1 &&
         domain::builtinFinalRoute(routing_, ruleRevision) != domain::FinalRoute::SelectedProxy))
        return ErrorCode::StaleRuntime;
    return compileRouting(current, expected.catalogRevision, ruleRevision);
}

PreviewResult OfflineCatalog::preview(std::string host, int port, std::string remark,
                                      std::string_view username, std::string_view password,
                                      std::optional<LocalNodeEdit> edit,
                                      std::optional<LocalVlessOptions> vless,
                                      LocalPasswordProtocol passwordProtocol,
                                      std::string certificateName, bool passwordTcpFastOpen,
                                      std::uint64_t onlineGeneration) {
    if (awaitingVerification())
        return ErrorCode::Unconfirmed;
    if (onlineGeneration && !reload_)
        return ErrorCode::Unsupported;
    auto result = catalog_->preview(
        std::move(host), port, std::move(remark), Clock::now(), username, password, edit, vless,
        passwordProtocol, std::move(certificateName), passwordTcpFastOpen, onlineGeneration);
    if (auto* preview = std::get_if<ManualPreview>(&result)) {
        return HttpPreview{preview->token, std::move(preview->name)};
    }
    return std::get<ErrorCode>(result);
}

PreviewResult OfflineCatalog::previewProfile(std::string name, std::string rules) {
    if (awaitingVerification())
        return ErrorCode::Unconfirmed;
    auto result = catalog_->previewProfile(std::move(name), std::move(rules), Clock::now());
    if (auto* preview = std::get_if<ManualPreview>(&result))
        return HttpPreview{preview->token, std::move(preview->name), preview->ruleCount,
                           preview->sizeBytes};
    return std::get<ErrorCode>(result);
}

PreviewResult OfflineCatalog::previewProfileFile(std::uint64_t fileToken, std::uint64_t instance,
                                                 std::stop_token stop) {
    if (!files_)
        return ErrorCode::Unsupported;
    auto input = readImportProfileFile(
        *files_, {{fileToken}, instance, ImportFilePurpose::RoutingProfile}, stop);
    if (auto* failure = std::get_if<ReadFailure>(&input))
        return readError(*failure);
    auto& file = std::get<ProfileFileContent>(input);
    return previewReadProfile(std::move(file.name), std::move(file.rules), stop);
}

PreviewResult OfflineCatalog::previewRemoteProfile(std::string name, const RemoteSource& source,
                                                   std::stop_token stop) {
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    if (awaitingVerification())
        return ErrorCode::Unconfirmed;
    auto checked = catalog_->checkProfileName(name, Clock::now());
    if (const auto* error = std::get_if<ErrorCode>(&checked))
        return *error;
    const auto expected = catalog_->current().versions;
    // 远程地址与请求头仅在本次读取使用，名称必须来自用户输入。
    auto input = readRemote(source, stop);
    if (const auto* failure = std::get_if<RemoteReadFailure>(&input))
        return readError(*failure);
    if (auto error = catalog_->check(expected))
        return *error;
    return previewReadProfile(std::move(std::get<std::string>(checked)),
                              std::move(std::get<std::string>(input)), stop);
}

PreviewResult OfflineCatalog::previewSubscription(std::string name, RemoteSource source,
                                                  std::string filter, std::uint32_t limit,
                                                  std::stop_token stop,
                                                  std::uint64_t onlineGeneration) {
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (!catalog_->loaded())
        return ErrorCode::Unavailable;
    if (onlineGeneration && !canSubscribeOnline())
        return ErrorCode::Unsupported;
    if (onlineGeneration && !catalog_->current().selected)
        return ErrorCode::StaleRuntime;
    if (!domain::validSubscriptionOptions(name, filter, limit) || !validRemoteSource(source))
        return ErrorCode::InvalidInput;
    if (auto error = catalog_->checkSubscription(name, Clock::now()))
        return *error;
    // 读取不能为旧目录生成新候选。保存期望值副本，返回后重新核对两项版本。
    const auto expected = catalog_->current().versions;
    auto input = readRemote(source, stop);
    if (const auto* failure = std::get_if<RemoteReadFailure>(&input))
        return readError(*failure);
    if (auto error = catalog_->check(expected))
        return *error;
    auto result = catalog_->previewSubscription(
        std::move(name), std::move(source), std::move(std::get<std::string>(input)),
        std::move(filter), limit, Clock::now(), stop, onlineGeneration);
    auto* preview = std::get_if<ManualPreview>(&result);
    if (stop.stop_requested()) {
        if (preview)
            (void)catalog_->discard(preview->token, Clock::now());
        return ErrorCode::Cancelled;
    }
    if (!preview)
        return std::get<ErrorCode>(result);
    return HttpPreview{preview->token, std::move(preview->name), 0, 0, preview->nodeCount};
}

PreviewResult OfflineCatalog::previewReadProfile(std::string name, std::string rules,
                                                 std::stop_token stop) {
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    auto result = previewProfile(std::move(name), std::move(rules));
    if (stop.stop_requested()) {
        if (auto* preview = std::get_if<HttpPreview>(&result))
            (void)discard(preview->token);
        return ErrorCode::Cancelled;
    }
    return result;
}

std::variant<DemoPlan, ErrorCode> OfflineCatalog::previewDemoNodeList(std::uint64_t fileToken,
                                                                      std::uint64_t instance,
                                                                      std::stop_token stop,
                                                                      DemoPolicy policy) {
    if (!files_)
        return ErrorCode::Unsupported;
    auto input =
        readImportFile(*files_, {{fileToken}, instance, ImportFilePurpose::NodeList}, stop);
    if (auto* failure = std::get_if<ReadFailure>(&input))
        return readError(*failure);
    return prepareDemoList(parseDemoNodeList(std::get<std::string>(input)), policy, stop);
}

std::variant<DemoPlan, ErrorCode> OfflineCatalog::previewDemoSample(DemoPolicy policy,
                                                                    std::stop_token stop) {
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    return prepareDemoList(demoListSample(), policy, stop);
}

std::variant<DemoPlan, ErrorCode> OfflineCatalog::prepareDemoList(std::optional<DemoNodeList> nodes,
                                                                  DemoPolicy policy,
                                                                  std::stop_token stop) {
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    if (!settled() || !catalog_->loaded())
        return ErrorCode::Unavailable;
    if (!nodes)
        return ErrorCode::InvalidInput;
    auto plan = demo_.preview(std::move(*nodes), policy, Clock::now());
    if (!plan)
        return ErrorCode::InvalidInput;
    if (stop.stop_requested()) {
        (void)demo_.discard(plan->token, Clock::now());
        return ErrorCode::Cancelled;
    }
    return *plan;
}

std::optional<ErrorCode> OfflineCatalog::commitDemoNodeList(std::uint64_t token,
                                                            CatalogVersions expected) {
    if ((token >> 62) != 2)
        return ErrorCode::InvalidInput;
    const auto error =
        settled() ? catalog_->check(expected) : std::optional{ErrorCode::Unavailable};
    if (error) {
        (void)demo_.discard(token, Clock::now());
        return error;
    }
    // 真实版本只用于拒绝过期操作。隔离目录另行检查自身版本和候选有效期。
    if (!demo_.commit(token, Clock::now()))
        return ErrorCode::StaleCatalog;
    return {};
}

bool OfflineCatalog::discard(std::uint64_t token) {
    if ((token >> 62) == 2)
        return demo_.discard(token, Clock::now());
    return catalog_->discard(token, Clock::now());
}

void OfflineCatalog::discardPreviews() noexcept {
    demo_.clearPreviews();
    catalog_->discardPreviews();
}

OfflineResult OfflineCatalog::authorize(LocalCatalog candidate) {
    const auto before = candidate.versions;
    if (auto error = catalog_->save(std::move(candidate))) {
        return *error;
    }
    // 演示预览只对创建时的真实双版本有效，不能用更新后的版本重新包装旧令牌。
    if (catalog_->current().versions != before)
        demo_.clearPreviews();
    return snapshot();
}

OfflineResult OfflineCatalog::commit(std::uint64_t token, CatalogVersions expected) {
    if (token >> 62)
        return ErrorCode::InvalidInput;
    if (awaitingVerification())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected)) {
        return *error;
    }
    auto node = catalog_->redeem(token, Clock::now());
    if (!node) {
        return ErrorCode::StaleCatalog;
    }
    auto candidate = catalog_->current();
    // 批量追加后节点 ID 可能超过目录版本。先查真实身份，避免把编辑误作新增。
    auto slot = std::ranges::find(candidate.nodes, node->id, &LocalNode::id);
    if (slot == candidate.nodes.end()) {
        if (candidate.nodes.empty())
            candidate.selected = node->id;
        candidate.nodes.push_back(std::move(*node));
    } else {
        *slot = std::move(*node);
    }
    return authorize(std::move(candidate));
}

OfflineResult OfflineCatalog::commitOnline(std::uint64_t token, CatalogVersions expected,
                                           std::uint64_t generation, std::stop_token stop) {
    if (!reload_)
        return ErrorCode::Unsupported;
    if (!token || token >> 62)
        return ErrorCode::InvalidInput;
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected)) {
        (void)catalog_->discard(token, Clock::now());
        return *error;
    }
    auto redeemed = catalog_->redeemOnlineHttp(token, Clock::now(), generation);
    if (const auto* error = std::get_if<ErrorCode>(&redeemed))
        return *error;
    auto candidate = catalog_->current();
    candidate.nodes.push_back(std::get<LocalNode>(std::move(redeemed)));
    return commitReload(std::move(candidate), generation, stop);
}

OfflineResult OfflineCatalog::commitSubscriptionOnline(std::uint64_t token,
                                                       CatalogVersions expected,
                                                       std::uint64_t generation,
                                                       std::stop_token stop,
                                                       std::stop_token cancel) {
    if (!canSubscribeOnline())
        return ErrorCode::Unsupported;
    if ((token >> 61) != 6)
        return ErrorCode::InvalidInput;
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected)) {
        (void)catalog_->discard(token, Clock::now());
        return *error;
    }
    if (!generation || stop.stop_requested() || cancel.stop_requested()) {
        (void)catalog_->discard(token, Clock::now());
        return generation ? ErrorCode::Cancelled : ErrorCode::StaleRuntime;
    }
    // 首次订阅时间只生成一次。发布恢复必须复用已提交值，不能重新下载或重取时间。
    auto redeemed =
        catalog_->redeemSubscription(token, Clock::now(), utcSeconds().value_or(0), generation);
    if (const auto* error = std::get_if<ErrorCode>(&redeemed))
        return *error;
    return commitReload(std::get<LocalCatalog>(std::move(redeemed)), generation, stop, cancel);
}

PreviewResult OfflineCatalog::previewReplacement(std::uint64_t subscriptionId, std::string url,
                                                 CatalogVersions expected, std::stop_token stop,
                                                 std::uint64_t generation) {
    if (!remote_ || (generation && !reload_))
        return ErrorCode::Unsupported;
    if (!settled())
        return ErrorCode::Unconfirmed;
    auto result = catalog_->previewReplacement(subscriptionId, url, expected, *remote_,
                                               Clock::now(), stop, generation);
    auto* preview = std::get_if<ManualPreview>(&result);
    if (stop.stop_requested()) {
        if (preview)
            (void)catalog_->discard(preview->token, Clock::now());
        return ErrorCode::Cancelled;
    }
    if (!preview)
        return std::get<ErrorCode>(result);
    return HttpPreview{preview->token, std::move(preview->name), 0, 0, preview->nodeCount};
}

OfflineResult OfflineCatalog::replaceSubscription(std::uint64_t subscriptionId, std::uint64_t token,
                                                  CatalogVersions expected,
                                                  std::uint64_t generation, std::stop_token stop,
                                                  std::stop_token cancel) {
    if ((token >> 61) != 7)
        return ErrorCode::InvalidInput;
    if (stop.stop_requested() || cancel.stop_requested() || !settled() || !remote_ ||
        (generation && !reload_)) {
        (void)catalog_->discard(token, Clock::now());
        if (stop.stop_requested() || cancel.stop_requested())
            return ErrorCode::Cancelled;
        return settled() ? ErrorCode::Unsupported : ErrorCode::Unconfirmed;
    }
    auto prepared =
        catalog_->redeemReplacement(subscriptionId, token, expected, generation, Clock::now());
    if (const auto* error = std::get_if<ErrorCode>(&prepared))
        return *error;
    return commitRefresh(std::get<LocalCatalog>(std::move(prepared)), subscriptionId, generation,
                         stop, cancel, true);
}

OfflineResult OfflineCatalog::refreshSubscription(std::uint64_t subscriptionId,
                                                  CatalogVersions expected,
                                                  std::uint64_t generation, std::stop_token stop,
                                                  std::stop_token cancel) {
    if (!remote_ || (generation && !reload_))
        return ErrorCode::Unsupported;
    if (!settled())
        return ErrorCode::Unconfirmed;
    std::stop_source interrupted;
    const auto interrupt = [&] { interrupted.request_stop(); };
    std::stop_callback stopping(stop, interrupt);
    std::stop_callback cancelling(cancel, interrupt);
    auto prepared =
        catalog_->prepareRefresh(subscriptionId, expected, *remote_, interrupted.get_token());
    if (interrupted.stop_requested())
        return ErrorCode::Cancelled;
    if (const auto* error = std::get_if<ErrorCode>(&prepared))
        return *error;
    return commitRefresh(std::get<LocalCatalog>(std::move(prepared)), subscriptionId, generation,
                         stop, cancel, false);
}

OfflineResult OfflineCatalog::commitRefresh(LocalCatalog candidate, std::uint64_t subscriptionId,
                                            std::uint64_t generation, std::stop_token stop,
                                            std::stop_token cancel, bool replaceSource) {
    auto& group =
        *std::ranges::find(candidate.subscriptions, subscriptionId, &LocalSubscription::id);
    const auto now = utcSeconds();
    if (!now)
        return ErrorCode::Unavailable;
    // 同秒内的成功刷新仍须产生可核对的独立时间，失败和核查不得再取时间。
    group.updatedAtUtc = std::max(*now, group.updatedAtUtc + 1);
    if (generation)
        return commitReload(std::move(candidate), generation, stop, cancel, subscriptionId,
                            replaceSource);
    if (stop.stop_requested() || cancel.stop_requested())
        return ErrorCode::Cancelled;
    if (auto error = catalog_->saveRefresh(subscriptionId, std::move(candidate), replaceSource))
        return *error;
    demo_.clearPreviews();
    return snapshot();
}

bool OfflineCatalog::matchLoadedPlan(ManagedRoutePlan& plan, const OnlineReloadFacts& facts,
                                     std::uint64_t generation) const {
    if (!generation || facts.binding.generation != generation ||
        !catalog_->samePlanRevision(facts.catalogRevision))
        return false;
    // 设默认与直连改选只改变目录中的引用。撤回必须按原服务真实水位和原目标执行。
    plan.catalogRevision = facts.catalogRevision;
    plan.fallbackNodeId = fallbackFor(generation);
    if (loadedPlan_ && loadedPlan_->generation == generation) {
        if (loadedPlan_->binding && facts.binding != *loadedPlan_->binding)
            return false;
        plan.runtimeRevision = loadedPlan_->runtimeRevision;
        if (plan.routeMode == ControlMode::Direct && loadedPlan_->directSelection)
            plan.selectedId = *loadedPlan_->directSelection;
    }
    return matchesReload(facts, plan);
}

OfflineResult OfflineCatalog::commitReload(LocalCatalog candidate, std::uint64_t generation,
                                           std::stop_token stop, std::stop_token cancel,
                                           std::uint64_t refreshId, bool replaceSource,
                                           std::uint64_t deletionId) {
    // 两种信号都可中断准备和回读。只有停止会撤销恢复旧计划的资格。
    std::stop_source interrupted;
    const auto interrupt = [&] { interrupted.request_stop(); };
    std::stop_callback stopping(stop, interrupt);
    std::stop_callback cancelling(cancel, interrupt);
    const auto work = interrupted.get_token();
    if (work.stop_requested())
        return ErrorCode::Cancelled;
    const auto expected = candidate.versions;
    auto prepared = prepareRouting(expected, routing_.revision);
    if (const auto* error = std::get_if<ErrorCode>(&prepared))
        return *error;
    auto original = std::get<ManagedRoutePlan>(std::move(prepared));
    const auto& current = catalog_->current();
    const bool activating = candidate.activeProfileId != current.activeProfileId;
    const bool switchingMode = candidate.routeMode != current.routeMode;
    const bool runtimeChange = activating || switchingMode;
    if (candidate.defaultProfileId != current.defaultProfileId ||
        candidate.selected != current.selected || (activating && switchingMode) ||
        (deletionId && (runtimeChange || refreshId || replaceSource)) ||
        (runtimeChange &&
         (refreshId || candidate.nodes != current.nodes || candidate.profiles != current.profiles ||
          candidate.subscriptions != current.subscriptions)) ||
        (!runtimeChange && !refreshId && !deletionId &&
         (candidate.nodes.size() <= current.nodes.size() ||
          !std::equal(current.nodes.begin(), current.nodes.end(), candidate.nodes.begin()))))
        return ErrorCode::InvalidInput;
    auto next =
        compileRouting(candidate, expected.catalogRevision + !runtimeChange, routing_.revision);
    if (const auto* error = std::get_if<ErrorCode>(&next))
        return *error;
    auto proposed = std::get<ManagedRoutePlan>(std::move(next));
    if (runtimeChange)
        ++proposed.runtimeRevision;
    // 临时回退不是目录选择。仅真正切换路由模式时回到用户选择，其他重载保持本代出口。
    if (!switchingMode) {
        proposed.fallbackNodeId = fallbackFor(generation);
        if (proposed.fallbackNodeId && std::ranges::find(candidate.nodes, *proposed.fallbackNodeId,
                                                         &LocalNode::id) == candidate.nodes.end())
            return ErrorCode::Conflict;
    }

    LeaseBinding binding;
    try {
        const auto before = reload_->inspectReload(work);
        if (work.stop_requested())
            return ErrorCode::Cancelled;
        if (!matchLoadedPlan(original, before, generation))
            return ErrorCode::StaleRuntime;
        binding = before.binding;
        if (!reload_->preflightReload(binding, proposed, work) || work.stop_requested())
            return work.stop_requested() ? ErrorCode::Cancelled : ErrorCode::Unavailable;
    } catch (...) {
        return work.stop_requested() ? ErrorCode::Cancelled : ErrorCode::Unavailable;
    }

    // 保存原计划至事务结果明确。写后超时不能证明没有生效，提交未明不能直接撤回。
    auto& change = pendingReload_.emplace(
        PendingReload{binding, std::move(original), std::move(proposed), stop});
    const auto failed = [&](ErrorCode failure, bool refreshResult = false) -> OfflineResult {
        if (!catalog_->settled() || !restoreReload())
            return ErrorCode::Unconfirmed;
        // 已交给条件事务的刷新必须按实际回执报告。晚到停止禁止补写，但不能把拒绝改成取消成功。
        return !refreshResult && work.stop_requested() ? ErrorCode::Cancelled : failure;
    };
    try {
        if (!reload_->writeReload(binding, change.original, change.proposed, work) ||
            work.stop_requested())
            return failed(ErrorCode::Unavailable);
        const auto after = reload_->inspectReload(work);
        if (after.binding != binding || !matchesReload(after, change.proposed) ||
            work.stop_requested())
            return failed(ErrorCode::Unavailable);
        const auto error =
            deletionId  ? catalog_->saveSubscriptionDeletion(deletionId, std::move(candidate))
            : refreshId ? catalog_->saveRefresh(refreshId, std::move(candidate), replaceSource)
                        : catalog_->save(std::move(candidate));
        if (error)
            return failed(*error, refreshId != 0 || deletionId != 0 || runtimeChange);
    } catch (...) {
        return failed(ErrorCode::Unavailable);
    }
    confirmReload();
    demo_.clearPreviews();
    return snapshot();
}

void OfflineCatalog::confirmReload() noexcept {
    if (!pendingReload_->proposed.fallbackNodeId)
        fallbackExit_.reset();
    loadedPlan_.reset();
    pendingReload_.reset();
}

bool OfflineCatalog::restoreReload() noexcept {
    if (!pendingReload_)
        return true;
    const auto& change = *pendingReload_;
    const auto stop = change.stop;
    try {
        if (!stop.stop_requested()) {
            auto facts = reload_->inspectReload(stop);
            if (!stop.stop_requested() && !facts.stopped) {
                if (facts.binding != change.binding)
                    return false;
                if (matchesReload(facts, change.proposed)) {
                    (void)reload_->writeReload(change.binding, change.proposed, change.original,
                                               stop);
                    facts = reload_->inspectReload(stop);
                }
                if (!stop.stop_requested() &&
                    (facts.binding != change.binding || !matchesReload(facts, change.original)))
                    return false;
            }
        }
        pendingReload_.reset();
        return true;
    } catch (...) {
        return false;
    }
}

OfflineResult OfflineCatalog::commitProfile(std::uint64_t token, CatalogVersions expected) {
    if ((token >> 62) != 1)
        return ErrorCode::InvalidInput;
    const auto error =
        awaitingVerification() ? std::optional{ErrorCode::Unconfirmed} : catalog_->check(expected);
    if (error) {
        (void)catalog_->discard(token, Clock::now());
        return *error;
    }
    const auto seconds = utcSeconds();
    if (!seconds) {
        (void)catalog_->discard(token, Clock::now());
        return ErrorCode::Unavailable;
    }
    auto profile = catalog_->redeemProfile(token, Clock::now(), *seconds);
    if (!profile)
        return ErrorCode::StaleCatalog;
    auto candidate = catalog_->current();
    candidate.profiles.push_back(std::move(*profile));
    return authorize(std::move(candidate));
}

OfflineResult OfflineCatalog::commitSubscription(std::uint64_t token, CatalogVersions expected) {
    if ((token >> 61) != 6)
        return ErrorCode::InvalidInput;
    const auto error =
        awaitingVerification() ? std::optional{ErrorCode::Unconfirmed} : catalog_->check(expected);
    if (error) {
        (void)catalog_->discard(token, Clock::now());
        return *error;
    }
    auto result = catalog_->redeemSubscription(token, Clock::now(), utcSeconds().value_or(0));
    if (const auto* failure = std::get_if<ErrorCode>(&result))
        return *failure;
    auto& candidate = std::get<LocalCatalog>(result);
    // 只有从空目录开始时才建立首选。追加保留原选择，不下发启动或切换命令。
    if (catalog_->current().nodes.empty())
        candidate.selected = candidate.nodes.front().id;
    return authorize(std::move(candidate));
}

OfflineResult OfflineCatalog::deleteSubscription(std::uint64_t subscriptionId,
                                                 CatalogVersions expected, std::uint64_t generation,
                                                 std::stop_token stop, std::stop_token cancel) {
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (stop.stop_requested() || cancel.stop_requested())
        return ErrorCode::Cancelled;
    auto prepared = catalog_->prepareSubscriptionDeletion(subscriptionId, expected);
    if (const auto* error = std::get_if<ErrorCode>(&prepared))
        return *error;
    auto& candidate = std::get<LocalCatalog>(prepared);
    if (generation) {
        // 在线只允许无关组重载。原服务回读还须匹配当前选择、实际出口与完整成员。
        if (!candidate.selected)
            return ErrorCode::Conflict;
        if (!reload_)
            return ErrorCode::Unsupported;
        return commitReload(std::move(candidate), generation, stop, cancel, 0, false,
                            subscriptionId);
    }
    if (stop.stop_requested() || cancel.stop_requested())
        return ErrorCode::Cancelled;
    if (auto error = catalog_->saveSubscriptionDeletion(subscriptionId, std::move(candidate)))
        return *error;
    demo_.clearPreviews();
    return snapshot();
}

OfflineResult OfflineCatalog::renameSubscription(std::uint64_t id, std::string name,
                                                 CatalogVersions expected) {
    if (awaitingVerification())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->renameSubscription(id, name, expected))
        return *error;
    // 有效改名必定推进目录版本，不能把旧的演示候选重新绑定到这次投影。
    demo_.clearPreviews();
    return snapshot();
}

OfflineResult OfflineCatalog::select(std::uint64_t id, CatalogVersions expected) {
    if (awaitingVerification())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected)) {
        return *error;
    }
    auto candidate = catalog_->current();
    if (std::ranges::find(candidate.nodes, id, &LocalNode::id) == candidate.nodes.end()) {
        return ErrorCode::InvalidInput;
    }
    candidate.selected = id;
    return authorize(std::move(candidate));
}

OfflineResult OfflineCatalog::selectDirect(std::uint64_t id, CatalogVersions expected,
                                           std::uint64_t generation, std::stop_token stop) {
    if (!reload_)
        return ErrorCode::Unsupported;
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    auto prepared = prepareRouting(expected, routing_.revision);
    if (const auto* error = std::get_if<ErrorCode>(&prepared))
        return *error;
    auto plan = std::get<ManagedRoutePlan>(std::move(prepared));
    if (plan.routeMode != ControlMode::Direct || !generation)
        return ErrorCode::StaleRuntime;
    const auto& current = catalog_->current();
    if (std::ranges::find(current.nodes, id, &LocalNode::id) == current.nodes.end())
        return ErrorCode::InvalidInput;
    try {
        const auto facts = reload_->inspectReload(stop);
        if (stop.stop_requested())
            return ErrorCode::Cancelled;
        if (!matchLoadedPlan(plan, facts, generation))
            return ErrorCode::StaleRuntime;
        if (current.selected == id)
            return snapshot();
        // 只保存已核对的旧服务事实。事务失败、回执未明和连续改选都不更新控制器。
        loadedPlan_ = LoadedPlan{generation, plan.runtimeRevision, facts.binding, plan.selectedId};
    } catch (...) {
        return stop.stop_requested() ? ErrorCode::Cancelled : ErrorCode::Unavailable;
    }
    auto candidate = current;
    candidate.selected = id;
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    return authorize(std::move(candidate));
}

std::function<bool(OnlineSelection, std::stop_token)> OfflineCatalog::selectionPreflight() const {
    if (!selection_)
        return {};
    return [port = selection_](OnlineSelection change, std::stop_token stop) noexcept {
        if (!change.generation || !change.catalogRevision || !change.runtimeRevision ||
            !change.fromNodeId || !change.toNodeId || stop.stop_requested())
            return false;
        try {
            return (change.fromNodeId == change.toNodeId ||
                    port->preflightSelection(change, stop)) &&
                   !stop.stop_requested();
        } catch (...) {
            return false;
        }
    };
}

std::optional<std::uint64_t> OfflineCatalog::fallbackFor(std::uint64_t generation) const noexcept {
    if (fallbackExit_ && fallbackExit_->generation == generation)
        return fallbackExit_->nodeId;
    return {};
}

bool OfflineCatalog::applyFallback(OnlineSelection change, std::stop_token stop) noexcept {
    if (!selection_ || !settled() || !change.generation || !change.fromNodeId || !change.toNodeId ||
        change.toNodeId == change.fromNodeId || change.fromSelectedId || change.toSelectedId ||
        stop.stop_requested() || catalog_->check({change.catalogRevision, change.runtimeRevision}))
        return false;
    const auto& current = catalog_->current();
    if (!current.fallbackEnabled || !current.selected || current.routeMode == ControlMode::Direct ||
        change.fromNodeId != fallbackFor(change.generation).value_or(*current.selected))
        return false;
    const auto groupOf = [&](std::uint64_t id) -> std::uint64_t {
        const auto found = std::ranges::find(current.nodes, id, &LocalNode::id);
        if (found == current.nodes.end())
            return 0;
        return found->subscriptionId ? found->subscriptionId : 1;
    };
    const auto group = current.fallbackGroupId.value_or(groupOf(*current.selected));
    if (!group || groupOf(change.toNodeId) != group)
        return false;
    // 前一出口已确认中断，写前不要求原请求成功。写后必须在同代实际请求新出口。
    const auto matches = [&](const OnlineRouteFacts& facts, std::uint64_t active) {
        return !stop.stop_requested() && facts.processRunning && !facts.stopped && facts.held &&
               facts.generation == change.generation && facts.selectedNodeId == *current.selected &&
               facts.activeNodeId == active;
    };
    try {
        if (!matches(selection_->inspectSelection(stop), change.fromNodeId))
            return false;
        change.fromSelectedId = change.toSelectedId = *current.selected;
        if (loadedPlan_ && loadedPlan_->generation == change.generation)
            change.runtimeRevision = loadedPlan_->runtimeRevision;
        if (!selection_->writeSelection(change, stop) || stop.stop_requested())
            return false;
        const auto after = selection_->inspectSelection(stop);
        if (!matches(after, change.toNodeId) || !after.requestSucceeded)
            return false;
    } catch (...) {
        // 写后未明也不能恢复已中断的旧出口。M26 在同一运行写资格下统一走 R1。
        return false;
    }
    if (change.toNodeId == *current.selected)
        fallbackExit_.reset();
    else
        fallbackExit_ = FallbackExit{change.generation, change.toNodeId};
    return true;
}

OfflineResult OfflineCatalog::selectOnline(std::uint64_t id, CatalogVersions expected,
                                           std::uint64_t generation, std::stop_token stop,
                                           std::optional<OnlineSelection> prepared) {
    if (!selection_)
        return ErrorCode::Unsupported;
    if (!settled())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected))
        return *error;
    const auto& current = catalog_->current();
    if (!current.selected || !generation || current.routeMode == ControlMode::Direct)
        return ErrorCode::StaleRuntime;
    if (std::ranges::find(current.nodes, id, &LocalNode::id) == current.nodes.end())
        return ErrorCode::InvalidInput;
    if (stop.stop_requested())
        return ErrorCode::Cancelled;

    const auto fallback = fallbackFor(generation);
    OnlineSelection change{generation, expected.catalogRevision, expected.runtimeRevision,
                           fallback.value_or(*current.selected), id};
    if (prepared && *prepared != change)
        return ErrorCode::StaleRuntime;
    try {
        const auto before = selection_->inspectSelection(stop);
        if (stop.stop_requested())
            return ErrorCode::Cancelled;
        if (before.generation != generation || before.activeNodeId != change.fromNodeId ||
            !before.held || before.stopped ||
            (fallback && (!before.processRunning || before.selectedNodeId != *current.selected)))
            return ErrorCode::StaleRuntime;
        if (change.fromNodeId == id && *current.selected == id)
            return snapshot();
        if (!prepared && !selection_->preflightSelection(change, stop))
            return stop.stop_requested() ? ErrorCode::Cancelled : ErrorCode::Unavailable;
    } catch (...) {
        return stop.stop_requested() ? ErrorCode::Cancelled : ErrorCode::Unavailable;
    }

    auto candidate = current;
    candidate.selected = id;
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    // 预检采用命令的逻辑版本。控制写与撤回绑定实际加载的版本，不能跳过未写入的场景修订。
    if (loadedPlan_ && loadedPlan_->generation == generation)
        change.runtimeRevision = loadedPlan_->runtimeRevision;
    if (fallback)
        change.fromSelectedId = *current.selected;
    // 控制写和持久化分别可能丢回执。先记下原出口，只有确定未提交才可撤回。
    pendingSelection_.emplace(PendingSelection{change, stop});
    const auto failed = [&](ErrorCode error) -> OfflineResult {
        if (!catalog_->settled() || !restoreSelection())
            return ErrorCode::Unconfirmed;
        return stop.stop_requested() ? ErrorCode::Cancelled : error;
    };
    try {
        if (!selection_->writeSelection(change, stop) || stop.stop_requested())
            return failed(ErrorCode::Unavailable);
        const auto after = selection_->inspectSelection(stop);
        if (after.generation != generation || after.activeNodeId != id || !after.held ||
            (fallback && (!after.processRunning || after.selectedNodeId != id)) ||
            (!after.requestSucceeded && !(after.localControlVerified && after.processRunning)) ||
            after.stopped || stop.stop_requested())
            return failed(ErrorCode::Unavailable);
        if (auto error = catalog_->save(std::move(candidate)))
            return failed(*error);
    } catch (...) {
        return failed(ErrorCode::Unavailable);
    }
    confirmSelection();
    demo_.clearPreviews();
    return snapshot();
}

void OfflineCatalog::confirmSelection() noexcept {
    const auto& change = pendingSelection_->change;
    if (loadedPlan_ && loadedPlan_->generation == change.generation &&
        change.selectedBefore() != change.selectedAfter())
        ++loadedPlan_->runtimeRevision;
    fallbackExit_.reset();
    pendingSelection_.reset();
}

bool OfflineCatalog::restoreSelection() noexcept {
    if (!pendingSelection_)
        return true;
    const auto [change, stop] = *pendingSelection_;
    try {
        // 停止已撤销本次换线资格。由 M26 接管归还，禁止旧操作写回已终止的服务。
        if (!stop.stop_requested()) {
            auto facts = selection_->inspectSelection(stop);
            if (!stop.stop_requested() && !facts.stopped) {
                if (facts.generation != change.generation || !facts.held)
                    return false;
                if (facts.activeNodeId == change.toNodeId &&
                    (!change.fromSelectedId || facts.selectedNodeId == change.selectedAfter())) {
                    auto undo = change;
                    std::swap(undo.fromNodeId, undo.toNodeId);
                    std::swap(undo.fromSelectedId, undo.toSelectedId);
                    (void)selection_->writeSelection(undo, stop);
                    facts = selection_->inspectSelection(stop);
                }
                if (!stop.stop_requested() &&
                    (facts.generation != change.generation || !facts.held ||
                     (change.fromSelectedId &&
                      (!facts.processRunning || facts.selectedNodeId != change.selectedBefore())) ||
                     facts.activeNodeId != change.fromNodeId ||
                     (!facts.requestSucceeded &&
                      !(facts.localControlVerified && facts.processRunning))))
                    return false;
            }
        }
        pendingSelection_.reset();
        return true;
    } catch (...) {
        return false;
    }
}

OfflineResult OfflineCatalog::favorite(std::uint64_t id, bool enabled, CatalogVersions expected) {
    if (awaitingVerification())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected)) {
        return *error;
    }
    auto candidate = catalog_->current();
    const auto node = std::ranges::find(candidate.nodes, id, &LocalNode::id);
    if (node == candidate.nodes.end()) {
        return ErrorCode::InvalidInput;
    }
    node->favorite = enabled;
    return authorize(std::move(candidate));
}

OfflineResult OfflineCatalog::clear(CatalogVersions expected) {
    if (awaitingVerification())
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(expected)) {
        return *error;
    }
    auto candidate = catalog_->current();
    candidate.nodes.clear();
    candidate.selected.reset();
    candidate.subscriptions.clear();
    candidate.fallbackEnabled = false;
    candidate.fallbackGroupId.reset();
    return authorize(std::move(candidate));
}

OfflineResult OfflineCatalog::rebuildPublication(CatalogVersions committed) {
    if (pendingSelection_ || pendingReload_ ||
        (verifyingPublication_ && *verifyingPublication_ != committed))
        return ErrorCode::Unconfirmed;
    if (auto error = catalog_->check(committed))
        return *error;
    verifyingPublication_ = committed;
    if (!catalog_->verifyPublication(committed))
        return ErrorCode::Unconfirmed;
    auto confirmed = snapshot();
    confirmed.verifiedCommit = CommitState::Committed;
    verifyingPublication_.reset();
    return confirmed;
}

bool OfflineCatalog::settled() const noexcept {
    return !awaitingVerification() && catalog_->settled();
}

OfflineResult OfflineCatalog::reconcile() {
    if (!catalog_->loaded()) {
        return ErrorCode::Unavailable;
    }
    if (verifyingPublication_)
        return rebuildPublication(*verifyingPublication_);
    if (settled()) {
        return snapshot();
    }
    // M16 可能已确认未提交，但上次恢复原出口的回读尚不明确。
    const auto verified = catalog_->settled() ? CommitState::NotCommitted : catalog_->reconcile();
    if (verified == CommitState::Unknown) {
        return ErrorCode::Unconfirmed;
    }
    if (verified == CommitState::Committed) {
        if (pendingSelection_)
            confirmSelection();
        if (pendingReload_)
            confirmReload();
        demo_.clearPreviews();
    } else if (!restoreSelection() || !restoreReload()) {
        return ErrorCode::Unconfirmed;
    }
    auto confirmed = snapshot();
    confirmed.verifiedCommit = verified;
    return confirmed;
}

} // namespace nuclearboat::sdk::application
