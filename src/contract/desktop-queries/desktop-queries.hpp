// M30 · 独立查询与类型化回复。取消只影响该查询，不能撤销写入。
// 验证　desktop-queries.unit-tests.cpp、contract.integration-tests.cpp
#pragma once

#include "desktop-events.hpp"

#include <charconv>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace nuclearboat::contract {

struct GetDesktopSnapshot {
    QueryId queryId;
    ProtocolVersion protocolVersion{};

    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && queryId.valid();
    }
};

struct GetRequestResult {
    QueryId queryId;
    SdkInstanceId sdkInstanceId;
    RequestId requestId;
    ProtocolVersion protocolVersion{};

    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && queryId.valid() && sdkInstanceId.valid() &&
               requestId.valid();
    }
};

struct GetConnectionDetails {
    QueryId queryId;
    SdkInstanceId sdkInstanceId;
    RuntimeGeneration runtimeGeneration;
    ProtocolVersion protocolVersion{};
    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && queryId.valid() && sdkInstanceId.valid() &&
               runtimeGeneration.valid();
    }
};

struct ConnectionDetails {
    NodeId selectedNodeId;
    // 入口在线且策略为直连时，没有代理出口。所选目标仍可用于切回代理。
    std::optional<NodeId> activeNodeId;
    RuntimeGeneration runtimeGeneration;
    RouteMode routeMode{RouteMode::profile};
    std::uint64_t elapsedSeconds{};
    std::optional<NodeId> previousNodeId{};
    std::uint16_t localHttpPort{}; // 仅本代显式 HTTP 入口，零表示无此事实。
};

// 目的地仅参与本地预测，禁止持久化、写日志或透传给内核。
struct PredictDomainRoute {
    QueryId queryId;
    SdkInstanceId sdkInstanceId;
    std::uint64_t profileId;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    std::string destination;
    ProtocolVersion protocolVersion{};
    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && queryId.valid() && sdkInstanceId.valid() &&
               profileId && catalogRevision.valid() && runtimeRevision.valid() &&
               !destination.empty() && destination.size() <= 4096 &&
               destination.find('\0') == std::string::npos;
    }
};

enum class PredictedRoute { proxy, direct, reject, unknown };
struct DomainRoutePrediction {
    std::uint64_t profileId;
    CatalogRevision catalogRevision;
    RuntimeRevision runtimeRevision;
    RouteMode routeMode;
    std::uint32_t ruleLine{};
    PredictedRoute matched{PredictedRoute::unknown};
    PredictedRoute effective{PredictedRoute::unknown};
    std::string host{}; // 仅用于结果和复测，不含端口、路径、凭据或查询串。

    [[nodiscard]] bool valid() const {
        if (!profileId || !catalogRevision.valid() || !runtimeRevision.valid() ||
            (routeMode != RouteMode::profile && routeMode != RouteMode::proxy &&
             routeMode != RouteMode::direct))
            return false;
        if (!ruleLine)
            return host.empty() && matched == PredictedRoute::unknown &&
                   effective == PredictedRoute::unknown;
        if (host.empty() || host.size() > 253 ||
            host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") != std::string::npos)
            return false;
        if (matched != PredictedRoute::proxy && matched != PredictedRoute::direct &&
            matched != PredictedRoute::reject)
            return false;
        return effective == (routeMode == RouteMode::proxy    ? PredictedRoute::proxy
                             : routeMode == RouteMode::direct ? PredictedRoute::direct
                                                              : matched);
    }
};

struct GetRoutingProfile {
    QueryId queryId;
    SdkInstanceId sdkInstanceId;
    std::uint64_t profileId;
    CatalogRevision catalogRevision;
    ProtocolVersion protocolVersion{};
    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && queryId.valid() && sdkInstanceId.valid() &&
               profileId && catalogRevision.valid();
    }
};

// 只含已校验的有序规则，不返回远程来源或文件路径。
struct RoutingProfileDetails {
    std::uint64_t profileId;
    CatalogRevision catalogRevision;
    std::string name;
    std::vector<std::string> rules;
};

struct GetNodeDetails {
    QueryId queryId;
    SdkInstanceId sdkInstanceId;
    CatalogRevision catalogRevision;
    NodeId nodeId;
    ProtocolVersion protocolVersion{};
    bool forEditing{};

    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && queryId.valid() && sdkInstanceId.valid() &&
               catalogRevision.valid() && nodeId.valid();
    }
};

// 详情只含允许展示的事实。未提供传输选项与显式关闭是不同值。
struct VlessOptions {
    bool tls{true};
    bool vision{};
    bool multiplex{};
    bool tcpFastOpen{};
    bool xudp{}; // 兼容旧库的编辑回读，新输入不可启用。
    bool operator==(const VlessOptions&) const = default;
};

// HTTP 和 SOCKS5 均可匿名或提供成对的用户名与密码，Shadowsocks 和 Trojan 只允许单独密码。
enum class PasswordProtocol { Http, Socks5, ShadowsocksAes128Gcm, TrojanTls };
struct EditableEndpoint {
    std::string host;
    int port;
    bool authenticated;
    std::optional<VlessOptions> vless{};
    PasswordProtocol passwordProtocol{PasswordProtocol::Http};
    std::string certificateName{};
};

struct NodeDetails {
    CatalogRevision catalogRevision;
    GroupId groupId;
    std::string groupName;
    NodeSummary node;
    std::optional<bool> udpForwarding{};
    std::optional<bool> tcpFastOpen{};
    std::optional<EditableEndpoint> editor{};
};

struct RoutingProfileFile {
    FileToken fileToken;
};

enum class NodeListConflictPolicy { skip, overwriteProtocol, autoRename };

struct NodeListFile {
    FileToken fileToken;
    NodeListConflictPolicy conflictPolicy{NodeListConflictPolicy::skip};
};

// 模拟接收限于 SDK 的固定样例，不能指定文件、设备或地址。
struct DemoListSample {
    NodeListConflictPolicy conflictPolicy{NodeListConflictPolicy::skip};
};

struct SubscriptionReplacement {
    SubscriptionId subscriptionId;
    std::string url;
};

// 只用于本次预览。旧端不识别来源时必须拒绝，不能当作免认证节点。
struct ManualPasswordNode {
    std::string host;
    int port;
    std::string remark;
    std::string username;
    std::string password;
    PasswordProtocol passwordProtocol{PasswordProtocol::Http};
    std::string certificateName{};
    bool tcpFastOpen{};
};
using AuthenticatedHttp = ManualPasswordNode;

// 独立来源，旧客户端不会把更新误解析成新增。
struct EditPasswordNode {
    NodeId nodeId;
    CatalogRevision revision;
    ManualPasswordNode fields;
    bool favorite;
};
using EditHttpNode = EditPasswordNode;

struct ManualVless {
    std::string host;
    int port;
    std::string remark;
    std::string uuid;
    VlessOptions options;
    struct Target {
        NodeId id;
        CatalogRevision revision;
        bool favorite;
    };
    std::optional<Target> edit{};
    std::string certificateName{};
};

struct NewRoutingProfile {
    std::string name;
    std::string rules;
};

// 两种远程预览共用输入边界。地址只随查询交付，不能用作默认名称或回复字段。
namespace query_detail {
inline bool validText(std::string_view input) noexcept;
[[nodiscard]] inline bool validHttpsUrl(std::string_view url) noexcept {
    constexpr std::string_view scheme = "https://";
    if (url.size() <= scheme.size() || url.size() > 4096 || url.find_first_of(" #\\") != url.npos ||
        !validText(url))
        return false;
    for (std::size_t i = 0; i < scheme.size(); ++i) {
        const auto c = url[i];
        if ((c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) != scheme[i])
            return false;
    }
    auto address = std::string_view{url}.substr(scheme.size());
    const auto authority = address.substr(0, address.find_first_of("/?"));
    if (authority.empty() || authority.find('@') != authority.npos)
        return false;
    // M30 拒绝畸形转义和隐藏控制字节。完整目标和每次跳转仍由读取端核实。
    for (auto pos = address.find('%'); pos != address.npos; pos = address.find('%', pos + 3)) {
        if (address.size() - pos < 3)
            return false;
        const auto* end = address.data() + pos + 3;
        unsigned byte{};
        if (std::from_chars(end - 2, end, byte, 16).ptr != end || byte < 0x20 || byte == 0x7f ||
            byte == '\\')
            return false;
    }
    const auto colon = authority.rfind(':');
    if (authority.starts_with('[')) {
        const auto close = authority.find(']');
        if (close == authority.npos || close <= 1)
            return false;
        if (close + 1 == authority.size())
            return true;
        if (close + 1 != colon)
            return false;
    } else if (authority.find_first_of("[]") != authority.npos || colon == 0 ||
               authority.find(':') != colon) {
        return false;
    }
    if (colon == authority.npos)
        return true;
    const auto* end = authority.data() + authority.size();
    unsigned port{};
    const auto parsed = std::from_chars(authority.data() + colon + 1, end, port);
    return parsed.ec == std::errc{} && parsed.ptr == end && port > 0 && port <= 65535;
}

[[nodiscard]] inline bool validText(std::string_view input) noexcept {
    while (!input.empty()) {
        const auto first = static_cast<unsigned char>(input.front());
        input.remove_prefix(1);
        if (first < 0x20 || first == 0x7f)
            return false;
        if (first < 0x80)
            continue;
        const std::size_t tail = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (first < 0xc2 || first > 0xf4 || input.size() < tail)
            return false;
        const auto second = static_cast<unsigned char>(input.front());
        if ((first == 0xc2 && second < 0xa0) || (first == 0xe0 && second < 0xa0) ||
            (first == 0xed && second >= 0xa0) || (first == 0xf0 && second < 0x90) ||
            (first == 0xf4 && second >= 0x90))
            return false;
        for (std::size_t i = 0; i < tail; ++i)
            if ((static_cast<unsigned char>(input[i]) & 0xc0) != 0x80)
                return false;
        input.remove_prefix(tail);
    }
    return true;
}
} // namespace query_detail

struct RemoteRoutingProfile {
    std::string name;
    std::string url;

    [[nodiscard]] bool valid() const noexcept {
        return name.size() <= 128 && name.find_first_not_of(' ') != name.npos &&
               name.find_first_of("/\\:\"<>|?*") == name.npos && query_detail::validText(name) &&
               query_detail::validHttpsUrl(url);
    }
};

struct SubscriptionSource {
    std::string name;
    std::string url;
    std::string userAgent;
    std::string filter;
    std::uint32_t limit{500};

    [[nodiscard]] bool valid() const noexcept {
        if (limit < 1 || limit > 500 || name.size() > 128 || filter.size() > 128 ||
            userAgent.size() > 256 || name.find("://") != name.npos ||
            !query_detail::validText(name) || !query_detail::validText(filter) ||
            !query_detail::validHttpsUrl(url))
            return false;
        for (unsigned char c : userAgent)
            if (c < 0x20 || c > 0x7e)
                return false;
        return true;
    }
};

using ImportSource = std::variant<RoutingProfileFile, NodeListFile, SubscriptionReplacement,
                                  ManualPasswordNode, EditPasswordNode, ManualVless, DemoListSample,
                                  NewRoutingProfile, RemoteRoutingProfile, SubscriptionSource>;

// 旧版手动 HTTP 保持原有字段顺序。扩展来源不能混入可被旧版识别的主机和端口。
struct PreviewImport {
    QueryId queryId;
    SdkInstanceId sdkInstanceId;
    std::string host{};
    int port{};
    std::string remark{};
    ProtocolVersion protocolVersion{};
    std::optional<ImportSource> source{};

    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && queryId.valid() && sdkInstanceId.valid();
    }

    [[nodiscard]] const ManualPasswordNode* passwordFields() const {
        if (!source)
            return nullptr;
        if (auto* edit = std::get_if<EditPasswordNode>(&*source))
            return &edit->fields;
        return std::get_if<ManualPasswordNode>(&*source);
    }
    [[nodiscard]] bool isManualHttp() const {
        const auto* fields = passwordFields();
        return !source || (fields && fields->passwordProtocol == PasswordProtocol::Http);
    }

    [[nodiscard]] std::optional<NodeListConflictPolicy> demoConflictPolicy() const {
        if (source) {
            if (const auto* list = std::get_if<NodeListFile>(&*source))
                return list->conflictPolicy;
            if (const auto* sample = std::get_if<DemoListSample>(&*source))
                return sample->conflictPolicy;
        }
        return {};
    }

    // 这里只核对输入形状。文件授权、改址权限和读取范围由相应用例与适配器核实。
    [[nodiscard]] bool validPayload() const {
        if (!source) {
            return !host.empty() && host.size() <= 253 && port >= 1 && port <= 65535 &&
                   remark.size() <= 128;
        }
        if (!host.empty() || port != 0 || !remark.empty()) {
            return false;
        }
        if (const auto* remote = std::get_if<RemoteRoutingProfile>(&*source))
            return remote->valid();
        if (const auto* subscription = std::get_if<SubscriptionSource>(&*source))
            return subscription->valid();
        if (const auto* profile = std::get_if<NewRoutingProfile>(&*source)) {
            return profile->name.size() <= 128 && profile->rules.size() <= 32 * 1024 &&
                   profile->name.find_first_not_of(" \t\r\n") != std::string::npos &&
                   profile->name.find_first_of("/\\\r\n\0", 0, 5) == std::string::npos &&
                   profile->rules.find_first_not_of(" \t\r\n") != std::string::npos &&
                   profile->rules.find('\0') == std::string::npos;
        }
        const auto validIdentity = [](std::string_view name, bool tls) {
            if (name.empty())
                return true;
            return tls && name.size() <= 253 && name.find('.') != name.npos &&
                   name.find_first_not_of(
                       "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-.") ==
                       name.npos;
        };
        if (const auto* value = std::get_if<ManualVless>(&*source)) {
            return validIdentity(value->certificateName, value->options.tls) &&
                   !value->options.xudp && !value->host.empty() && value->host.size() <= 253 &&
                   value->port > 0 && value->port <= 65535 && value->remark.size() <= 128 &&
                   (value->uuid.size() == 36 || (value->edit && value->uuid.empty())) &&
                   (!value->edit || (value->edit->id.valid() && value->edit->revision.valid())) &&
                   (!value->options.vision || (value->options.tls && !value->options.multiplex));
        }
        const auto* edit = std::get_if<EditPasswordNode>(&*source);
        if (edit && (!edit->nodeId.valid() || !edit->revision.valid()))
            return false;
        if (auto node = passwordFields()) {
            const bool socks5 = node->passwordProtocol == PasswordProtocol::Socks5;
            const bool singlePassword =
                node->passwordProtocol == PasswordProtocol::ShadowsocksAes128Gcm ||
                node->passwordProtocol == PasswordProtocol::TrojanTls;
            if (!socks5 && !singlePassword && node->passwordProtocol != PasswordProtocol::Http)
                return false;
            const bool omitCredentials =
                (edit || socks5 ||
                 (node->passwordProtocol == PasswordProtocol::Http && node->tcpFastOpen)) &&
                node->username.empty() && node->password.empty();
            const auto field = [](const std::string& text) {
                return !text.empty() && text.size() <= 128 &&
                       text.find_first_of("\r\n\0", 0, 3) == text.npos;
            };
            return validIdentity(node->certificateName,
                                 node->passwordProtocol == PasswordProtocol::TrojanTls) &&
                   !node->host.empty() && node->host.size() <= 253 && node->port >= 1 &&
                   node->port <= 65535 && node->remark.size() <= 128 &&
                   (omitCredentials ||
                    ((singlePassword ? node->username.empty()
                                     : (field(node->username) &&
                                        node->username.find(':') == std::string::npos)) &&
                     field(node->password)));
        }
        if (auto profile = std::get_if<RoutingProfileFile>(&*source)) {
            return profile->fileToken.valid();
        }
        if (auto policy = demoConflictPolicy()) {
            const auto* list = std::get_if<NodeListFile>(&*source);
            return (!list || list->fileToken.valid()) &&
                   (*policy == NodeListConflictPolicy::skip ||
                    *policy == NodeListConflictPolicy::overwriteProtocol ||
                    *policy == NodeListConflictPolicy::autoRename);
        }
        auto replacement = std::get_if<SubscriptionReplacement>(&*source);
        return replacement && replacement->subscriptionId.value > 1 &&
               query_detail::validHttpsUrl(replacement->url);
    }
};

struct DemoListSummary {
    PreviewToken token;
    std::uint32_t added;
    std::uint32_t overwritten;
    std::uint32_t skipped;
    std::uint32_t renamed;
};

struct RoutingProfilePreview {
    PreviewToken token;
    std::string name;
    std::uint32_t ruleCount;
    std::uint64_t sizeBytes;
};

struct SubscriptionPreview {
    PreviewToken token;
    std::string name;
    std::uint32_t nodeCount;
};

struct ImportPreview {
    PreviewToken token;
    std::string name;
    // 演示凭据只存在于独立摘要内，不能向旧版调用方暴露手动导入令牌。
    std::optional<std::uint32_t> demoNodeCount{};
    std::optional<DemoListSummary> demoList{};
    std::optional<RoutingProfilePreview> routingProfile{};
    std::optional<SubscriptionPreview> subscription{};

    [[nodiscard]] bool validSubscription() const {
        return !token.valid() && name.empty() && !demoNodeCount && !demoList && !routingProfile &&
               subscription && (subscription->token.value >> 62) == 3 &&
               subscription->nodeCount > 0 && subscription->nodeCount <= 500 &&
               subscription->name.size() <= 128 &&
               subscription->name.find_first_not_of(' ') != std::string::npos &&
               subscription->name.find("://") == std::string::npos &&
               query_detail::validText(subscription->name);
    }

    [[nodiscard]] bool validRoutingProfile() const {
        return !token.valid() && name.empty() && !demoNodeCount && !demoList && !subscription &&
               routingProfile && (routingProfile->token.value >> 62) == 1 &&
               !routingProfile->name.empty() && routingProfile->name.size() <= 128 &&
               routingProfile->name.find_first_of("/\\\r\n\0", 0, 5) == std::string::npos &&
               routingProfile->ruleCount > 0 && routingProfile->ruleCount <= 512 &&
               routingProfile->sizeBytes > 0 && routingProfile->sizeBytes <= 32 * 1024;
    }

    [[nodiscard]] bool validDemoNodeList() const {
        if (token.valid() || !name.empty() || routingProfile || subscription || !demoNodeCount ||
            *demoNodeCount < 1 || *demoNodeCount > 500 || !demoList ||
            (demoList->token.value >> 62) != 2)
            return false;
        const auto total =
            std::uint64_t{demoList->added} + demoList->overwritten + demoList->skipped;
        return total == *demoNodeCount && demoList->renamed <= demoList->added;
    }
};

template <class Result> struct QueryReply {
    QueryId queryId;
    SdkInstanceId sdkInstanceId;
    std::variant<Result, PublicError> result;
    ProtocolVersion protocolVersion{};
};
using SnapshotReply = QueryReply<DesktopSnapshot>;
using RequestResultReply = QueryReply<RequestResult>;
using ConnectionDetailsReply = QueryReply<ConnectionDetails>;
using NodeDetailsReply = QueryReply<NodeDetails>;
using PreviewReply = QueryReply<ImportPreview>;

// 查询错误只关联 queryId。换实例后，旧请求只能得到无法确认的 instanceChanged。
[[nodiscard]] inline bool validRequestResultReply(const GetRequestResult& query,
                                                  const RequestResultReply& reply) {
    if (!query.validEnvelope() || !reply.protocolVersion.supported() ||
        query.queryId != reply.queryId || !reply.sdkInstanceId.valid()) {
        return false;
    }
    if (auto error = std::get_if<PublicError>(&reply.result)) {
        return error->valid() && !error->requestId;
    }
    auto result = std::get_if<RequestResult>(&reply.result);
    const bool instanceChanged = query.sdkInstanceId != reply.sdkInstanceId;
    if (!result || result->requestId != query.requestId ||
        instanceChanged != (result->status == RequestStatus::instanceChanged)) {
        return false;
    }
    switch (result->status) {
    case RequestStatus::pending:
        return result->validPending();
    case RequestStatus::succeeded:
    case RequestStatus::failed:
    case RequestStatus::cancelled:
        return result->validTerminal();
    case RequestStatus::expired:
    case RequestStatus::unknown:
    case RequestStatus::instanceChanged:
        return !result->operationKind && !result->cancellable && !result->error &&
               !result->eventSequence && !result->operationId && !result->targetNodeId &&
               !result->batchId && !result->targetSubscriptionId && !result->targetProfileId &&
               !result->targetRouteMode && result->targetNodeIds.empty() &&
               result->refreshResults.empty() && !result->nodeListExport &&
               !result->clearedLogCount;
    }
    return false;
}

class QueryHandle {
public:
    QueryHandle() = default;
    QueryHandle(QueryId id, std::function<void()> cancel)
        : queryId_(id), waiting_(std::move(cancel)) {}
    [[nodiscard]] QueryId queryId() const { return queryId_; }
    void cancel() noexcept { waiting_.release(); }

private:
    QueryId queryId_;
    Subscription waiting_;
};

// DATA-01 · 游标由实例签发，不能据记录位置猜出其他类别的游标。
struct ListProxyLogs {
    QueryId queryId;
    SdkInstanceId sdkInstanceId;
    std::uint64_t cursor{};
    std::uint32_t pageSize{20};
    ProtocolVersion protocolVersion{};
    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && queryId.valid() && sdkInstanceId.valid() &&
               pageSize && pageSize <= 100;
    }
};
struct ListDnsLogs {
    QueryId queryId;
    SdkInstanceId sdkInstanceId;
    std::uint64_t cursor{};
    std::uint32_t pageSize{20};
    ProtocolVersion protocolVersion{};
    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && queryId.valid() && sdkInstanceId.valid() &&
               pageSize && pageSize <= 100;
    }
};
enum class ActivityResult { proxied, direct, rejected, resolved, failed };
struct ActivityLogRow {
    std::uint64_t observedAtUtcMs{};
    ActivityResult result{};
    std::uint32_t durationMs{};
    bool operator==(const ActivityLogRow&) const = default;
};
struct ActivityLogPage {
    LogCategory category{};
    bool available{};
    std::vector<ActivityLogRow> rows{};
    std::uint64_t nextCursor{};
    std::optional<ClearToken> clearToken{};
    [[nodiscard]] bool valid() const noexcept {
        if (category != LogCategory::proxy && category != LogCategory::dns)
            return false;
        if (!available || rows.empty())
            return rows.empty() && !nextCursor && !clearToken;
        if (rows.size() > 100 || (clearToken && (rows.empty() || !clearToken->valid())))
            return false;
        for (const auto& row : rows) {
            if (!row.observedAtUtcMs || row.observedAtUtcMs > 253402300799999ULL ||
                row.durationMs > 3600000)
                return false;
            using enum ActivityResult;
            if (row.result == failed)
                continue;
            if (category == LogCategory::dns
                    ? row.result != resolved
                    : row.result != direct && row.result != proxied && row.result != rejected)
                return false;
        }
        return true;
    }
};
using ActivityLogReply = QueryReply<ActivityLogPage>;

// DATA-04 · 同一份回复同时给出所选范围的总量与分时数据，未采集和实测零值分开。
enum class TrafficRange { today, lastSevenDays };

struct GetTrafficStats {
    QueryId queryId;
    SdkInstanceId sdkInstanceId;
    TrafficRange range{};
    ProtocolVersion protocolVersion{};
    [[nodiscard]] bool validEnvelope() const {
        return protocolVersion.supported() && queryId.valid() && sdkInstanceId.valid() &&
               (range == TrafficRange::today || range == TrafficRange::lastSevenDays);
    }
};

struct TrafficBucket {
    std::uint64_t uploadBytes{}, downloadBytes{};
    bool measured{}, gap{};
    bool operator==(const TrafficBucket&) const = default;
};

struct TrafficStats {
    TrafficRange range{};
    bool available{};
    std::uint64_t startUtcHour{};
    int utcOffsetHours{};
    std::uint64_t uploadBytes{}, downloadBytes{};
    std::vector<TrafficBucket> buckets{};
    [[nodiscard]] bool valid() const noexcept {
        if (range != TrafficRange::today && range != TrafficRange::lastSevenDays)
            return false;
        if (!available)
            return !startUtcHour && !utcOffsetHours && !uploadBytes && !downloadBytes &&
                   buckets.empty();
        const bool today = range == TrafficRange::today;
        constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
        // 先对 UTC 小时取余，再加带符号偏移，避免西区午夜下溢。
        if (utcOffsetHours < -12 || utcOffsetHours > 14 ||
            (static_cast<int>(startUtcHour % 24) + utcOffsetHours) % 24 != 0 ||
            startUtcHour > maximum - (today ? 24 : 168) || buckets.size() != (today ? 24u : 7u))
            return false;
        std::uint64_t upload{}, download{};
        for (const auto& bucket : buckets) {
            if ((!bucket.measured && (bucket.uploadBytes || bucket.downloadBytes)) ||
                bucket.uploadBytes > maximum - upload || bucket.downloadBytes > maximum - download)
                return false;
            upload += bucket.uploadBytes;
            download += bucket.downloadBytes;
        }
        return upload == uploadBytes && download == downloadBytes;
    }
};
using TrafficStatsReply = QueryReply<TrafficStats>;

class DesktopQueries {
public:
    virtual ~DesktopQueries() = default;
    [[nodiscard]] virtual QueryHandle runQuery(GetTrafficStats query,
                                               std::function<void(TrafficStatsReply)> receive) {
        if (receive)
            receive({query.queryId, query.sdkInstanceId, TrafficStats{query.range}});
        return {};
    }
    [[nodiscard]] virtual QueryHandle runQuery(ListProxyLogs query,
                                               std::function<void(ActivityLogReply)> receive) {
        if (receive)
            receive(
                {query.queryId, query.sdkInstanceId, ActivityLogPage{LogCategory::proxy, false}});
        return {};
    }
    [[nodiscard]] virtual QueryHandle runQuery(ListDnsLogs query,
                                               std::function<void(ActivityLogReply)> receive) {
        if (receive)
            receive({query.queryId, query.sdkInstanceId, ActivityLogPage{LogCategory::dns, false}});
        return {};
    }
    // 所有者保留句柄至收到回复。取消与交付只有先到者生效。
    // 业务结果异步交付，读取与通知额度同时耗尽时允许同步拒绝。
    [[nodiscard]] virtual QueryHandle runQuery(GetDesktopSnapshot query,
                                               std::function<void(SnapshotReply)> receive) = 0;
    [[nodiscard]] virtual QueryHandle runQuery(GetRequestResult query,
                                               std::function<void(RequestResultReply)> receive) = 0;
    // 老端口未装配时立即拒绝，不以选中节点冒充实际出口。
    [[nodiscard]] virtual QueryHandle
    runQuery(GetConnectionDetails query, std::function<void(ConnectionDetailsReply)> receive) {
        if (receive)
            receive({query.queryId, query.sdkInstanceId,
                     PublicError{"unsupported", "connection", false, "reload",
                                 OperationId{query.queryId.value}}});
        return {};
    }
    [[nodiscard]] virtual QueryHandle
    runQuery(PredictDomainRoute query,
             std::function<void(QueryReply<DomainRoutePrediction>)> receive) {
        if (receive)
            receive({query.queryId, query.sdkInstanceId,
                     PublicError{"FEATURE.UNSUPPORTED", "prediction", false, "reload",
                                 OperationId{query.queryId.value}}});
        return {};
    }
    [[nodiscard]] virtual QueryHandle
    runQuery(GetRoutingProfile query,
             std::function<void(QueryReply<RoutingProfileDetails>)> receive) {
        if (receive)
            receive({query.queryId, query.sdkInstanceId,
                     PublicError{"FEATURE.UNSUPPORTED", "profile", false, "reload",
                                 OperationId{query.queryId.value}}});
        return {};
    }
    [[nodiscard]] virtual QueryHandle runQuery(GetNodeDetails query,
                                               std::function<void(NodeDetailsReply)> receive) = 0;
    [[nodiscard]] virtual QueryHandle runQuery(PreviewImport query,
                                               std::function<void(PreviewReply)> receive) = 0;
};

} // namespace nuclearboat::contract
