// M16 · 预览与核销在单一目录工作者串行裁定。未知写入只能核查，不能重发。
// 验证　tests/sdk/application/catalog-changes/catalog-changes.unit-tests.cpp、B07
#include "manual-catalog.hpp"

#include "catalog-changes.hpp"
#include "proxy-catalog.hpp"
#include "read-remote-source.hpp"
#include "route-policy.hpp"
#include "subscription-nodes.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <random>
#include <utility>

namespace nuclearboat::sdk::application {
namespace {

using foundation::ErrorCode;
constexpr auto maxRevision = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
constexpr auto previewLifetime = std::chrono::minutes(5);
constexpr auto profileTokenBit = std::uint64_t{1} << 62;
constexpr auto subscriptionTokenBits = std::uint64_t{3} << 62;
constexpr auto replacementTokenBits = std::uint64_t{7} << 61;

std::uint64_t newToken() {
    std::random_device random;
    return std::uniform_int_distribution<std::uint64_t>{1}(random);
}

bool validIdentity(LocalPasswordProtocol protocol, const std::optional<LocalVlessOptions>& vless,
                   std::uint64_t subscriptionId, std::string_view name) {
    return name.empty() ||
           (!subscriptionId &&
            (protocol == LocalPasswordProtocol::TrojanTls || (vless && vless->tls)) &&
            domain::validCertificateName(name));
}

bool validProtocol(LocalPasswordProtocol protocol, bool vless) {
    return protocol == LocalPasswordProtocol::Http ||
           (!vless &&
            (protocol == LocalPasswordProtocol::Socks5 || requiresSinglePassword(protocol)));
}

bool validProfiles(const LocalCatalog& catalog) {
    const auto known = [&](std::uint64_t id) {
        return id == 1 || std::ranges::find(catalog.profiles, id, &LocalRoutingProfile::id) !=
                              catalog.profiles.end();
    };
    if (catalog.profiles.size() > maxLocalProfiles || !known(catalog.activeProfileId) ||
        !known(catalog.defaultProfileId))
        return false;
    std::uint64_t previous = 1; // 1 仅用于 M15 的内置配置。
    for (auto it = catalog.profiles.begin(); it != catalog.profiles.end(); ++it) {
        if (it->id <= previous || it->id > catalog.versions.catalogRevision || !it->updatedAtUtc ||
            it->updatedAtUtc > maxProfileUpdatedAtUtc ||
            domain::newProfileName(it->name) != it->name || !domain::parseRoutingRules(it->rules))
            return false;
        if (std::any_of(catalog.profiles.begin(), it, [&](const LocalRoutingProfile& other) {
                return domain::sameProfileName(other.name, it->name);
            }))
            return false;
        previous = it->id;
    }
    return true;
}

std::uint64_t lastNodeId(const LocalCatalog& catalog) {
    const auto high = std::max(catalog.versions.catalogRevision, catalog.highestRemovedNodeId);
    return catalog.nodes.empty() ? high : std::max(high, catalog.nodes.back().id);
}

bool containsSubscription(const LocalCatalog& catalog, std::string_view name,
                          std::uint64_t exceptId = 0) {
    return std::ranges::any_of(catalog.subscriptions, [&](const auto& group) {
        return group.id != exceptId && domain::subscriptionNameConflicts(group.name, name);
    });
}

std::optional<LocalNode> subscriptionNode(LocalCatalogStore& store, domain::SubscriptionNode& item,
                                          std::uint64_t nodeId, std::uint64_t subscriptionId) {
    LocalNode node{nodeId, std::move(item.host), item.port, std::move(item.name)};
    node.subscriptionId = subscriptionId;
    if (item.protocol == domain::SubscriptionProtocol::Socks5)
        node.passwordProtocol = LocalPasswordProtocol::Socks5;
    if (item.protocol == domain::SubscriptionProtocol::Vless)
        node.vless = LocalVlessOptions{item.tls, item.vision, false, item.tcpFastOpen, false};
    if (!item.password.empty()) {
        auto sealed = store.protectAuthentication(node, item.username, item.password);
        if (!sealed || sealed->empty() || sealed->size() > maxProtectedBytes)
            return {};
        node.authentication = std::move(*sealed);
    }
    return node;
}

bool validSubscriptions(const LocalCatalog& catalog) {
    if (catalog.subscriptions.size() > catalog.nodes.size())
        return false;
    std::uint64_t previous = 1;
    for (auto it = catalog.subscriptions.begin(); it != catalog.subscriptions.end(); ++it) {
        if (it->id <= previous || it->id > catalog.versions.catalogRevision || !it->updatedAtUtc ||
            it->updatedAtUtc > maxProfileUpdatedAtUtc || it->protectedSource.empty() ||
            it->protectedSource.size() > maxProtectedSourceBytes ||
            !domain::validStoredSubscriptionName(it->name) ||
            std::ranges::find(catalog.nodes, it->id, &LocalNode::subscriptionId) ==
                catalog.nodes.end())
            return false;
        if (std::any_of(catalog.subscriptions.begin(), it, [&](const auto& other) {
                return domain::sameSubscriptionName(it->name, other.name);
            }))
            return false;
        previous = it->id;
    }
    return true;
}

bool validCatalog(const LocalCatalog& catalog) {
    const auto versions = catalog.versions;
    if (!versions.catalogRevision || !versions.runtimeRevision ||
        versions.catalogRevision > maxRevision || versions.runtimeRevision > maxRevision ||
        !validRouteState(catalog) || !validFallbackScope(catalog) ||
        catalog.nodes.size() > maxLocalNodes || !validProfiles(catalog) ||
        !validSubscriptions(catalog)) {
        return false;
    }
    std::uint64_t previous = 0;
    // 最后一个订阅组删除后，批量导入之后追加的手动节点仍保留其原 ID。
    if (catalog.highestRemovedNodeId > maxIssuedNodeId(versions.catalogRevision - 1))
        return false;
    const auto upper = catalog.subscriptions.empty() && !catalog.highestRemovedNodeId
                           ? versions.catalogRevision
                           : maxIssuedNodeId(versions.catalogRevision);
    bool foundSelection = false;
    for (const auto& node : catalog.nodes) {
        if ((node.vless && node.passwordTcpFastOpen) ||
            !validProtocol(node.passwordProtocol, node.vless.has_value()) ||
            !validIdentity(node.passwordProtocol, node.vless, node.subscriptionId,
                           node.certificateName) ||
            node.id <= previous || node.id > maxRevision || node.id > upper || node.name.empty() ||
            node.authentication.size() > maxProtectedBytes ||
            !domain::validHttpNode(node.host, node.port, node.name)) {
            return false;
        }
        if (node.subscriptionId &&
            (node.subscriptionId > node.id || !domain::validSubscriptionNodeName(node.name) ||
             !std::ranges::binary_search(catalog.subscriptions, node.subscriptionId, {},
                                         &LocalSubscription::id)))
            return false;
        if (requiresSinglePassword(node.passwordProtocol) &&
            (node.authentication.empty() || node.subscriptionId))
            return false;
        if (node.vless && (node.authentication.empty() ||
                           (node.vless->vision && (!node.vless->tls || node.vless->multiplex))))
            return false;
        previous = node.id;
        foundSelection |= node.id == catalog.selected;
    }
    return catalog.selected ? foundSelection : catalog.nodes.empty() || catalog.highestRemovedNodeId;
}

bool validMembershipChange(const LocalCatalog& before, const LocalCatalog& after) {
    if (after.nodes.empty())
        return after.subscriptions.empty() && !after.selected;
    if (after.subscriptions == before.subscriptions) {
        if (after.nodes.size() < before.nodes.size() ||
            after.nodes.size() > before.nodes.size() + 1)
            return false;
        for (std::size_t i = 0; i < before.nodes.size(); ++i)
            if (before.nodes[i].id != after.nodes[i].id ||
                before.nodes[i].subscriptionId != after.nodes[i].subscriptionId)
                return false;
        return after.nodes.size() == before.nodes.size() ||
               (!after.nodes.back().subscriptionId &&
                after.nodes.back().id == lastNodeId(before) + 1);
    }
    // 一次追加仅允许新增一个完整组，原成员、选择和其他分组都不能被暗中替换。
    if (after.subscriptions.size() != before.subscriptions.size() + 1 ||
        after.subscriptions.back().id != before.versions.catalogRevision + 1 ||
        !domain::subscriptionGroupName(after.subscriptions.back().name) ||
        containsSubscription(before, after.subscriptions.back().name) ||
        !std::equal(before.subscriptions.begin(), before.subscriptions.end(),
                    after.subscriptions.begin()) ||
        after.nodes.size() <= before.nodes.size() ||
        !std::equal(before.nodes.begin(), before.nodes.end(), after.nodes.begin()) ||
        after.selected != (before.nodes.empty() ? std::optional{after.nodes.front().id}
                                                : before.selected))
        return false;
    auto id = lastNodeId(before);
    for (std::size_t i = before.nodes.size(); i < after.nodes.size(); ++i)
        if (after.nodes[i].id != ++id ||
            after.nodes[i].subscriptionId != after.subscriptions.back().id)
            return false;
    return true;
}

} // namespace

ManualCatalog::ManualCatalog(std::unique_ptr<LocalCatalogStore> store) : store_(std::move(store)) {
}

std::optional<ErrorCode> ManualCatalog::load() {
    if (pending_) {
        return ErrorCode::Unconfirmed;
    }
    auto catalog = store_ ? store_->readCatalog() : std::nullopt;
    if (!catalog || !validCatalog(*catalog)) {
        return ErrorCode::Unavailable;
    }
    lastCommitted_.reset();
    if (!current_ || *current_ != *catalog)
        firstPlanRevision_ = catalog->versions.catalogRevision;
    current_ = std::move(catalog);
    discardPreviews();
    return {};
}

bool ManualCatalog::loaded() const noexcept {
    return current_.has_value();
}

bool ManualCatalog::samePlanRevision(std::uint64_t catalogRevision) const noexcept {
    return current_ && !pending_ && catalogRevision >= firstPlanRevision_ &&
           catalogRevision <= current_->versions.catalogRevision;
}

std::optional<ErrorCode> ManualCatalog::check(CatalogVersions expected) const {
    if (pending_) {
        return ErrorCode::Unconfirmed;
    }
    if (!current_) {
        return ErrorCode::Unavailable;
    }
    if (expected.catalogRevision != current_->versions.catalogRevision) {
        return ErrorCode::StaleCatalog;
    }
    if (expected.runtimeRevision != current_->versions.runtimeRevision) {
        return ErrorCode::StaleRuntime;
    }
    return {};
}

const LocalCatalog& ManualCatalog::current() const {
    return current_.value();
}

std::variant<ManualNodeDetails, ErrorCode> ManualCatalog::details(std::uint64_t revision,
                                                                  std::uint64_t nodeId) const {
    if (!current_ || pending_)
        return ErrorCode::Unavailable;
    if (revision != current_->versions.catalogRevision)
        return ErrorCode::StaleCatalog;
    const auto node = std::ranges::find(current_->nodes, nodeId, &LocalNode::id);
    if (node == current_->nodes.end())
        return ErrorCode::InvalidInput;
    return ManualNodeDetails{
        revision,
        node->id,
        node->name,
        node->favorite,
        std::nullopt, // 回环 HTTP 入口无 UDP 能力，旧值只在 vless 编辑数据中保留。
        node->vless ? node->vless->tcpFastOpen : node->passwordTcpFastOpen,
        node->host,
        node->port,
        !node->authentication.empty(),
        node->vless,
        node->passwordProtocol,
        node->subscriptionId,
        node->certificateName};
}

std::variant<ManualPreview, ErrorCode>
ManualCatalog::preview(std::string host, int port, std::string remark, Time now,
                       std::string_view user, std::string_view password,
                       std::optional<LocalNodeEdit> edit, std::optional<LocalVlessOptions> vless,
                       LocalPasswordProtocol passwordProtocol, std::string certificateName,
                       bool passwordTcpFastOpen, std::uint64_t onlineGeneration) {
    if (pending_) {
        return ErrorCode::Unconfirmed;
    }
    if (!current_) {
        return ErrorCode::Unavailable;
    }
    if (onlineGeneration && (!current_->selected || edit || vless ||
                             passwordProtocol != LocalPasswordProtocol::Http))
        return ErrorCode::InvalidInput;
    const bool singlePassword = requiresSinglePassword(passwordProtocol);
    if ((vless && passwordTcpFastOpen) || !validProtocol(passwordProtocol, vless.has_value()) ||
        (singlePassword &&
         (!user.empty() || (password.empty() ? !edit
                                             : (!domain::validPasswordField(password) ||
                                                remark.find(password) != remark.npos)))) ||
        (!singlePassword && !vless && !domain::validPasswordPair(user, password)) ||
        !domain::validHttpNode(host, port, remark)) {
        return ErrorCode::InvalidInput;
    }
    if (!hasPreviewSlot(now) ||
        (!edit &&
         (current_->nodes.size() >= maxLocalNodes || lastNodeId(*current_) == maxRevision)) ||
        current_->versions.catalogRevision == maxRevision) {
        return ErrorCode::Busy;
    }
    // 高两位 00 为手动节点，01 为配置，10 为演示清单，11 为订阅。
    const auto token = newToken() >> 2;
    if (!token)
        return ErrorCode::Unavailable;
    const auto revision = current_->versions.catalogRevision;
    const LocalNode* original = nullptr;
    if (edit) {
        if (edit->revision != revision)
            return ErrorCode::StaleCatalog;
        const auto found = std::ranges::find(current_->nodes, edit->id, &LocalNode::id);
        if (found == current_->nodes.end())
            return ErrorCode::InvalidInput;
        if (found->passwordProtocol != passwordProtocol ||
            found->vless.has_value() != vless.has_value())
            return ErrorCode::InvalidInput;
        original = &*found;
    }
    if (!validIdentity(passwordProtocol, vless, original ? original->subscriptionId : 0,
                       certificateName))
        return ErrorCode::InvalidInput;
    if ((!original || original->name != remark) && !domain::visibleManualRemark(remark))
        return ErrorCode::InvalidInput;
    // 标签会进入公开快照。即使原身份不在此次输入中，也不允许嵌入 UUID。
    if (vless) {
        for (std::size_t pos = 0; pos + 36 <= remark.size(); ++pos)
            if (domain::validVlessIdentity(std::string_view(remark).substr(pos, 36)))
                return ErrorCode::InvalidInput;
    }
    // UUID 只在本次预览的秘密参数中传入。编辑留空仅允许复用原绑定。
    if (vless &&
        (vless->xudp || !user.empty() || (vless->vision && (!vless->tls || vless->multiplex)) ||
         ((!original || !password.empty()) && !domain::validVlessIdentity(password)) ||
         (!password.empty() && remark.find(password) != std::string::npos)))
        return ErrorCode::InvalidInput;
    const auto id = original ? original->id : lastNodeId(*current_) + 1;
    // 名称会被持久化，使用协议和编号，避免将界面语言或服务器地址写入名称。
    if (remark.empty())
        remark = std::string{vless ? "VLESS" : passwordProtocolName(passwordProtocol)} + " #" +
                 std::to_string(id);
    Candidate candidate{{id,
                         std::move(host),
                         port,
                         remark,
                         edit && edit->favorite,
                         {},
                         vless,
                         passwordProtocol,
                         0,
                         std::move(certificateName),
                         passwordTcpFastOpen},
                        current_->versions,
                        now + previewLifetime, onlineGeneration};
    if (original && original->subscriptionId) {
        if (!domain::validSubscriptionNodeName(remark) ||
            (!password.empty() && remark.find(password) != remark.npos))
            return ErrorCode::InvalidInput;
        candidate.node.subscriptionId = original->subscriptionId;
    }
    // 禁止把已保存认证转交另一地址。保留凭据时只复制原绑定的保护包。
    if (original && !original->authentication.empty() && user.empty() && password.empty()) {
        // 地址校验时域名同为空，显式阻止把 TLS 下的身份沿用到明文连接。
        const bool droppingTls =
            original->vless && original->vless->tls && !candidate.node.vless->tls;
        if (original->host != candidate.node.host || original->port != port || droppingTls ||
            original->certificateName != candidate.node.certificateName)
            return ErrorCode::InvalidInput;
        candidate.node.authentication = original->authentication;
    }
    if (!user.empty() || !password.empty()) {
        if ((!singlePassword && !vless && user.empty()) || password.empty())
            return ErrorCode::InvalidInput;
        auto protectedValue = store_->protectAuthentication(candidate.node, user, password);
        if (!protectedValue || protectedValue->empty() ||
            protectedValue->size() > maxProtectedBytes)
            return ErrorCode::Unavailable;
        candidate.node.authentication = std::move(*protectedValue);
    }
    if (!previews_.emplace(token, std::move(candidate)).second) {
        return ErrorCode::Busy;
    }
    return ManualPreview{token, std::move(remark)};
}

std::optional<LocalNode> ManualCatalog::redeem(std::uint64_t token, Time now) {
    auto entry = previews_.extract(token);
    if (!entry || !current_ || pending_ || entry.mapped().onlineGeneration ||
        entry.mapped().expires <= now ||
        entry.mapped().versions.catalogRevision != current_->versions.catalogRevision) {
        return {};
    }
    return std::move(entry.mapped().node);
}

std::variant<LocalNode, ErrorCode>
ManualCatalog::redeemOnlineHttp(std::uint64_t token, Time now, std::uint64_t generation) {
    auto entry = previews_.extract(token);
    if (!entry || entry.mapped().expires <= now)
        return ErrorCode::StaleCatalog;
    if (!generation || entry.mapped().onlineGeneration != generation)
        return ErrorCode::StaleRuntime;
    if (auto error = check(entry.mapped().versions))
        return *error;
    auto& node = entry.mapped().node;
    if (!current_->selected || node.id != lastNodeId(*current_) + 1 || node.subscriptionId ||
        node.vless || node.passwordProtocol != LocalPasswordProtocol::Http)
        return ErrorCode::InvalidInput;
    return std::move(node);
}

bool ManualCatalog::hasPreviewSlot(Time now) {
    const auto expired = [now](const auto& entry) { return entry.second.expires <= now; };
    std::erase_if(previews_, expired);
    std::erase_if(profilePreviews_, expired);
    std::erase_if(subscriptionPreviews_, expired);
    std::erase_if(replacementPreviews_, expired);
    return previews_.size() + profilePreviews_.size() + subscriptionPreviews_.size() +
                   replacementPreviews_.size() < 32 &&
           now <= Time::max() - previewLifetime;
}

std::optional<ErrorCode> ManualCatalog::checkSubscription(std::string_view name, Time now) {
    if (pending_)
        return ErrorCode::Unconfirmed;
    if (!current_)
        return ErrorCode::Unavailable;
    const auto label = domain::subscriptionGroupName(name);
    if (!label)
        return ErrorCode::InvalidInput;
    if (containsSubscription(*current_, *label))
        return ErrorCode::Conflict;
    if (!hasPreviewSlot(now) || current_->nodes.size() >= maxLocalNodes ||
        lastNodeId(*current_) == maxRevision)
        return ErrorCode::Busy;
    return {};
}

std::variant<ManualPreview, ErrorCode>
ManualCatalog::previewSubscription(std::string name, RemoteSource source, std::string body,
                                   std::string filter, std::uint32_t limit, Time now,
                                   std::stop_token stop, std::uint64_t onlineGeneration) {
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    if (auto error = checkSubscription(name, now))
        return *error;
    if (onlineGeneration && !current_->selected)
        return ErrorCode::StaleRuntime;
    if (!validRemoteSource(source) || !domain::validSubscriptionOptions(name, filter, limit))
        return ErrorCode::InvalidInput;
    auto label = domain::subscriptionGroupName(name);
    if (!label)
        return ErrorCode::InvalidInput;
    if (label->empty()) {
        std::size_t suffix = 1;
        do {
            *label = "Subscription " + std::to_string(suffix++);
        } while (containsSubscription(*current_, *label) ||
                 std::ranges::any_of(subscriptionPreviews_, [&](const auto& entry) {
                     return domain::sameSubscriptionName(entry.second.name, *label);
                 }));
    }
    // 先验证所有节点，再筛选。即使已达到数量上限，也不能略过无效尾项。
    auto parsed = domain::parseSubscriptionFeed(body, stop);
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    if (!parsed)
        return ErrorCode::InvalidInput;
    const auto versions = current_->versions;
    auto id = lastNodeId(*current_);
    std::vector<LocalNode> nodes;
    for (auto& item : *parsed) {
        if (stop.stop_requested())
            return ErrorCode::Cancelled;
        if (item.name.find(filter) == item.name.npos)
            continue;
        if (id == maxRevision || current_->nodes.size() + nodes.size() >= maxLocalNodes)
            return ErrorCode::Busy;
        // 保护包绑定 ID、协议和端点。批量候选使用连续且互异的身份，不能共用下一目录版本。
        auto node = subscriptionNode(*store_, item, ++id, versions.catalogRevision + 1);
        if (stop.stop_requested())
            return ErrorCode::Cancelled;
        if (!node)
            return ErrorCode::Unavailable;
        nodes.push_back(std::move(*node));
        if (nodes.size() == limit)
            break;
    }
    if (nodes.empty())
        return ErrorCode::InvalidInput;
    if (auto error = check(versions))
        return *error;
    const auto count = static_cast<std::uint32_t>(nodes.size());
    // 110 只供追加，111 只供改址。两者分别核销，不能将改址解释为新增组。
    const auto token = subscriptionTokenBits | (newToken() >> 3);
    SubscriptionCandidate candidate{
        *label,           std::move(source), std::move(filter),    limit,
        std::move(nodes), versions,          now + previewLifetime, onlineGeneration};
    if (!subscriptionPreviews_.emplace(token, std::move(candidate)).second)
        return ErrorCode::Busy;
    if (stop.stop_requested()) {
        subscriptionPreviews_.erase(token);
        return ErrorCode::Cancelled;
    }
    return ManualPreview{token, std::move(*label), 0, 0, count};
}

std::variant<LocalCatalog, ErrorCode>
ManualCatalog::redeemSubscription(std::uint64_t token, Time now, std::uint64_t updatedAtUtc,
                                  std::uint64_t onlineGeneration) {
    auto entry = subscriptionPreviews_.extract(token);
    if (!entry || entry.mapped().expires <= now)
        return ErrorCode::StaleCatalog;
    auto& preview = entry.mapped();
    if (preview.onlineGeneration != onlineGeneration)
        return ErrorCode::StaleRuntime;
    if (auto error = check(preview.versions))
        return *error;
    if (containsSubscription(*current_, preview.name))
        return ErrorCode::Conflict;
    if (!updatedAtUtc || updatedAtUtc > maxProfileUpdatedAtUtc)
        return ErrorCode::Unavailable;
    const auto id = preview.versions.catalogRevision + 1;
    std::optional<ProtectedAuthentication> sealed;
    try {
        sealed = store_->protectSubscriptionSource(id, preview.source.url, preview.source.userAgent,
                                                   preview.filter, preview.limit);
    } catch (...) {
        // 来源保护失败发生在提交前，不能传播可能含来源参数的适配器异常。
        return ErrorCode::Unavailable;
    }
    if (!sealed || sealed->empty() || sealed->size() > maxProtectedSourceBytes)
        return ErrorCode::Unavailable;
    if (auto error = check(preview.versions))
        return *error;
    auto candidate = *current_;
    candidate.subscriptions.push_back(
        {id, std::move(preview.name), updatedAtUtc, std::move(*sealed)});
    candidate.nodes.insert(candidate.nodes.end(), std::make_move_iterator(preview.nodes.begin()),
                           std::make_move_iterator(preview.nodes.end()));
    return candidate;
}

std::variant<LocalCatalog, ErrorCode>
ManualCatalog::prepareRefresh(std::uint64_t id, CatalogVersions expected,
                              RemoteSourceReader& reader, std::stop_token stop) {
    return prepareGroup(id, expected, reader, stop, {});
}

std::variant<ManualPreview, ErrorCode>
ManualCatalog::previewReplacement(std::uint64_t id, std::string_view url, CatalogVersions expected,
                                  RemoteSourceReader& reader, Time now, std::stop_token stop,
                                  std::uint64_t generation) {
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    if (!validRemoteSource(url, {}))
        return ErrorCode::InvalidInput;
    if (!hasPreviewSlot(now))
        return ErrorCode::Busy;
    auto result = prepareGroup(id, expected, reader, stop, url);
    if (const auto* failure = std::get_if<ErrorCode>(&result))
        return *failure;
    auto& candidate = std::get<LocalCatalog>(result);
    auto& group = *std::ranges::find(candidate.subscriptions, id, &LocalSubscription::id);
    std::erase_if(candidate.nodes, [id](const auto& node) { return node.subscriptionId != id; });
    const auto count = static_cast<std::uint32_t>(candidate.nodes.size());
    const auto token = replacementTokenBits | (newToken() >> 3);
    // 不保存明文新址或旧址。仅保留本组已保护的成员和同一组身份下的新来源保护包。
    ReplacementCandidate preview{id, expected, generation, now + previewLifetime,
                                 std::move(group.protectedSource), std::move(candidate.nodes)};
    if (!replacementPreviews_.emplace(token, std::move(preview)).second)
        return ErrorCode::Busy;
    if (stop.stop_requested()) {
        replacementPreviews_.erase(token);
        return ErrorCode::Cancelled;
    }
    return ManualPreview{token, std::move(group.name), 0, 0, count};
}

std::variant<LocalCatalog, ErrorCode>
ManualCatalog::redeemReplacement(std::uint64_t id, std::uint64_t token, CatalogVersions expected,
                                 std::uint64_t generation, Time now) {
    auto entry = replacementPreviews_.extract(token);
    if (!entry || entry.mapped().expires <= now)
        return ErrorCode::StaleCatalog;
    auto& preview = entry.mapped();
    if (id != preview.subscriptionId)
        return ErrorCode::InvalidInput;
    if (generation != preview.generation)
        return ErrorCode::StaleRuntime;
    if (auto error = check(expected))
        return *error;
    if (auto error = check(preview.versions))
        return *error;
    auto candidate = *current_;
    auto group = std::ranges::find(candidate.subscriptions, id, &LocalSubscription::id);
    if (group == candidate.subscriptions.end())
        return ErrorCode::StaleCatalog;
    group->protectedSource = std::move(preview.source);
    std::erase_if(candidate.nodes, [id](const auto& node) { return node.subscriptionId == id; });
    candidate.nodes.insert(candidate.nodes.end(), std::make_move_iterator(preview.nodes.begin()),
                           std::make_move_iterator(preview.nodes.end()));
    std::ranges::sort(candidate.nodes, {}, &LocalNode::id);
    return candidate;
}

std::variant<LocalCatalog, ErrorCode>
ManualCatalog::prepareGroup(std::uint64_t id, CatalogVersions expected, RemoteSourceReader& reader,
                            std::stop_token stop, std::optional<std::string_view> replacement) {
    if (stop.stop_requested())
        return ErrorCode::Cancelled;
    if (auto error = check(expected))
        return *error;
    const auto group = std::ranges::find(current_->subscriptions, id, &LocalSubscription::id);
    if (id <= 1 || group == current_->subscriptions.end())
        return ErrorCode::InvalidInput;
    if (expected.catalogRevision == maxRevision || group->updatedAtUtc == maxProfileUpdatedAtUtc)
        return ErrorCode::Busy;
    try {
        // 解包回调只在适配器内同步持有明文视图。关闭回调之后才读远程来源。
        RemoteSource source;
        std::string filter;
        std::uint32_t limit{};
        unsigned callbacks{};
        if (!store_->withSubscriptionSource(*group, [&](auto url, auto agent, auto match, auto cap) {
                if (++callbacks != 1 || !validRemoteSource(url, agent) ||
                    !domain::validSubscriptionOptions({}, match, cap))
                    return;
                source = {std::string(url), std::string(agent)};
                filter = match;
                limit = cap;
            }) || callbacks != 1 || !limit)
            return ErrorCode::Unavailable;
        if (replacement) {
            if (source.url == *replacement)
                return ErrorCode::Conflict;
            source.url = *replacement;
        }
        auto body = readRemoteSource(reader, source, stop);
        if (const auto* failure = std::get_if<RemoteReadFailure>(&body)) {
            switch (*failure) {
            case RemoteReadFailure::Cancelled:
                return ErrorCode::Cancelled;
            case RemoteReadFailure::Expired:
                return ErrorCode::RequestExpired;
            case RemoteReadFailure::Unavailable:
                return ErrorCode::Unavailable;
            default:
                return ErrorCode::InvalidInput;
            }
        }
        if (auto error = check(expected))
            return *error;
        auto parsed = domain::parseSubscriptionFeed(std::get<std::string>(body), stop);
        if (stop.stop_requested())
            return ErrorCode::Cancelled;
        if (!parsed)
            return ErrorCode::InvalidInput;
        std::erase_if(*parsed, [&](const auto& n) { return n.name.find(filter) == n.name.npos; });
        if (parsed->empty())
            return ErrorCode::InvalidInput;
        if (parsed->size() > limit)
            parsed->resize(limit);

        std::vector<domain::SubscriptionMember> previous;
        for (const auto& node : current_->nodes) {
            if (node.subscriptionId != id)
                continue;
            if (stop.stop_requested())
                return ErrorCode::Cancelled;
            const auto protocol = node.vless ? domain::SubscriptionProtocol::Vless
                                : node.passwordProtocol == LocalPasswordProtocol::Socks5
                                    ? domain::SubscriptionProtocol::Socks5
                                    : domain::SubscriptionProtocol::Http;
            std::string account;
            if (!node.authentication.empty()) {
                unsigned received{};
                if (!store_->withSubscriptionAccount(node, [&](std::string_view value) {
                        if (++received == 1 && (node.vless ? domain::validVlessIdentity(value)
                                                         : domain::validPasswordField(value)))
                            account = value;
                    }) || received != 1 || account.empty())
                    return ErrorCode::Unavailable;
            }
            previous.push_back({node.id, protocol, node.host, node.port, std::move(account)});
        }
        if (current_->nodes.size() - previous.size() + parsed->size() > maxLocalNodes)
            return ErrorCode::Busy;
        // 当前服务的实际出口必须与首选一致，由 M15 在触发控制写前独立核实。
        const auto retained = domain::retainedSubscriptionIds(
            previous, *parsed, current_->selected.value_or(0), 0);
        if (!retained)
            return ErrorCode::Conflict;

        auto nextId = lastNodeId(*current_);
        auto candidate = *current_;
        std::erase_if(candidate.nodes, [id](const auto& node) { return node.subscriptionId == id; });
        for (std::size_t i = 0; i < parsed->size(); ++i) {
            if (stop.stop_requested())
                return ErrorCode::Cancelled;
            const auto old = (*retained)[i];
            if (!old && nextId == maxRevision)
                return ErrorCode::Busy;
            bool favorite{};
            if (old) {
                const auto prior = std::ranges::lower_bound(current_->nodes, old, {}, &LocalNode::id);
                if (prior == current_->nodes.end() || prior->id != old || prior->subscriptionId != id)
                    return ErrorCode::Conflict;
                // DNS 大小写不影响身份。保留原拼写，确保存储端的认证绑定逐字节一致。
                (*parsed)[i].host = prior->host;
                favorite = prior->favorite;
            }
            auto node = subscriptionNode(*store_, (*parsed)[i], old ? old : ++nextId, id);
            if (!node)
                return ErrorCode::Unavailable;
            node->favorite = favorite;
            candidate.nodes.push_back(std::move(*node));
        }
        std::ranges::sort(candidate.nodes, {}, &LocalNode::id);
        if (replacement && !stop.stop_requested()) {
            auto sealed = store_->protectSubscriptionSource(id, source.url, source.userAgent,
                                                            filter, limit);
            const auto target = std::ranges::find(candidate.subscriptions, id, &LocalSubscription::id);
            if (!sealed || sealed->empty() || sealed->size() > maxProtectedSourceBytes ||
                target == candidate.subscriptions.end() || *sealed == target->protectedSource)
                return ErrorCode::Unavailable;
            target->protectedSource = std::move(*sealed);
        }
        if (stop.stop_requested())
            return ErrorCode::Cancelled;
        if (auto error = check(expected))
            return *error;
        return candidate;
    } catch (...) {
        // 端口异常可能包含临时来源或认证材料。
        return stop.stop_requested() ? ErrorCode::Cancelled : ErrorCode::Unavailable;
    }
}

std::optional<ErrorCode> ManualCatalog::saveRefresh(std::uint64_t id, LocalCatalog candidate,
                                                    bool replaceSource) {
    if (auto error = check(candidate.versions))
        return error;
    const auto& before = *current_;
    if (id <= 1 || candidate.selected != before.selected || candidate.profiles != before.profiles ||
        candidate.highestRemovedNodeId != before.highestRemovedNodeId ||
        candidate.activeProfileId != before.activeProfileId ||
        candidate.defaultProfileId != before.defaultProfileId ||
        routeStateChanged(before, candidate) || fallbackPolicyChanged(before, candidate) ||
        candidate.subscriptions.size() != before.subscriptions.size())
        return ErrorCode::InvalidInput;
    bool updated{};
    for (std::size_t i = 0; i < before.subscriptions.size(); ++i) {
        const auto& old = before.subscriptions[i];
        const auto& group = candidate.subscriptions[i];
        if (old.id == id) {
            if (old.id != group.id || old.name != group.name ||
                (old.protectedSource != group.protectedSource) != replaceSource ||
                group.updatedAtUtc <= old.updatedAtUtc)
                return ErrorCode::InvalidInput;
            updated = true;
        } else if (old != group) {
            return ErrorCode::InvalidInput;
        }
    }
    if (!updated)
        return ErrorCode::InvalidInput;
    // 旧组外成员不得删除或改写，保留的 ID 不能移组或改变收藏，新成员严格连续编号。
    auto nextId = lastNodeId(before);
    auto prior = before.nodes.begin();
    for (const auto& node : candidate.nodes) {
        while (prior != before.nodes.end() && prior->id < node.id) {
            if (prior->subscriptionId != id)
                return ErrorCode::InvalidInput;
            ++prior;
        }
        if (prior != before.nodes.end() && prior->id == node.id) {
            if (node.subscriptionId != prior->subscriptionId || node.favorite != prior->favorite ||
                node.host != prior->host || node.port != prior->port ||
                node.passwordProtocol != prior->passwordProtocol ||
                node.vless.has_value() != prior->vless.has_value() ||
                (node.subscriptionId != id && node != *prior))
                return ErrorCode::InvalidInput;
            ++prior;
        } else if (node.subscriptionId != id || node.id != ++nextId || node.favorite) {
            return ErrorCode::InvalidInput;
        }
    }
    for (; prior != before.nodes.end(); ++prior)
        if (prior->subscriptionId != id)
            return ErrorCode::InvalidInput;
    ++candidate.versions.catalogRevision;
    return persist(std::move(candidate));
}

std::variant<std::string, ErrorCode> ManualCatalog::checkProfileName(std::string_view name,
                                                                     Time now) {
    if (pending_)
        return ErrorCode::Unconfirmed;
    if (!current_)
        return ErrorCode::Unavailable;
    auto label = domain::newProfileName(name);
    if (!label)
        return ErrorCode::InvalidInput;
    if (std::ranges::any_of(current_->profiles, [&](const auto& profile) {
            return domain::sameProfileName(profile.name, *label);
        }))
        return ErrorCode::Conflict;
    if (current_->profiles.size() >= maxLocalProfiles ||
        current_->versions.catalogRevision == maxRevision || !hasPreviewSlot(now))
        return ErrorCode::Busy;
    return std::move(*label);
}

std::variant<ManualPreview, ErrorCode> ManualCatalog::previewProfile(std::string name,
                                                                     std::string rules, Time now) {
    auto checked = checkProfileName(name, now);
    if (const auto* error = std::get_if<ErrorCode>(&checked))
        return *error;
    const auto count = domain::parseRoutingRules(rules);
    if (!count)
        return ErrorCode::InvalidInput;
    auto& label = std::get<std::string>(checked);
    const auto token = profileTokenBit | (newToken() >> 2);
    const auto bytes = rules.size();
    ProfileCandidate candidate{label, std::move(rules), current_->versions, now + previewLifetime};
    if (!profilePreviews_.emplace(token, std::move(candidate)).second)
        return ErrorCode::Busy;
    return ManualPreview{token, std::move(label), *count, bytes};
}

std::optional<LocalRoutingProfile> ManualCatalog::redeemProfile(std::uint64_t token, Time now,
                                                                std::uint64_t updatedAtUtc) {
    auto entry = profilePreviews_.extract(token);
    if (!entry || !current_ || pending_ || !updatedAtUtc || updatedAtUtc > maxProfileUpdatedAtUtc ||
        entry.mapped().expires <= now || entry.mapped().versions != current_->versions)
        return {};
    return LocalRoutingProfile{current_->versions.catalogRevision + 1,
                               std::move(entry.mapped().name), std::move(entry.mapped().rules),
                               updatedAtUtc};
}

bool ManualCatalog::discard(std::uint64_t token, Time now) {
    if ((token >> 61) == 7) {
        auto entry = replacementPreviews_.extract(token);
        return entry && entry.mapped().expires > now;
    }
    if ((token >> 62) == 3) {
        auto entry = subscriptionPreviews_.extract(token);
        return entry && entry.mapped().expires > now;
    }
    if (token >> 62 == 1) {
        auto entry = profilePreviews_.extract(token);
        return entry && entry.mapped().expires > now;
    }
    auto entry = previews_.extract(token);
    return entry && entry.mapped().expires > now;
}

void ManualCatalog::discardPreviews() noexcept {
    replacementPreviews_.clear();
    subscriptionPreviews_.clear();
    profilePreviews_.clear();
    previews_.clear();
}

std::optional<ErrorCode> ManualCatalog::renameSubscription(std::uint64_t id, std::string_view name,
                                                           CatalogVersions expected) {
    if (auto error = check(expected))
        return error;
    if (id <= 1)
        return ErrorCode::InvalidInput;
    const auto& groups = current_->subscriptions;
    const auto found = std::ranges::find(groups, id, &LocalSubscription::id);
    if (found == groups.end())
        return ErrorCode::InvalidInput;
    auto label = domain::renamedSubscriptionGroup(found->name, name);
    if (!label)
        return ErrorCode::InvalidInput;
    if (containsSubscription(*current_, *label, id))
        return ErrorCode::Conflict;
    if (expected.catalogRevision == maxRevision)
        return ErrorCode::Busy;
    // 从已确认目录复制，调用方无法夹带来源、时间或成员变更。普通 save 仍拒绝改组。
    auto candidate = *current_;
    const auto index = static_cast<std::size_t>(found - groups.begin());
    candidate.subscriptions[index].name = std::move(*label);
    ++candidate.versions.catalogRevision;
    return persist(std::move(candidate));
}

std::variant<LocalCatalog, ErrorCode>
ManualCatalog::prepareSubscriptionDeletion(std::uint64_t id, CatalogVersions expected) const {
    if (auto error = check(expected))
        return *error;
    if (id <= 1 || std::ranges::find(current_->subscriptions, id, &LocalSubscription::id) ==
                       current_->subscriptions.end())
        return ErrorCode::InvalidInput;
    auto candidate = *current_;
    std::erase_if(candidate.subscriptions, [id](const auto& group) { return group.id == id; });
    // 只撤销本组拥有的选择。删除回退出口时保留组外的所选 ID，不能指定替补。
    std::erase_if(candidate.nodes, [&](const auto& node) {
        if (node.subscriptionId != id)
            return false;
        candidate.highestRemovedNodeId = std::max(candidate.highestRemovedNodeId, node.id);
        if (candidate.selected == node.id)
            candidate.selected.reset();
        return true;
    });
    // 只在原范围仍成立时保留授权，绝不把已删除的指定组改成当前组。
    if (!candidate.selected || candidate.fallbackGroupId == id) {
        candidate.fallbackEnabled = false;
        candidate.fallbackGroupId.reset();
    }
    if (expected.catalogRevision == maxRevision ||
        (candidate.selected != current_->selected && expected.runtimeRevision == maxRevision))
        return ErrorCode::Busy;
    return candidate;
}

std::optional<ErrorCode> ManualCatalog::saveSubscriptionDeletion(std::uint64_t id,
                                                                 LocalCatalog candidate) {
    // 在线预检与保存之间可能发生取消或目录变化。重算精确差异，拒绝夹带其他更改。
    const auto prepared = prepareSubscriptionDeletion(id, candidate.versions);
    if (const auto* error = std::get_if<ErrorCode>(&prepared))
        return *error;
    if (std::get<LocalCatalog>(prepared) != candidate)
        return ErrorCode::InvalidInput;
    ++candidate.versions.catalogRevision;
    candidate.versions.runtimeRevision += candidate.selected != current_->selected;
    return persist(std::move(candidate));
}

std::optional<ErrorCode> ManualCatalog::save(LocalCatalog candidate) {
    if (auto error = check(candidate.versions)) {
        return error;
    }
    if (!validFallbackScope(candidate) ||
        candidate.highestRemovedNodeId != current_->highestRemovedNodeId ||
        (!candidate.nodes.empty() && !candidate.selected &&
         (current_->nodes.empty() || current_->selected)))
        return ErrorCode::InvalidInput;
    const bool activating = candidate.activeProfileId != current_->activeProfileId;
    const bool settingDefault = candidate.defaultProfileId != current_->defaultProfileId;
    const bool switchingMode = routeStateChanged(*current_, candidate);
    // 全量清空同步撤权，仍按原清空规则推进版本。其余授权修改必须单独提交。
    const bool changingFallback =
        !candidate.nodes.empty() && fallbackPolicyChanged(*current_, candidate);
    if (activating || settingDefault || switchingMode || changingFallback) {
        if (activating + settingDefault + switchingMode + changingFallback != 1 ||
            !validRouteChange(*current_, candidate) || candidate.profiles != current_->profiles ||
            candidate.nodes != current_->nodes ||
            candidate.subscriptions != current_->subscriptions ||
            candidate.selected != current_->selected)
            return ErrorCode::InvalidInput;
        auto& version = settingDefault ? candidate.versions.catalogRevision
                                       : candidate.versions.runtimeRevision;
        if (version == maxRevision)
            return ErrorCode::Busy;
        ++version;
        return persist(std::move(candidate));
    }
    const bool addProfile = candidate.profiles != current_->profiles;
    if (!validMembershipChange(*current_, candidate))
        return ErrorCode::InvalidInput;
    // 当前只开放追加一个配置，不允许夹带删除、改写或线路变动。
    if (addProfile &&
        (candidate.profiles.size() != current_->profiles.size() + 1 ||
         !std::equal(current_->profiles.begin(), current_->profiles.end(),
                     candidate.profiles.begin()) ||
         candidate.profiles.back().id != current_->versions.catalogRevision + 1 ||
         candidate.nodes != current_->nodes || candidate.selected != current_->selected))
        return ErrorCode::InvalidInput;
    if (candidate.nodes.empty() && !current_->nodes.empty())
        candidate.highestRemovedNodeId = clearedNodeWatermark(*current_);
    candidate.versions.catalogRevision += addProfile || candidate.nodes != current_->nodes;
    candidate.versions.runtimeRevision += candidate.selected != current_->selected;
    return persist(std::move(candidate));
}

std::optional<ErrorCode> ManualCatalog::persist(LocalCatalog candidate) {
    if (!validCatalog(candidate)) {
        return ErrorCode::InvalidInput;
    }
    if (candidate.versions == current_->versions) {
        return {};
    }

    CatalogWrite write{std::to_string(newToken()) + "-" + std::to_string(newToken()),
                       current_->versions, candidate.versions};
    // 先记下核查所需的全部信息。适配器失去回执或异常退出也没有重试写入的窗口。
    pending_.emplace(Pending{std::move(write), std::move(candidate)});
    const auto result = store_->saveCatalog(pending_->write, pending_->candidate);
    finish(result);
    const auto outcome = result == CommitState::Unknown ? reconcile() : result;
    if (outcome == CommitState::Unknown) {
        return ErrorCode::Unconfirmed;
    }
    if (outcome == CommitState::NotCommitted) {
        return ErrorCode::Unavailable;
    }
    return {};
}

void ManualCatalog::finish(CommitState outcome) {
    if (outcome == CommitState::Committed) {
        // 只在写入已确认后记录可接受的旧计划水位。换线只改选择，不会重装成员和规则。
        const auto& next = pending_->candidate;
        if (next.activeProfileId != current_->activeProfileId || next.routeMode != current_->routeMode ||
            (next.versions.catalogRevision != current_->versions.catalogRevision &&
             next.defaultProfileId == current_->defaultProfileId))
            firstPlanRevision_ = next.versions.catalogRevision;
        replacementPreviews_.clear();
        subscriptionPreviews_.clear();
        profilePreviews_.clear();
        lastCommitted_ = std::move(pending_->write);
        current_ = std::move(pending_->candidate);
    }
    if (outcome != CommitState::Unknown) {
        pending_.reset();
    }
}

CommitState ManualCatalog::reconcile() {
    if (!pending_) {
        return CommitState::Unknown;
    }
    const auto outcome = reconcileCommit(*store_, pending_->write);
    finish(outcome);
    return outcome;
}

bool ManualCatalog::verifyPublication(CatalogVersions versions) const {
    if (check(versions))
        return false;
    if (lastCommitted_ && (lastCommitted_->proposed != versions ||
                           reconcileCommit(*store_, *lastCommitted_) != CommitState::Committed))
        return false;
    // 历史回执只能证明提交过。新读事务同时核对内容和水位，不能把旧选择发布成现状。
    return store_->readCatalog() == current_;
}

bool ManualCatalog::settled() const noexcept {
    return !pending_;
}

} // namespace nuclearboat::sdk::application
