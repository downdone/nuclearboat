// M27 · 去重、终态与可靠补发。慢接收方只影响自己的有界队列。
// 验证　desktop-state-stream.unit-tests.cpp、B05-sdk-application-to-contract.integration-tests.cpp
#include "desktop-state-stream.hpp"

#include "error-codes.hpp"
#include "subscription-nodes.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <limits>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace nuclearboat::sdk::application {
using namespace contract;
using foundation::ErrorCode;
using foundation::stableCode;
namespace {

SdkInstanceId newInstance() {
    std::random_device source;
    std::uniform_int_distribution<std::uint64_t> id(1);
    return SdkInstanceId{id(source)};
}

PublicError rejected(std::string_view code, std::uint64_t sequence, RequestId request) {
    return {std::string{code},
            "validate",
            false,
            "reload",
            OperationId{sequence},
            request.valid() ? std::optional{request} : std::nullopt};
}

bool endsStream(const DesktopEvent& event) {
    return std::holds_alternative<ResyncRequired>(event.payload) ||
           std::holds_alternative<PublicError>(event.payload);
}

// 在 registryMutex_ 下读取同一发布点。已受理的提前恢复独占本次日程的完成权。
std::optional<RequestId> pendingResume(const DesktopSnapshot& snapshot, const auto& requests) {
    for (const auto id : snapshot.pendingRequestIds)
        if (std::holds_alternative<ResumeConnection>(requests.at(id).payload))
            return id;
    return {};
}

void publishConnected(DesktopSnapshot& next, RuntimeGeneration generation) {
    next.runtimeGeneration = generation;
    next.connectionEnabled = true;
    next.connectedAtUnixMs =
        static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::system_clock::now().time_since_epoch())
                                       .count());
    next.activeNodeId = next.routeMode == RouteMode::direct ? std::nullopt : next.selectedNodeId;
    next.connectionState = ConnectionState::on;
    next.proxyLeaseState = ProxyLeaseState::held;
}

bool validResumeOutcome(std::optional<RuntimeGeneration> generation,
                        std::optional<std::string_view> error) {
    if (generation)
        return generation->valid() && !error;
    return error == stableCode(ErrorCode::Unavailable) ||
           error == stableCode(ErrorCode::Unconfirmed) ||
           error == stableCode(ErrorCode::Cancelled) ||
           error == stableCode(ErrorCode::StaleCatalog) ||
           error == stableCode(ErrorCode::StaleRuntime);
}

// 存储层不投影测量信息，比较持久字段后才可继承同一组的实时结果。
bool sameGroupContent(const NodeGroup& prior, const NodeGroup& current) {
    return current.groupId == prior.groupId && current.subscriptionId == prior.subscriptionId &&
           current.updatedAtUtc == prior.updatedAtUtc &&
           std::equal(current.nodes.begin(), current.nodes.end(), prior.nodes.begin(),
                      prior.nodes.end(), [](const NodeSummary& a, const NodeSummary& b) {
                          return a.nodeId == b.nodeId && a.displayName == b.displayName &&
                                 a.protocolSummary == b.protocolSummary && a.favorite == b.favorite;
                      });
}

// 本地组位于所有订阅之前。比较时仅允许新增的最后一个 HTTP 节点，旧行保留测量。
bool projectOnlineAppend(const DesktopSnapshot& prior, DesktopStateStream::CatalogProjection& next,
                         bool committed) {
    if (next.catalogRevision.value != prior.catalogRevision.value + (committed ? 1u : 0u) ||
        next.runtimeRevision != prior.runtimeRevision ||
        next.selectedNodeId != prior.selectedNodeId ||
        next.routingProfiles != prior.routingProfiles ||
        next.defaultRoutingProfileId != prior.defaultRoutingProfileId ||
        next.activeRoutingProfileId != prior.activeRoutingProfileId)
        return false;

    const bool local = !prior.nodeGroups.empty() && !prior.nodeGroups.front().subscriptionId;
    const std::size_t offset = committed && !local ? 1u : 0u;
    if (next.nodeGroups.size() != prior.nodeGroups.size() + offset)
        return false;
    std::optional<NodeSummary> addition;
    if (committed) {
        auto& first = next.nodeGroups.front();
        if (first.groupId != GroupId{1} || first.subscriptionId || first.updatedAtUtc ||
            first.nodes.size() != (local ? prior.nodeGroups.front().nodes.size() : 0u) + 1)
            return false;
        addition = std::move(first.nodes.back());
        first.nodes.pop_back();
        if (!addition->nodeId.valid() || addition->displayName.empty() ||
            addition->protocolSummary != "HTTP" ||
            std::ranges::any_of(prior.nodeGroups, [&](const auto& group) {
                return std::ranges::find(group.nodes, addition->nodeId, &NodeSummary::nodeId) !=
                       group.nodes.end();
            }))
            return false;
    }
    for (std::size_t i = 0; i < prior.nodeGroups.size(); ++i) {
        auto& current = next.nodeGroups[i + offset];
        const auto& old = prior.nodeGroups[i];
        if (old.displayName != current.displayName || !sameGroupContent(old, current))
            return false;
        current = old;
    }
    if (addition)
        next.nodeGroups.front().nodes.push_back(std::move(*addition));
    return true;
}

// 在线和离线订阅都只允许新增一个完整组。查证未提交时必须读回原组与原版本。
bool projectSubscriptionAppend(const DesktopSnapshot& prior,
                               DesktopStateStream::CatalogProjection& next, bool committed) {
    const bool first = committed && prior.nodeGroups.empty();
    if (next.catalogRevision.value != prior.catalogRevision.value + (committed ? 1u : 0u) ||
        next.runtimeRevision.value != prior.runtimeRevision.value + (first ? 1u : 0u) ||
        next.nodeGroups.size() != prior.nodeGroups.size() + (committed ? 1u : 0u) ||
        next.routingProfiles != prior.routingProfiles ||
        next.defaultRoutingProfileId != prior.defaultRoutingProfileId ||
        next.activeRoutingProfileId != prior.activeRoutingProfileId ||
        (!first && next.selectedNodeId != prior.selectedNodeId))
        return false;
    if (committed) {
        const auto& added = next.nodeGroups.back();
        if (!added.subscriptionId || !added.subscriptionId->valid() ||
            added.subscriptionId->value != added.groupId.value || added.displayName.empty() ||
            !added.updatedAtUtc || added.nodes.empty() ||
            (first && next.selectedNodeId != added.nodes.front().nodeId))
            return false;
        std::unordered_set<std::uint64_t> ids;
        for (const auto& node : added.nodes)
            if (!node.nodeId.valid() || !ids.insert(node.nodeId.value).second)
                return false;
        for (const auto& old : prior.nodeGroups)
            if (old.groupId == added.groupId ||
                std::ranges::any_of(
                    old.nodes, [&](const auto& node) { return ids.contains(node.nodeId.value); }))
                return false;
    }
    for (std::size_t i = 0; i < prior.nodeGroups.size(); ++i) {
        const auto& old = prior.nodeGroups[i];
        auto& current = next.nodeGroups[i];
        if (!sameGroupContent(old, current) || old.displayName != current.displayName)
            return false;
        current = old;
    }
    return true;
}

// 删除只允许失去目标组。重载不能改变其它组、选择或测量，也不能默选下一行。
bool projectDeletion(const DesktopSnapshot& prior, DesktopStateStream::CatalogProjection& next,
                     SubscriptionId target, bool committed) {
    if (next.catalogRevision.value != prior.catalogRevision.value + (committed ? 1u : 0u) ||
        next.nodeGroups.size() + (committed ? 1u : 0u) != prior.nodeGroups.size() ||
        next.routingProfiles != prior.routingProfiles ||
        next.defaultRoutingProfileId != prior.defaultRoutingProfileId ||
        next.activeRoutingProfileId != prior.activeRoutingProfileId)
        return false;
    bool found = false;
    auto selected = prior.selectedNodeId;
    auto out = next.nodeGroups.begin();
    for (const auto& group : prior.nodeGroups) {
        if (group.subscriptionId == target) {
            if (found)
                return false;
            found = true;
            if (committed) {
                for (const auto& node : group.nodes) {
                    if (prior.activeNodeId == node.nodeId ||
                        (prior.connectionEnabled && selected == node.nodeId))
                        return false;
                    if (selected == node.nodeId)
                        selected.reset();
                }
                continue;
            }
        }
        if (out == next.nodeGroups.end() || out->displayName != group.displayName ||
            !sameGroupContent(group, *out))
            return false;
        *out++ = group;
    }
    return found && next.selectedNodeId == selected &&
           next.runtimeRevision.value ==
               prior.runtimeRevision.value + (selected != prior.selectedNodeId ? 1u : 0u);
}

// 常规提交和回执核查复用同一读回约束。领域只负责规范化，测量由发布方保留。
bool projectRename(const DesktopSnapshot& prior, DesktopStateStream::CatalogProjection& readback,
                   const RenameNodeSubscription& request, bool committed) {
    if (request.catalogRevision != prior.catalogRevision ||
        request.runtimeRevision != prior.runtimeRevision ||
        readback.catalogRevision.value != prior.catalogRevision.value + (committed ? 1u : 0u) ||
        readback.runtimeRevision != prior.runtimeRevision ||
        readback.selectedNodeId != prior.selectedNodeId ||
        readback.nodeGroups.size() != prior.nodeGroups.size() ||
        readback.routingProfiles != prior.routingProfiles ||
        readback.defaultRoutingProfileId != prior.defaultRoutingProfileId ||
        readback.activeRoutingProfileId != prior.activeRoutingProfileId)
        return false;
    bool found = false;
    for (std::size_t i = 0; i < prior.nodeGroups.size(); ++i) {
        const auto& old = prior.nodeGroups[i];
        auto& next = readback.nodeGroups[i];
        if (!sameGroupContent(old, next))
            return false;
        const bool target = old.subscriptionId == request.subscriptionId;
        if (target && found)
            return false;
        found |= target;
        if (target && committed) {
            const auto name =
                domain::renamedSubscriptionGroup(old.displayName, request.displayName);
            if (!name || next.displayName != *name ||
                std::ranges::any_of(prior.nodeGroups, [&](const auto& other) {
                    return other.subscriptionId != request.subscriptionId &&
                           domain::subscriptionNameConflicts(other.displayName, *name);
                }))
                return false;
        } else if (next.displayName != old.displayName)
            return false;
        auto label = std::move(next.displayName);
        next = old;
        next.displayName = std::move(label);
    }
    return found;
}

bool projectSelection(const DesktopSnapshot& prior, DesktopStateStream::CatalogProjection& readback,
                      const SelectNode& change, bool committed) {
    const auto target = committed ? std::optional{change.nodeId} : prior.selectedNodeId;
    const auto changed = target != prior.selectedNodeId;
    if (readback.selectedNodeId != target || readback.catalogRevision != change.catalogRevision ||
        readback.runtimeRevision.value != change.runtimeRevision.value + changed ||
        readback.nodeGroups.size() != prior.nodeGroups.size() ||
        readback.routingProfiles != prior.routingProfiles ||
        readback.defaultRoutingProfileId != prior.defaultRoutingProfileId ||
        readback.activeRoutingProfileId != prior.activeRoutingProfileId)
        return false;
    bool found = false;
    for (std::size_t i = 0; i < prior.nodeGroups.size(); ++i) {
        const auto& old = prior.nodeGroups[i];
        const auto& group = readback.nodeGroups[i];
        if (!sameGroupContent(old, group) || old.displayName != group.displayName)
            return false;
        found |=
            std::ranges::find(old.nodes, change.nodeId, &NodeSummary::nodeId) != old.nodes.end();
    }
    readback.nodeGroups = prior.nodeGroups;
    return found;
}

// 刷新只能替换一个组。M15 负责私有身份，M27 再核对 UI 可见的 ID、选中项与收藏。
bool projectRefresh(const DesktopSnapshot& prior, DesktopStateStream::CatalogProjection& next,
                    SubscriptionId source, bool committed) {
    if (next.catalogRevision.value != prior.catalogRevision.value + (committed ? 1u : 0u) ||
        next.runtimeRevision != prior.runtimeRevision ||
        next.selectedNodeId != prior.selectedNodeId ||
        next.nodeGroups.size() != prior.nodeGroups.size() ||
        next.routingProfiles != prior.routingProfiles ||
        next.defaultRoutingProfileId != prior.defaultRoutingProfileId ||
        next.activeRoutingProfileId != prior.activeRoutingProfileId)
        return false;
    bool found{}, selected{}, active{};
    std::unordered_set<std::uint64_t> ids;
    for (std::size_t i = 0; i < next.nodeGroups.size(); ++i) {
        const auto& before = prior.nodeGroups[i];
        auto& after = next.nodeGroups[i];
        if (before.groupId != after.groupId || before.subscriptionId != after.subscriptionId ||
            before.displayName != after.displayName || after.nodes.empty())
            return false;
        const bool target = before.subscriptionId == source;
        if (target && std::exchange(found, true))
            return false;
        for (const auto& node : after.nodes) {
            if (!node.nodeId.valid() || !ids.insert(node.nodeId.value).second)
                return false;
            selected |= prior.selectedNodeId == node.nodeId;
            active |= prior.activeNodeId == node.nodeId;
        }
        if (!target || !committed) {
            if (!sameGroupContent(before, after))
                return false;
            after = before;
        } else {
            if (after.updatedAtUtc <= before.updatedAtUtc)
                return false;
            std::unordered_map<std::uint64_t, const NodeSummary*> previous;
            for (const auto& node : before.nodes)
                previous.emplace(node.nodeId.value, &node);
            for (auto& node : after.nodes) {
                auto it = previous.find(node.nodeId.value);
                if (it == previous.end()) {
                    if (node.favorite)
                        return false;
                    node.latencyMilliseconds.reset();
                    node.measurementFailure.reset();
                    continue;
                }
                if (it->second->favorite != node.favorite ||
                    it->second->protocolSummary != node.protocolSummary)
                    return false;
                node.latencyMilliseconds = it->second->latencyMilliseconds;
                node.measurementFailure = it->second->measurementFailure;
            }
        }
        if (target)
            after.lastRefresh = SubscriptionRefreshResult{
                source, committed ? RefreshStatus::succeeded : RefreshStatus::failed,
                committed ? RecoveryAction::none : RecoveryAction::retry};
    }
    return found && selected && (!prior.activeNodeId || active);
}

// 启用仅推进运行版本，默认引用仅推进目录版本。测量、组故障及其他配置原样保留。
bool projectProfile(const DesktopSnapshot& prior, DesktopStateStream::CatalogProjection& next,
                    std::uint64_t target, bool committed, bool changeDefault) {
    const bool defaultChanged = committed && changeDefault;
    const bool activeChanged = committed && !changeDefault;
    if (next.catalogRevision.value != prior.catalogRevision.value + defaultChanged ||
        next.runtimeRevision.value != prior.runtimeRevision.value + activeChanged ||
        next.activeRoutingProfileId != (activeChanged ? target : prior.activeRoutingProfileId) ||
        next.defaultRoutingProfileId != (defaultChanged ? target : prior.defaultRoutingProfileId) ||
        next.routingProfiles != prior.routingProfiles ||
        std::ranges::count(next.routingProfiles, target, &RoutingProfileSummary::id) != 1 ||
        next.selectedNodeId != prior.selectedNodeId ||
        next.nodeGroups.size() != prior.nodeGroups.size())
        return false;
    for (std::size_t i = 0; i < prior.nodeGroups.size(); ++i)
        if (!sameGroupContent(prior.nodeGroups[i], next.nodeGroups[i]) ||
            prior.nodeGroups[i].displayName != next.nodeGroups[i].displayName)
            return false;
    next.nodeGroups = prior.nodeGroups;
    return true;
}

// 切换模式与启用现有配置都只能推进运行版本。模式写入还须保持原启用引用。
bool projectMode(const DesktopSnapshot& prior, DesktopStateStream::CatalogProjection& next,
                 std::optional<RouteMode> target, std::optional<SceneId> scene, bool committed) {
    // 直接选择会退出场景。编辑映射保留当前场景，包括编辑其他网络的情况。
    const bool choosing = committed && target && (!scene || *target == RouteMode::scene);
    const auto& selected = choosing ? scene : prior.selectedScene;
    auto modes = prior.sceneModes;
    auto effective = prior.routeMode;
    if (committed && target) {
        if (*target == RouteMode::scene) {
            if (!scene || !validScene(*scene))
                return false;
        } else if (scene) {
            if (!validScene(*scene) || !concreteMode(*target))
                return false;
            modes[static_cast<std::size_t>(*scene)] = *target;
        } else {
            effective = *target;
        }
    }
    if (selected) {
        if (!validScene(*selected))
            return false;
        effective = modes[static_cast<std::size_t>(*selected)];
    }
    if (!concreteMode(effective) || next.routeMode != effective || next.selectedScene != selected ||
        next.sceneModes != modes)
        return false;
    // 其它操作不能借用目录快照改动场景，即使该场景未生效。
    if (!target)
        return true;
    return next.activeRoutingProfileId == prior.activeRoutingProfileId &&
           projectProfile(prior, next, prior.activeRoutingProfileId, committed, false);
}

// 类型和组须逐项匹配。指定组消失或删除选择时只能撤销，不能静默扩大为跟随当前组。
bool projectFallback(const DesktopSnapshot& prior, DesktopStateStream::CatalogProjection& next,
                     std::optional<bool> enabled, std::optional<GroupId> group, bool committed) {
    if (enabled) {
        if (!projectProfile(prior, next, prior.activeRoutingProfileId, committed, false))
            return false;
        if (committed)
            return next.fallbackEnabled == *enabled && next.fallbackGroupId == group;
    }
    const bool gone =
        !next.selectedNodeId ||
        (prior.fallbackGroupId && std::ranges::find(next.nodeGroups, *prior.fallbackGroupId,
                                                    &NodeGroup::groupId) == next.nodeGroups.end());
    if (gone)
        return !next.fallbackEnabled && !next.fallbackGroupId;
    return next.fallbackEnabled == prior.fallbackEnabled &&
           next.fallbackGroupId == prior.fallbackGroupId;
}

void applyCatalog(DesktopSnapshot& snapshot, DesktopStateStream::CatalogProjection catalog) {
    for (auto& group : catalog.nodeGroups) {
        if (!group.subscriptionId || group.lastRefresh)
            continue;
        const auto old = std::ranges::find(snapshot.nodeGroups, group.groupId, &NodeGroup::groupId);
        if (old != snapshot.nodeGroups.end() && old->updatedAtUtc == group.updatedAtUtc)
            group.lastRefresh = old->lastRefresh;
    }
    snapshot.catalogRevision = catalog.catalogRevision;
    snapshot.runtimeRevision = catalog.runtimeRevision;
    snapshot.selectedNodeId = catalog.selectedNodeId;
    snapshot.nodeGroups = std::move(catalog.nodeGroups);
    snapshot.routingProfiles = std::move(catalog.routingProfiles);
    snapshot.defaultRoutingProfileId = catalog.defaultRoutingProfileId;
    snapshot.activeRoutingProfileId = catalog.activeRoutingProfileId;
    // 只有经核验的模式切换能改变出口。其他目录更新保留实际出口与所选节点的差异。
    if (snapshot.routeMode != catalog.routeMode && snapshot.connectionEnabled &&
        snapshot.connectionState == ConnectionState::on)
        snapshot.activeNodeId =
            catalog.routeMode == RouteMode::direct ? std::nullopt : catalog.selectedNodeId;
    snapshot.routeMode = catalog.routeMode;
    snapshot.selectedScene = catalog.selectedScene;
    snapshot.sceneModes = catalog.sceneModes;
    snapshot.fallbackEnabled = catalog.fallbackEnabled;
    snapshot.fallbackGroupId = catalog.fallbackGroupId;
    snapshot.catalogAvailable = true;
}

} // namespace

// M27 持有工作线程至其结束。外部句柄只弱引用邮箱，解绑不在 GUI 线程等待回调。
class DesktopStateStream::Receiver {
    struct Inbox {
        std::mutex mutex;
        std::condition_variable changed;
        std::deque<DesktopEvent> messages;
        bool closed{};
        std::atomic_bool finished{};

        void close() {
            {
                std::lock_guard lock(mutex);
                closed = true;
                messages.clear();
            }
            changed.notify_one();
        }
    };
    std::shared_ptr<Inbox> inbox_{std::make_shared<Inbox>()};
    std::jthread worker_;

public:
    explicit Receiver(std::function<void(DesktopEvent)> receive)
        : worker_([box = inbox_, receive = std::move(receive)]() noexcept {
              try {
                  consume(*box, receive);
              } catch (...) {
                  // 订阅基础设施失效时终止该代投递，不能让异常越过线程入口。
              }
              box->finished = true;
          }) {}

private:
    static void consume(Inbox& inbox, const std::function<void(DesktopEvent)>& receive) {
        std::unique_lock lock(inbox.mutex);
        for (;;) {
            inbox.changed.wait(lock, [&] { return inbox.closed || !inbox.messages.empty(); });
            if (inbox.closed) {
                break;
            }
            auto event = std::move(inbox.messages.front());
            inbox.messages.pop_front();
            bool last = endsStream(event);
            lock.unlock();
            try {
                receive(std::move(event));
            } catch (...) {
                // 投递端已失效，不重放该回调。原结果仍可查询。
                last = true;
            }
            lock.lock();
            if (last) {
                break;
            }
        }
        inbox.closed = true;
    }

public:
    ~Receiver() { inbox_->close(); }
    [[nodiscard]] bool finished() const { return inbox_->finished; }
    [[nodiscard]] Subscription handle() const {
        return Subscription{[weak = std::weak_ptr{inbox_}] {
            if (auto box = weak.lock()) {
                box->close();
            }
        }};
    }

    void send(DesktopEvent event) {
        {
            std::lock_guard lock(inbox_->mutex);
            auto& messages = inbox_->messages;
            if (inbox_->closed || (!messages.empty() && endsStream(messages.back()))) {
                return;
            }
            if (messages.size() == historyLimit) {
                messages.clear();
                event.payload = ResyncRequired{};
            }
            messages.push_back(std::move(event));
        }
        inbox_->changed.notify_one();
    }
};

DesktopStateStream::DesktopStateStream(std::function<void(RuntimeGeneration)> changeGeneration)
    : instance_(newInstance()), snapshot_{instance_},
      changeGeneration_(std::move(changeGeneration)) {
}
DesktopStateStream::~DesktopStateStream() = default;

OperationId DesktopStateStream::nextOperationId() {
    std::lock_guard lock(registryMutex_);
    return OperationId{++nextIngress_};
}

DesktopStateStream::Registration DesktopStateStream::reserve(const DesktopCommand& command,
                                                             bool hasCapacity,
                                                             ReceiptReceiver& receive,
                                                             bool supported) {
    std::lock_guard lock(registryMutex_);
    const auto sequence = ++nextIngress_;
    auto reject = [&](ErrorCode code) {
        auto error = rejected(stableCode(code), sequence, command.requestId);
        if (code == ErrorCode::Busy) {
            error.stage = "queue";
            error.retryable = true;
            error.action = "retry";
        }
        return Registration{sequence, false, CommandReceipt{instance(), command.requestId, error}};
    };
    if (!command.validEnvelope()) {
        return reject(ErrorCode::InvalidInput);
    }
    if (command.sdkInstanceId != instance()) {
        return reject(ErrorCode::InstanceChanged);
    }
    if (auto found = requests_.find(command.requestId); found != requests_.end()) {
        auto& original = found->second;
        if (original.payload != command.payload) {
            return reject(ErrorCode::RequestConflict);
        }
        if (original.receipt) {
            return {original.ingressSequence, false, original.receipt};
        }
        // 重复调用只增加等待者，不重复排队。限制单个请求尚未交付的回执数。
        constexpr std::size_t maxWaiters = 256;
        if (original.waiting.size() >= maxWaiters) {
            return reject(ErrorCode::Busy);
        }
        original.waiting.push_back(std::move(receive));
        return {original.ingressSequence, false};
    }
    // 先检查已登记标识冲突。未装配的载荷不能进入队列或占用实例中的长期登记。
    if (!supported) {
        return reject(ErrorCode::Unsupported);
    }
    // 写命令没有端点或凭据。一次性预览令牌仅用于本实例内比较，不能进入公开结果。
    constexpr std::size_t ordinaryLimit = 4096;
    constexpr std::size_t cleanupReserve = 128;
    constexpr std::size_t stopReserve = 256;
    const bool cleanup = std::holds_alternative<ReleaseImportPreview>(command.payload) ||
                         std::holds_alternative<CancelRequest>(command.payload);
    const auto limit = ordinaryLimit + (command.isStop() || cleanup ? cleanupReserve : 0) +
                       (command.isStop() ? stopReserve : 0);
    if (!hasCapacity || requests_.size() >= limit) {
        return reject(ErrorCode::Busy);
    }
    Request entry{command.payload, sequence};
    entry.waiting.push_back(std::move(receive));
    requests_.emplace(command.requestId, std::move(entry));
    return {sequence, true};
}

DesktopStateStream::Decision DesktopStateStream::decide(const DesktopCommand& command,
                                                        const Registration& registration,
                                                        std::optional<std::string_view> rejection) {
    const auto id = command.requestId;
    if (registration.reply) {
        return {*registration.reply, false};
    }
    std::lock_guard lock(registryMutex_);
    auto& entry = requests_.at(id);
    if (entry.receipt) {
        return {*entry.receipt, false};
    }
    CommandReceipt receipt{instance(), id};
    if (std::holds_alternative<ClearActivityLogs>(entry.payload) && !rejection &&
        !command.validPayload())
        rejection = stableCode(ErrorCode::InvalidInput);
    if (const auto* pause = std::get_if<PauseConnection>(&entry.payload); pause && !rejection) {
        if (!pause->runtimeGeneration.valid() || pause->durationSeconds != 300)
            rejection = stableCode(ErrorCode::InvalidInput);
        else if (activeGeneration() != pause->runtimeGeneration)
            rejection = stableCode(ErrorCode::StaleRuntime);
    }
    if (const auto* resume = std::get_if<ResumeConnection>(&entry.payload); resume && !rejection) {
        if (!resume->pauseId)
            rejection = stableCode(ErrorCode::InvalidInput);
        else if (snapshot_.pauseId != resume->pauseId || !snapshot_.validPause())
            rejection = stableCode(ErrorCode::StaleRuntime);
        else if (pendingResume(snapshot_, requests_))
            rejection = stableCode(ErrorCode::Busy);
    }
    if (const auto* batch = std::get_if<RefreshAllNodeSubscriptions>(&entry.payload);
        batch && !rejection) {
        // 受理时冻结来源。后续只增加本批确认的目录版本，不从更新后的快照扩充批次。
        RefreshBatch frozen{batch->catalogRevision, batch->runtimeRevision, {}, {}};
        std::unordered_set<std::uint64_t> seen;
        for (const auto& group : snapshot_.nodeGroups) {
            if (group.subscriptionId && group.subscriptionId->valid() &&
                seen.insert(group.subscriptionId->value).second)
                frozen.sources.push_back({*group.subscriptionId, group.updatedAtUtc});
        }
        if (!snapshot_.catalogAvailable)
            rejection = stableCode(ErrorCode::Unavailable);
        else if (batch->catalogRevision != snapshot_.catalogRevision)
            rejection = stableCode(ErrorCode::StaleCatalog);
        else if (batch->runtimeRevision != snapshot_.runtimeRevision)
            rejection = stableCode(ErrorCode::StaleRuntime);
        else if (!batch->batchId.valid() || frozen.sources.empty())
            rejection = stableCode(ErrorCode::InvalidInput);
        else {
            frozen.results.reserve(frozen.sources.size());
            entry.batch.emplace(std::move(frozen));
        }
    }
    if (rejection) {
        receipt.error = rejected(*rejection, entry.ingressSequence, id);
    } else {
        // 绑定受理时的意图，发布或查证时可能已被优先停止切到离线。
        if (const auto* commit = std::get_if<CommitImport>(&entry.payload))
            entry.onlineAppend = !commit->demoList && !commit->routingProfile &&
                                 !commit->subscription && onlineAppendGeneration().has_value();
        snapshot_.pendingRequestIds.push_back(id);
    }
    entry.receipt = receipt;
    return {receipt, receipt.accepted(), std::move(entry.waiting)};
}

RequestResult DesktopStateStream::find(SdkInstanceId sdk, RequestId id) const {
    if (sdk != instance()) {
        return {id, RequestStatus::instanceChanged};
    }
    const auto& results = snapshot_.recentRequestResults;
    if (auto found = std::ranges::find(results, id, &RequestResult::requestId);
        found != results.end()) {
        return *found;
    }
    std::lock_guard lock(registryMutex_);
    auto entry = requests_.find(id);
    if (entry == requests_.end() || !entry->second.receipt) {
        return {id, RequestStatus::unknown};
    }
    if (auto& error = entry->second.receipt->error; error) {
        return {id, error->code == stableCode(ErrorCode::RequestExpired) ? RequestStatus::expired
                                                                         : RequestStatus::unknown};
    }
    if (std::ranges::find(snapshot_.pendingRequestIds, id) == snapshot_.pendingRequestIds.end()) {
        return {id, RequestStatus::expired};
    }
    RequestResult pending{id, RequestStatus::pending};
    pending.operationId = OperationId{entry->second.ingressSequence};
    pending.cancellable = entry->second.cancellable;
    const auto& payload = entry->second.payload;
    if (auto connection = std::get_if<SetConnectionEnabled>(&payload)) {
        pending.operationKind = OperationKind::setConnectionEnabled;
        pending.targetNodeId = connection->enabled ? connection->nodeId : std::nullopt;
    } else if (std::holds_alternative<RetryProxyRelease>(payload)) {
        pending.operationKind = OperationKind::setConnectionEnabled;
    } else if (std::holds_alternative<PauseConnection>(payload)) {
        pending.operationKind = OperationKind::pauseConnection;
    } else if (std::holds_alternative<ResumeConnection>(payload)) {
        pending.operationKind = OperationKind::resumeConnection;
    } else if (auto test = std::get_if<TestNodeLatency>(&payload)) {
        pending.operationKind = OperationKind::testNodeLatency;
        pending.batchId = test->batchId;
        pending.targetNodeIds = test->nodeIds;
    } else if (auto selection = std::get_if<SelectNode>(&payload)) {
        pending.operationKind = OperationKind::selectNode;
        pending.targetNodeId = selection->nodeId;
    } else if (auto change = std::get_if<SetRouteMode>(&payload)) {
        pending.operationKind = OperationKind::setRouteMode;
        pending.targetRouteMode = change->routeMode;
        pending.targetSceneId = change->sceneId;
    } else if (auto policy = std::get_if<SetFallbackPolicy>(&payload)) {
        pending.operationKind = OperationKind::setFallbackPolicy;
        pending.targetFallbackEnabled = policy->fallbackEnabled;
        pending.targetFallbackGroupId = policy->groupId;
    } else if (auto mapping = std::get_if<SetSceneRouteMode>(&payload)) {
        pending.operationKind = OperationKind::setSceneRouteMode;
        pending.targetSceneId = mapping->sceneId;
        pending.targetRouteMode = mapping->routeMode;
    } else if (auto change = std::get_if<SetDefaultRoutingProfile>(&payload)) {
        pending.operationKind = OperationKind::setDefaultRoutingProfile;
        pending.targetProfileId = change->profileId;
    } else if (auto activation = std::get_if<ActivateRoutingProfile>(&payload)) {
        pending.operationKind = OperationKind::activateRoutingProfile;
        pending.targetProfileId = activation->profileId;
    } else if (auto favorite = std::get_if<SetNodeFavorite>(&payload)) {
        pending.operationKind = OperationKind::setNodeFavorite;
        pending.targetNodeId = favorite->nodeId;
    } else if (auto refresh = std::get_if<RefreshNodeSubscription>(&payload)) {
        pending.operationKind = OperationKind::refreshNodeSubscription;
        pending.targetSubscriptionId = refresh->subscriptionId;
    } else if (auto batch = std::get_if<RefreshAllNodeSubscriptions>(&payload)) {
        pending.operationKind = OperationKind::refreshAllNodeSubscriptions;
        pending.batchId = batch->batchId;
    } else if (auto replace = std::get_if<ReplaceNodeSubscriptionSource>(&payload)) {
        pending.operationKind = OperationKind::replaceNodeSubscriptionSource;
        pending.targetSubscriptionId = replace->subscriptionId;
    } else if (auto remove = std::get_if<DeleteNodeSubscription>(&payload)) {
        pending.operationKind = OperationKind::deleteNodeSubscription;
        pending.targetSubscriptionId = remove->subscriptionId;
    } else if (auto rename = std::get_if<RenameNodeSubscription>(&payload)) {
        pending.operationKind = OperationKind::renameNodeSubscription;
        pending.targetSubscriptionId = rename->subscriptionId;
    } else if (std::holds_alternative<CancelRequest>(payload)) {
        pending.operationKind = OperationKind::cancelRequest;
    } else if (std::holds_alternative<CommitImport>(payload)) {
        pending.operationKind = OperationKind::commitImport;
    } else if (std::holds_alternative<ReleaseImportPreview>(payload)) {
        pending.operationKind = OperationKind::releaseImportPreview;
    } else if (std::holds_alternative<ClearAllNodes>(payload)) {
        pending.operationKind = OperationKind::clearAllNodes;
    } else if (std::holds_alternative<ClearActivityLogs>(payload)) {
        pending.operationKind = OperationKind::clearActivityLogs;
    } else if (std::holds_alternative<ExportNodeList>(payload)) {
        pending.operationKind = OperationKind::exportNodeList;
    } else if (std::holds_alternative<UpdateDesktopPreferences>(payload)) {
        pending.operationKind = OperationKind::updateDesktopPreferences;
    }
    return pending;
}

void DesktopStateStream::markCancellable(RequestId request, bool cancellable) {
    std::lock_guard lock(registryMutex_);
    requests_.at(request).cancellable = cancellable;
}

bool DesktopStateStream::finishStart(SdkInstanceId sdk, RequestId request,
                                     std::optional<RuntimeGeneration> generation,
                                     std::optional<std::string_view> failure) {
    auto result = find(sdk, request);
    if (result.status != RequestStatus::pending ||
        result.operationKind != OperationKind::setConnectionEnabled || !result.targetNodeId ||
        generation.has_value() == failure.has_value()) {
        return false;
    }
    auto next = snapshot_;
    if (generation) {
        if (!generation->valid() || !confirmedOffline() ||
            next.selectedNodeId != result.targetNodeId) {
            return false;
        }
        publishConnected(next, *generation);
        result.status = RequestStatus::succeeded;
    } else if (*failure == stableCode(ErrorCode::Cancelled)) {
        result.status = RequestStatus::cancelled;
    } else {
        const bool unknown = *failure == stableCode(ErrorCode::Unconfirmed);
        if (!unknown && *failure != stableCode(ErrorCode::Unavailable)) {
            return false;
        }
        if (unknown) {
            next.connectionState = ConnectionState::fault;
            next.proxyLeaseState = ProxyLeaseState::unknown;
        }
        result.status = RequestStatus::failed;
        result.error =
            PublicError{std::string{*failure}, "start", true, unknown ? "verify" : "retry",
                        *result.operationId,   request};
    }
    return finish(std::move(result), std::move(next), true);
}

bool DesktopStateStream::finishPause(RequestId id, bool stopped, std::uint64_t pauseId,
                                     std::uint64_t resumeAtUtc) {
    auto result = find(instance(), id);
    if (result.status != RequestStatus::pending ||
        result.operationKind != OperationKind::pauseConnection ||
        (stopped && (!pauseId || !resumeAtUtc)))
        return false;
    {
        std::lock_guard lock(registryMutex_);
        const auto& pause = std::get<PauseConnection>(requests_.at(id).payload);
        if (activeGeneration() != pause.runtimeGeneration)
            return false;
    }
    auto next = snapshot_;
    next.connectionEnabled = stopped;
    next.activeNodeId.reset();
    next.connectedAtUnixMs = 0;
    if (stopped) {
        next.runtimeGeneration.reset();
        next.connectionState = ConnectionState::paused;
        next.proxyLeaseState = ProxyLeaseState::none;
        next.pauseId = pauseId;
        next.resumeAtUtc = resumeAtUtc;
        result.status = RequestStatus::succeeded;
    } else {
        // 归还未明保留原代次给重试，不发布计时或可用出口。
        next.connectionState = ConnectionState::fault;
        next.proxyLeaseState = ProxyLeaseState::unknown;
        result.status = RequestStatus::failed;
        result.error = PublicError{std::string{stableCode(ErrorCode::Unconfirmed)},
                                   "pause",
                                   true,
                                   "verify",
                                   *result.operationId,
                                   id};
    }
    return finish(std::move(result), std::move(next), true);
}

bool DesktopStateStream::finishAutoResume(std::uint64_t pauseId,
                                          std::optional<RuntimeGeneration> generation,
                                          std::optional<std::string_view> error,
                                          std::optional<RequestId> manual) {
    if (!pauseId || snapshot_.pauseId != pauseId || !snapshot_.validPause() ||
        !validResumeOutcome(generation, error))
        return false;
    {
        std::lock_guard lock(registryMutex_);
        if (pendingResume(snapshot_, requests_) != manual ||
            (manual &&
             std::get<ResumeConnection>(requests_.at(*manual).payload).pauseId != pauseId))
            return false;
    }
    auto next = snapshot_;
    const bool unknown = error == stableCode(ErrorCode::Unconfirmed);
    if (generation) {
        publishConnected(next, *generation);
    } else {
        next.connectionEnabled = false;
        next.connectionState = unknown ? ConnectionState::fault : ConnectionState::off;
        next.proxyLeaseState = unknown ? ProxyLeaseState::unknown : ProxyLeaseState::none;
    }
    const auto failure = [&](OperationId operation) {
        return PublicError{std::string{*error},          "resume",  true,
                           unknown ? "verify" : "retry", operation, manual};
    };
    if (manual) {
        auto result = find(instance(), *manual);
        if (result.status != RequestStatus::pending ||
            result.operationKind != OperationKind::resumeConnection || !result.operationId)
            return false;
        if (generation)
            result.status = RequestStatus::succeeded;
        else if (*error == stableCode(ErrorCode::Cancelled))
            result.status = RequestStatus::cancelled;
        else {
            result.status = RequestStatus::failed;
            result.error = failure(*result.operationId);
        }
        return finish(std::move(result), std::move(next), true);
    }
    RuntimeStateReconciled fact{nextOperationId()};
    if (error)
        fact.error = failure(fact.operationId);
    publish({instance(), snapshot_.eventSequence + 1, fact}, std::move(next), true);
    return true;
}

bool DesktopStateStream::finishStop(SdkInstanceId sdk, RequestId request, bool stopped) {
    auto result = find(sdk, request);
    if (result.status != RequestStatus::pending ||
        result.operationKind != OperationKind::setConnectionEnabled || result.targetNodeId) {
        return false;
    }
    auto next = snapshot_;
    next.connectionEnabled = false;
    next.interruptedNodeId.reset();
    next.connectedAtUnixMs = 0;
    if (stopped) {
        next.activeNodeId.reset();
        next.runtimeGeneration.reset();
    }
    next.connectionState = stopped ? ConnectionState::off : ConnectionState::fault;
    next.proxyLeaseState = stopped ? ProxyLeaseState::none : ProxyLeaseState::unknown;
    result.status = stopped ? RequestStatus::succeeded : RequestStatus::failed;
    if (!stopped) {
        result.error = PublicError{std::string{stableCode(ErrorCode::Unconfirmed)},
                                   "stop",
                                   true,
                                   "retry",
                                   *result.operationId,
                                   request};
    }
    return finish(std::move(result), std::move(next),
                  snapshot_.runtimeGeneration.has_value() ||
                      snapshot_.interruptedNodeId.has_value());
}

bool DesktopStateStream::releaseForRemoval(RequestId request, bool stopped) {
    auto result = find(instance(), request);
    if (result.status != RequestStatus::pending ||
        (result.operationKind != OperationKind::clearAllNodes &&
         result.operationKind != OperationKind::deleteNodeSubscription))
        return false;
    if (stopped) {
        reconcileShutdown(true);
        return true;
    }
    // 尚未向目录发写，不得开启目录提交核查。保留运行代次给归还重试。
    auto next = snapshot_;
    next.connectionEnabled = false;
    next.connectedAtUnixMs = 0;
    next.connectionState = ConnectionState::fault;
    next.proxyLeaseState = ProxyLeaseState::unknown;
    result.status = RequestStatus::failed;
    result.error = PublicError{std::string{stableCode(ErrorCode::Unconfirmed)},
                               "stop",
                               true,
                               "retry",
                               *result.operationId,
                               request};
    return finish(std::move(result), std::move(next), true);
}

const NodeGroup* DesktopStateStream::publishedGroup(CatalogRevision revision, GroupId id) const {
    if (!catalogAvailable() || revision != catalogRevision())
        return nullptr;
    const auto found = std::ranges::find(snapshot_.nodeGroups, id, &NodeGroup::groupId);
    return found == snapshot_.nodeGroups.end() ? nullptr : &*found;
}

std::optional<DesktopPreferences>
expectedPreferences(DesktopPreferences current, const UpdateDesktopPreferences& update) noexcept {
    if (!current.valid() || !update.valid() ||
        current.preferenceRevision != update.expectedPreferenceRevision ||
        current.preferenceRevision == std::numeric_limits<std::uint64_t>::max())
        return {};
    if (const auto* language = std::get_if<DesktopLanguage>(&update.change)) {
        current.language = *language;
    } else if (const auto* setting = std::get_if<SetUpdateFrequency>(&update.change)) {
        switch (setting->target) {
        case UpdateTarget::Profiles:
            current.profileUpdate = setting->frequency;
            break;
        case UpdateTarget::Subscriptions:
            current.subscriptionUpdate = setting->frequency;
            break;
        case UpdateTarget::RegionDatabase:
            current.regionDatabaseUpdate = setting->frequency;
            break;
        }
    } else if (const auto* option = std::get_if<SetPreferenceSwitch>(&update.change)) {
        // 只变更偏好，不由快照推断系统路由或通知的实际状态。
        switch (option->target) {
        case PreferenceSwitch::VpnReminder:
            current.vpnReminder = option->enabled;
            break;
        case PreferenceSwitch::GentlePolicy:
            current.gentlePolicy = option->enabled;
            break;
        case PreferenceSwitch::ExcludeRoute:
            current.excludeRoute = option->enabled;
            break;
        case PreferenceSwitch::LightMode:
            current.lightMode = option->enabled;
            break;
        }
    } else if (const auto* retention = std::get_if<DesktopLogRetention>(&update.change)) {
        // 日志期限不授予删除权限，清空必须走独立的 ClearActivityLogs 请求。
        current.logRetention = *retention;
    } else if (const auto* method = std::get_if<DesktopProbeMethod>(&update.change)) {
        current.probeMethod = *method;
    } else {
        return {};
    }
    ++current.preferenceRevision;
    return current;
}

void DesktopStateStream::initializeCatalog(CatalogProjection catalog,
                                           std::optional<DesktopPreferences> preferences,
                                           bool measurementAvailable, bool connectionAvailable,
                                           bool onlineSelectionAvailable,
                                           bool onlineAppendAvailable,
                                           bool onlineSubscriptionAvailable,
                                           bool subscriptionRefreshAvailable,
                                           bool onlineMeasurementAvailable) {
    // 首次载入发生在第一份快照可见之前，不捏造用户命令或历史事件。
    applyCatalog(snapshot_, std::move(catalog));
    snapshot_.preferences = preferences && preferences->valid() ? preferences : std::nullopt;
    snapshot_.measurementAvailable = measurementAvailable;
    snapshot_.onlineMeasurementAvailable =
        connectionAvailable && measurementAvailable && onlineMeasurementAvailable;
    snapshot_.connectionAvailable = connectionAvailable;
    snapshot_.onlineSelectionAvailable = connectionAvailable && onlineSelectionAvailable;
    snapshot_.onlineAppendAvailable = connectionAvailable && onlineAppendAvailable;
    // 在线追加和配置共用 M15 完整重载端口。UI 只读取独立的授权位。
    snapshot_.onlineProfileActivationAvailable = connectionAvailable && onlineAppendAvailable;
    snapshot_.onlineSubscriptionAvailable = connectionAvailable && onlineSubscriptionAvailable;
    snapshot_.subscriptionRefreshAvailable = subscriptionRefreshAvailable;
}

std::optional<RuntimeGeneration> DesktopStateStream::onlineSubscriptionGeneration() const {
    return snapshot_.onlineSubscriptionAvailable ? activeGeneration() : std::nullopt;
}

std::optional<RuntimeGeneration> DesktopStateStream::onlineSelectionGeneration() const {
    if (snapshot_.routeMode == RouteMode::direct && !snapshot_.onlineProfileActivationAvailable)
        return {};
    return snapshot_.onlineSelectionAvailable ? activeGeneration() : std::nullopt;
}

std::optional<RuntimeGeneration> DesktopStateStream::onlineAppendGeneration() const {
    return snapshot_.onlineAppendAvailable ? activeGeneration() : std::nullopt;
}

std::optional<RuntimeGeneration> DesktopStateStream::activeGeneration() const {
    if (!snapshot_.connectionEnabled || snapshot_.connectionState != ConnectionState::on ||
        !snapshot_.catalogAvailable || !snapshot_.selectedNodeId ||
        snapshot_.activeNodeId.has_value() != (snapshot_.routeMode != RouteMode::direct) ||
        snapshot_.proxyLeaseState != ProxyLeaseState::held)
        return {};
    return snapshot_.runtimeGeneration;
}

std::optional<NodeId> DesktopStateStream::previousNode() const {
    if (!previousNode_ || !onlineSelectionGeneration() || previousNode_ == snapshot_.selectedNodeId)
        return {};
    for (const auto& group : snapshot_.nodeGroups)
        if (std::ranges::find(group.nodes, *previousNode_, &NodeSummary::nodeId) !=
            group.nodes.end())
            return previousNode_;
    return {};
}

std::uint64_t DesktopStateStream::elapsedSeconds() const noexcept {
    if (snapshot_.connectionState != ConnectionState::on)
        return 0;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                          std::chrono::steady_clock::now() - connectedAt_)
                                          .count());
}

bool DesktopStateStream::finishPreferences(RequestId request,
                                           std::optional<DesktopPreferences> confirmed,
                                           std::optional<std::string_view> failure) {
    auto result = find(instance(), request);
    if (result.status != RequestStatus::pending ||
        result.operationKind != OperationKind::updateDesktopPreferences ||
        confirmed.has_value() == failure.has_value())
        return false;

    // 使用完成时的快照。慢盘等待期间，优先停止可能已经更新了会话事实。
    auto next = snapshot_;
    if (confirmed) {
        std::lock_guard lock(registryMutex_);
        const auto& update = std::get<UpdateDesktopPreferences>(requests_.at(request).payload);
        if (!next.preferences || expectedPreferences(*next.preferences, update) != confirmed)
            return false;
        next.preferences = confirmed;
        result.status = RequestStatus::succeeded;
    } else if (*failure == stableCode(ErrorCode::Cancelled)) {
        result.status = RequestStatus::cancelled;
    } else {
        const bool retryable = *failure == stableCode(ErrorCode::Unavailable);
        if (!retryable && *failure != stableCode(ErrorCode::Conflict))
            return false;
        result.status = RequestStatus::failed;
        result.error = PublicError{std::string{*failure},          "preferences",       retryable,
                                   retryable ? "retry" : "reload", *result.operationId, request};
    }
    return finish(std::move(result), std::move(next), true);
}

void DesktopStateStream::reconcilePreferences(RequestId request, DesktopPreferences verified) {
    const auto original = find(instance(), request);
    if (original.status != RequestStatus::failed ||
        original.operationKind != OperationKind::updateDesktopPreferences ||
        !snapshot_.preferences ||
        verified.preferenceRevision <= snapshot_.preferences->preferenceRevision ||
        !verified.valid())
        return;
    // 核查结果可能来自另一实例。它证明当前值，不能证明原请求成功。
    auto next = snapshot_;
    next.preferences = verified;
    RuntimeStateReconciled fact{nextOperationId()};
    publish({instance(), snapshot_.eventSequence + 1, fact}, std::move(next), true);
}

void DesktopStateStream::reconcileCatalog(CatalogProjection catalog, CatalogCommitStatus status) {
    if (!snapshot_.catalogVerification ||
        snapshot_.catalogVerification->status != CatalogCommitStatus::checking ||
        status == CatalogCommitStatus::checking) {
        return;
    }
    std::optional<SubscriptionId> deletion;
    std::optional<RenameNodeSubscription> rename;
    std::optional<bool> fallback;
    std::optional<GroupId> scope;
    std::optional<RouteMode> mode;
    std::optional<SceneId> scene;
    std::optional<std::uint64_t> profileTarget;
    bool changeDefault{};
    std::optional<SelectNode> selection;
    bool onlineAppend{}, subscription{};
    std::optional<SubscriptionId> refresh;
    {
        std::lock_guard lock(registryMutex_);
        const auto entry = requests_.find(snapshot_.catalogVerification->requestId);
        if (entry == requests_.end())
            return;
        onlineAppend = entry->second.onlineAppend;
        if (const auto* policy = std::get_if<SetFallbackPolicy>(&entry->second.payload)) {
            fallback = policy->fallbackEnabled;
            scope = policy->groupId;
        }
        if (const auto* change = std::get_if<SetRouteMode>(&entry->second.payload)) {
            mode = change->routeMode;
            scene = change->sceneId;
        }
        if (const auto* mapping = std::get_if<SetSceneRouteMode>(&entry->second.payload)) {
            mode = mapping->routeMode;
            scene = mapping->sceneId;
        }
        if (const auto* activate = std::get_if<ActivateRoutingProfile>(&entry->second.payload))
            profileTarget = activate->profileId;
        if (const auto* change = std::get_if<SetDefaultRoutingProfile>(&entry->second.payload)) {
            profileTarget = change->profileId;
            changeDefault = true;
        }
        if (const auto* action = std::get_if<RefreshNodeSubscription>(&entry->second.payload))
            refresh = action->subscriptionId;
        if (const auto* replace =
                std::get_if<ReplaceNodeSubscriptionSource>(&entry->second.payload))
            refresh = replace->subscriptionId;
        if (std::holds_alternative<RefreshAllNodeSubscriptions>(entry->second.payload)) {
            refresh = entry->second.checkingSource;
            if (!refresh)
                return;
        }
        if (const auto* commit = std::get_if<CommitImport>(&entry->second.payload))
            subscription = commit->subscription;
        if (auto* command = std::get_if<DeleteNodeSubscription>(&entry->second.payload))
            deletion = command->subscriptionId;
        if (auto* command = std::get_if<RenameNodeSubscription>(&entry->second.payload))
            rename = *command;
        if (auto* command = std::get_if<SelectNode>(&entry->second.payload))
            selection = *command;
    }
    if (!projectFallback(snapshot_, catalog, fallback, scope,
                         status == CatalogCommitStatus::committed))
        return;
    if (!projectMode(snapshot_, catalog, mode, scene, status == CatalogCommitStatus::committed))
        return;
    if (profileTarget && !projectProfile(snapshot_, catalog, *profileTarget,
                                         status == CatalogCommitStatus::committed, changeDefault))
        return;
    if (refresh &&
        !projectRefresh(snapshot_, catalog, *refresh, status == CatalogCommitStatus::committed))
        return;
    if (subscription &&
        !projectSubscriptionAppend(snapshot_, catalog, status == CatalogCommitStatus::committed))
        return;
    if (onlineAppend &&
        !projectOnlineAppend(snapshot_, catalog, status == CatalogCommitStatus::committed))
        return;
    if (deletion &&
        !projectDeletion(snapshot_, catalog, *deletion, status == CatalogCommitStatus::committed))
        return;
    if (rename &&
        !projectRename(snapshot_, catalog, *rename, status == CatalogCommitStatus::committed))
        return;
    auto next = snapshot_;
    next.catalogVerification->status = status;
    if (selection && snapshot_.onlineSelectionAvailable) {
        if (!projectSelection(snapshot_, catalog, *selection,
                              status == CatalogCommitStatus::committed))
            return;
        if (status == CatalogCommitStatus::committed && next.connectionEnabled &&
            next.connectionState == ConnectionState::on)
            next.activeNodeId =
                next.routeMode == RouteMode::direct ? std::nullopt : catalog.selectedNodeId;
    }
    applyCatalog(next, std::move(catalog));
    RuntimeStateReconciled fact{nextOperationId()};
    publish({instance(), snapshot_.eventSequence + 1, fact}, std::move(next), true);
}

bool DesktopStateStream::finishLatency(RequestId request, CatalogRevision revision,
                                       std::optional<Measurements> measurements) {
    auto result = find(instance(), request);
    if (result.status != RequestStatus::pending ||
        result.operationKind != OperationKind::testNodeLatency)
        return false;
    auto next = snapshot_;
    {
        std::lock_guard lock(registryMutex_);
        const auto& plan = std::get<TestNodeLatency>(requests_.at(request).payload);
        if (plan.catalogRevision != revision)
            return false;
    }
    if (!measurements || !catalogAvailable() || revision != catalogRevision()) {
        result.status = RequestStatus::cancelled;
        return finish(std::move(result), std::move(next), false);
    }
    if (measurements->size() != result.targetNodeIds.size())
        return false;
    for (const auto node : result.targetNodeIds)
        if (!measurements->contains(node))
            return false;
    std::size_t updated = 0;
    for (auto& group : next.nodeGroups) {
        for (auto& node : group.nodes) {
            const auto found = measurements->find(node.nodeId);
            if (found == measurements->end())
                continue;
            const auto& sample = found->second;
            if (sample.milliseconds.has_value() == sample.failure.has_value() ||
                sample.milliseconds == 0)
                return false;
            node.latencyMilliseconds = sample.milliseconds;
            node.measurementFailure = sample.failure;
            ++updated;
        }
    }
    if (updated != measurements->size())
        return false;
    result.status = RequestStatus::succeeded;
    return finish(std::move(result), std::move(next), true);
}

bool DesktopStateStream::finishActivityClear(RequestId request,
                                             std::optional<std::uint64_t> removed,
                                             std::optional<std::string_view> error) {
    auto result = find(instance(), request);
    if (result.status != RequestStatus::pending ||
        result.operationKind != OperationKind::clearActivityLogs ||
        removed.has_value() == error.has_value())
        return false;
    if (removed) {
        result.status = RequestStatus::succeeded;
        result.clearedLogCount = *removed;
    } else if (*error == stableCode(ErrorCode::Cancelled)) {
        result.status = RequestStatus::cancelled;
    } else {
        result.status = RequestStatus::failed;
        result.error = PublicError{std::string{*error}, "clearActivity", false, "reload",
                                   *result.operationId, request};
    }
    return finish(std::move(result), snapshot_, false);
}

bool DesktopStateStream::finishExport(RequestId request,
                                      std::optional<NodeListExportSummary> summary,
                                      std::optional<std::string_view> failure) {
    auto result = find(instance(), request);
    if (result.status != RequestStatus::pending ||
        result.operationKind != OperationKind::exportNodeList ||
        summary.has_value() == failure.has_value())
        return false;
    if (summary) {
        std::lock_guard lock(registryMutex_);
        const auto entry = requests_.find(request);
        if (entry == requests_.end())
            return false;
        const auto* command = std::get_if<ExportNodeList>(&entry->second.payload);
        if (!command)
            return false;
        std::size_t count = 0;
        for (const auto& group : publishedGroups(command->catalogRevision))
            count += group.nodes.size();
        if (!count || count != summary->count)
            return false;
        result.status = RequestStatus::succeeded;
        result.nodeListExport = *summary;
    } else if (*failure == stableCode(ErrorCode::Cancelled)) {
        result.status = RequestStatus::cancelled;
    } else {
        // 写出结果不明只影响本次目标文件，禁止触发业务目录的提交核查或重写。
        result.status = RequestStatus::failed;
        result.error = PublicError{std::string{*failure}, "export", false, "verify",
                                   *result.operationId,   request};
    }
    return finish(std::move(result), snapshot_, false);
}

bool DesktopStateStream::publishSource(RequestId id, SubscriptionRefreshResult source,
                                       std::optional<CatalogProjection> projection) {
    const auto request = find(instance(), id);
    const auto status = source.refreshStatus;
    if (request.status != RequestStatus::pending ||
        request.operationKind != OperationKind::refreshAllNodeSubscriptions || !request.batchId ||
        !source.valid() || projection.has_value() != (status == RefreshStatus::succeeded))
        return false;
    const bool skipped = status == RefreshStatus::skipped;
    std::uint64_t frozenTime{};
    bool sameVersions{};
    {
        std::lock_guard lock(registryMutex_);
        const auto& batch = requests_.at(id).batch;
        if (!batch || batch->results.size() >= batch->sources.size())
            return false;
        const auto& expected = batch->sources[batch->results.size()];
        if (source.subscriptionId != expected.id)
            return false;
        frozenTime = expected.updatedAtUtc;
        sameVersions = batch->catalogRevision == snapshot_.catalogRevision &&
                       batch->runtimeRevision == snapshot_.runtimeRevision;
        if (!skipped) {
            if (!snapshot_.catalogAvailable || !sameVersions)
                return false;
            if (!batch->results.empty()) {
                const auto last = batch->results.back().refreshStatus;
                if (last == RefreshStatus::cancelled || last == RefreshStatus::skipped ||
                    last == RefreshStatus::checking)
                    return false;
            }
        }
    }
    auto next = snapshot_;
    auto group = std::ranges::find_if(next.nodeGroups, [&](const auto& value) {
        return value.subscriptionId == source.subscriptionId;
    });
    if (!sameVersions || group == next.nodeGroups.end() || group->updatedAtUtc != frozenTime) {
        // 后到的旧批次只能补齐未执行事实，不能覆盖更新后的来源。
        if (!skipped)
            return false;
    } else if (projection) {
        if (!projectFallback(snapshot_, *projection, {}, {}, false) ||
            !projectMode(snapshot_, *projection, {}, {}, false) ||
            !projectRefresh(snapshot_, *projection, source.subscriptionId, true))
            return false;
        applyCatalog(next, std::move(*projection));
    } else {
        // 记录未执行和取消，但不能抹去该组上次失败或未明确提交的恢复动作。
        const bool priorIssue =
            group->lastRefresh && (group->lastRefresh->refreshStatus == RefreshStatus::failed ||
                                   group->lastRefresh->refreshStatus == RefreshStatus::checking);
        if (!priorIssue || (!skipped && status != RefreshStatus::cancelled))
            group->lastRefresh = source;
        if (status == RefreshStatus::checking) {
            next.catalogAvailable = false;
            next.catalogVerification = CatalogVerification{id, CatalogCommitStatus::checking};
        }
    }
    const SubscriptionRefreshFact fact{id, *request.batchId, source};
    publish({instance(), snapshot_.eventSequence + 1, fact}, std::move(next), true);
    return true;
}

bool DesktopStateStream::finishRefreshBatch(RequestId id) {
    auto result = find(instance(), id);
    if (result.status != RequestStatus::pending ||
        result.operationKind != OperationKind::refreshAllNodeSubscriptions)
        return false;
    {
        std::lock_guard lock(registryMutex_);
        const auto& batch = requests_.at(id).batch;
        if (!batch || batch->results.size() != batch->sources.size())
            return false;
        result.refreshResults = batch->results;
    }
    result.status = RequestStatus::succeeded;
    bool checking{};
    for (const auto& source : result.refreshResults) {
        if (source.refreshStatus == RefreshStatus::failed ||
            source.refreshStatus == RefreshStatus::checking) {
            result.status = RequestStatus::failed;
            checking |= source.refreshStatus == RefreshStatus::checking;
        } else if (source.refreshStatus != RefreshStatus::succeeded &&
                   result.status != RequestStatus::failed) {
            result.status = RequestStatus::cancelled;
        }
    }
    if (result.status == RequestStatus::failed) {
        const auto error = checking ? ErrorCode::Unconfirmed : ErrorCode::Unavailable;
        result.error = PublicError{
            std::string{stableCode(error)}, "catalog", false, "reload", *result.operationId, id};
    }
    return finish(std::move(result), snapshot_, true);
}

bool DesktopStateStream::finishCatalog(SdkInstanceId sdk, RequestId request,
                                       std::optional<CatalogProjection> catalog,
                                       std::optional<std::string_view> failure) {
    auto result = find(sdk, request);
    if (result.status != RequestStatus::pending ||
        result.operationKind == OperationKind::setConnectionEnabled ||
        result.operationKind == OperationKind::pauseConnection ||
        result.operationKind == OperationKind::resumeConnection ||
        result.operationKind == OperationKind::refreshAllNodeSubscriptions ||
        result.operationKind == OperationKind::updateDesktopPreferences ||
        result.operationKind == OperationKind::testNodeLatency ||
        result.operationKind == OperationKind::clearActivityLogs ||
        result.operationKind == OperationKind::exportNodeList) {
        return false;
    }
    if (catalog && !projectFallback(snapshot_, *catalog, result.targetFallbackEnabled,
                                    result.targetFallbackGroupId, true))
        return false;
    bool writesCatalog = result.operationKind != OperationKind::releaseImportPreview &&
                         result.operationKind != OperationKind::cancelRequest;
    if (catalog &&
        !projectMode(snapshot_, *catalog, result.targetRouteMode, result.targetSceneId, true))
        return false;
    if ((result.operationKind == OperationKind::activateRoutingProfile ||
         result.operationKind == OperationKind::setDefaultRoutingProfile) &&
        catalog &&
        !projectProfile(snapshot_, *catalog, *result.targetProfileId, true,
                        result.operationKind == OperationKind::setDefaultRoutingProfile))
        return false;
    // 改址与刷新都只允许目标组向前推进，失败保留失败组原有的恢复动作。
    if ((result.operationKind == OperationKind::refreshNodeSubscription ||
         result.operationKind == OperationKind::replaceNodeSubscriptionSource) &&
        catalog && !projectRefresh(snapshot_, *catalog, *result.targetSubscriptionId, true))
        return false;
    if (result.operationKind == OperationKind::deleteNodeSubscription && catalog &&
        !projectDeletion(snapshot_, *catalog, *result.targetSubscriptionId, true))
        return false;
    if (result.operationKind == OperationKind::renameNodeSubscription && catalog) {
        RenameNodeSubscription command;
        {
            std::lock_guard lock(registryMutex_);
            command = std::get<RenameNodeSubscription>(requests_.at(request).payload);
        }
        if (result.targetSubscriptionId != command.subscriptionId ||
            !projectRename(snapshot_, *catalog, command, true))
            return false;
    }
    if (result.operationKind == OperationKind::commitImport) {
        // 只信任登记时的用途。演示提交只能发布终态，新建规则不能改变运行或选线。
        std::lock_guard lock(registryMutex_);
        const auto entry = requests_.find(request);
        if (entry == requests_.end())
            return false;
        const auto* commit = std::get_if<CommitImport>(&entry->second.payload);
        if (!commit)
            return false;
        if (entry->second.onlineAppend && catalog &&
            !projectOnlineAppend(snapshot_, *catalog, true))
            return false;
        if (commit->subscription && catalog &&
            !projectSubscriptionAppend(snapshot_, *catalog, true))
            return false;
        if (commit->routingProfile && catalog) {
            if (catalog->catalogRevision.value != snapshot_.catalogRevision.value + 1 ||
                catalog->runtimeRevision != snapshot_.runtimeRevision ||
                catalog->selectedNodeId != snapshot_.selectedNodeId ||
                catalog->defaultRoutingProfileId != snapshot_.defaultRoutingProfileId ||
                catalog->activeRoutingProfileId != snapshot_.activeRoutingProfileId ||
                catalog->routingProfiles.size() != snapshot_.routingProfiles.size() + 1 ||
                !std::equal(snapshot_.routingProfiles.begin(), snapshot_.routingProfiles.end(),
                            catalog->routingProfiles.begin()))
                return false;
            // 只追加配置，节点与已发布的测速结果应保持当前值。
            catalog->nodeGroups = snapshot_.nodeGroups;
        }
        writesCatalog = !commit->demoList;
    }
    if (catalog.has_value() != (!failure && writesCatalog)) {
        return false;
    }
    auto next = snapshot_;
    result.status = RequestStatus::succeeded;
    bool changed = false;
    if (failure) {
        if (*failure == stableCode(ErrorCode::Cancelled)) {
            result.status = RequestStatus::cancelled;
        } else {
            result.status = RequestStatus::failed;
            result.error = PublicError{std::string{*failure}, "catalog", false, "reload",
                                       *result.operationId,   request};
            if (writesCatalog && *failure == stableCode(ErrorCode::Unconfirmed)) {
                // 尚未查清原写入。保留已确认的行和版本，同时封闭普通写。
                next.catalogAvailable = false;
                next.catalogVerification =
                    CatalogVerification{request, CatalogCommitStatus::checking};
                changed = true;
            }
        }
    } else if (catalog) {
        if (result.operationKind == OperationKind::selectNode && onlineSelectionGeneration()) {
            SelectNode selection;
            {
                std::lock_guard lock(registryMutex_);
                selection = std::get<SelectNode>(requests_.at(request).payload);
            }
            if (!projectSelection(snapshot_, *catalog, selection, true))
                return false;
            next.activeNodeId =
                next.routeMode == RouteMode::direct ? std::nullopt : catalog->selectedNodeId;
        }
        applyCatalog(next, std::move(*catalog));
        changed = true;
    }
    if (result.operationKind == OperationKind::refreshNodeSubscription) {
        const auto id = *result.targetSubscriptionId;
        SubscriptionRefreshResult outcome{id, RefreshStatus::succeeded};
        if (result.status == RequestStatus::cancelled)
            outcome.refreshStatus = RefreshStatus::cancelled;
        else if (failure == stableCode(ErrorCode::Unconfirmed))
            outcome = {id, RefreshStatus::checking, RecoveryAction::verify};
        else if (failure)
            outcome = {id, RefreshStatus::failed, RecoveryAction::retry};
        result.refreshResults.push_back(outcome);
        auto group = std::ranges::find_if(
            next.nodeGroups, [id](const auto& item) { return item.subscriptionId == id; });
        if (group != next.nodeGroups.end()) {
            group->lastRefresh = outcome;
            changed = true;
        }
    }
    return finish(std::move(result), std::move(next), changed);
}

bool DesktopStateStream::finish(RequestResult result, DesktopSnapshot next, bool withCatalog) {
    std::erase(next.pendingRequestIds, result.requestId);
    result.cancellable = false;
    result.eventSequence = snapshot_.eventSequence + 1;
    // 在修改历史和水位之前拒绝不一致的内部结果，允许相同请求重新交付正确结论。
    if (!result.validTerminal()) {
        return false;
    }
    auto& results = next.recentRequestResults;
    if (results.size() == resultLimit) {
        results.erase(results.begin());
    }
    results.push_back(result);
    publish({instance(), *result.eventSequence, std::move(result)}, std::move(next), withCatalog);
    return true;
}

bool DesktopStateStream::beginSessionExit(RuntimeGeneration generation, bool guard) {
    if (!generation.valid() || snapshot_.runtimeGeneration != generation ||
        snapshot_.connectionState != ConnectionState::on || sessionExit_)
        return false;
    // 先撤销已失效的出口。后续归还可能失败，不能让旧详情继续有效。
    auto next = snapshot_;
    next.connectionEnabled = false;
    next.connectedAtUnixMs = 0;
    next.runtimeGeneration.reset();
    next.activeNodeId.reset();
    next.connectionState = ConnectionState::fault;
    next.proxyLeaseState = ProxyLeaseState::releasing;
    RuntimeStateReconciled fact{nextOperationId()};
    fact.error = PublicError{std::string{stableCode(ErrorCode::Unavailable)},
                             guard ? "guardExit" : "coreExit", true, "verify", fact.operationId};
    sessionExit_ = fact;
    publish({instance(), snapshot_.eventSequence + 1, fact}, std::move(next), true);
    return true;
}

void DesktopStateStream::finishSessionExit(bool stopped) {
    if (!sessionExit_)
        return;
    auto fact = std::move(*sessionExit_);
    sessionExit_.reset();
    auto next = snapshot_;
    next.connectionState = stopped ? ConnectionState::off : ConnectionState::fault;
    next.proxyLeaseState = stopped ? ProxyLeaseState::none : ProxyLeaseState::unknown;
    if (!stopped)
        fact.error->code = std::string{stableCode(ErrorCode::Unconfirmed)};
    fact.error->action = "retry";
    publish({instance(), snapshot_.eventSequence + 1, fact}, std::move(next), true);
}

bool DesktopStateStream::finishFallback(RuntimeGeneration generation, NodeId from, NodeId target) {
    if (!generation.valid() || !from.valid() || !target.valid() || from == target ||
        onlineSelectionGeneration() != generation || snapshot_.activeNodeId != from ||
        !snapshot_.fallbackEnabled)
        return false;
    // 运行层已核验实际请求。投影仍须拒绝旧授权、过期出口及跨组结果。
    auto groupOf = [&](NodeId id) -> std::optional<GroupId> {
        for (const auto& group : snapshot_.nodeGroups)
            if (std::ranges::find(group.nodes, id, &NodeSummary::nodeId) != group.nodes.end())
                return group.groupId;
        return {};
    };
    auto scope =
        snapshot_.fallbackGroupId ? snapshot_.fallbackGroupId : groupOf(*snapshot_.selectedNodeId);
    if (!scope || groupOf(target) != scope)
        return false;
    auto next = snapshot_;
    next.activeNodeId = target;
    publish({instance(), snapshot_.eventSequence + 1, RuntimeStateReconciled{nextOperationId()}},
            std::move(next), true);
    return true;
}

bool DesktopStateStream::finishInterruption(RuntimeGeneration generation, NodeId active,
                                            bool stopped) {
    if (!generation.valid() || !active.valid() || activeGeneration() != generation ||
        snapshot_.activeNodeId != active)
        return false;
    auto next = snapshot_;
    next.connectionEnabled = false;
    next.connectedAtUnixMs = 0;
    next.activeNodeId.reset();
    next.runtimeGeneration.reset();
    next.connectionState = stopped ? ConnectionState::off : ConnectionState::fault;
    next.proxyLeaseState = stopped ? ProxyLeaseState::none : ProxyLeaseState::unknown;
    if (stopped)
        next.interruptedNodeId = next.selectedNodeId;
    RuntimeStateReconciled fact{nextOperationId()};
    fact.error = PublicError{
        std::string{stableCode(stopped ? ErrorCode::Unavailable : ErrorCode::Unconfirmed)},
        "upstream", true, stopped ? "retry" : "verify", fact.operationId};
    publish({instance(), snapshot_.eventSequence + 1, fact}, std::move(next), true);
    return true;
}

void DesktopStateStream::setNetworkStatus(NetworkAvailability status) {
    if (snapshot_.networkStatus == status ||
        (status != NetworkAvailability::unknown && status != NetworkAvailability::online &&
         status != NetworkAvailability::offline))
        return;
    // 网络观测独立于连接和测速。保留完整目录与上次测量，避免增量丢失后推断节点故障。
    auto next = snapshot_;
    next.networkStatus = status;
    publish({instance(), snapshot_.eventSequence + 1, RuntimeStateReconciled{nextOperationId()}},
            std::move(next), true);
}

bool DesktopStateStream::finishNetworkRelease(bool stopped) {
    // 归还可能跨越下一次联网通知。以原服务事实判定资格，不把新的网络状态改写回离线。
    if (snapshot_.connectionState != ConnectionState::on || !snapshot_.connectionEnabled ||
        snapshot_.proxyLeaseState != ProxyLeaseState::held || !snapshot_.runtimeGeneration ||
        !snapshot_.selectedNodeId || sessionExit_)
        return false;
    auto next = snapshot_;
    next.connectionEnabled = stopped;
    next.activeNodeId.reset();
    next.connectedAtUnixMs = 0;
    RuntimeStateReconciled fact{nextOperationId()};
    if (stopped) {
        next.runtimeGeneration.reset();
        next.connectionState = ConnectionState::waitingNetwork;
        next.proxyLeaseState = ProxyLeaseState::none;
    } else {
        next.connectionState = ConnectionState::fault;
        next.proxyLeaseState = ProxyLeaseState::unknown;
        fact.error = PublicError{std::string{stableCode(ErrorCode::Unconfirmed)}, "resume", true,
                                 "verify", fact.operationId};
    }
    publish({instance(), snapshot_.eventSequence + 1, fact}, std::move(next), true);
    return true;
}

bool DesktopStateStream::finishNetworkResume(std::optional<RuntimeGeneration> generation,
                                             std::optional<std::string_view> error) {
    if (snapshot_.connectionState != ConnectionState::waitingNetwork ||
        !snapshot_.connectionEnabled || snapshot_.proxyLeaseState != ProxyLeaseState::none ||
        snapshot_.runtimeGeneration || snapshot_.activeNodeId || !snapshot_.validPause() ||
        !validResumeOutcome(generation, error))
        return false;
    if (generation && (snapshot_.networkStatus != NetworkAvailability::online ||
                       !snapshot_.catalogAvailable || !snapshot_.selectedNodeId))
        return false;
    auto next = snapshot_;
    RuntimeStateReconciled fact{nextOperationId()};
    if (generation) {
        // 回退只适用于原服务代次。重新连接按最新已提交的所选重建，直连无代理出口。
        publishConnected(next, *generation);
    } else {
        const bool unknown = error == stableCode(ErrorCode::Unconfirmed);
        next.connectionEnabled = false;
        next.connectionState = unknown ? ConnectionState::fault : ConnectionState::off;
        next.proxyLeaseState = unknown ? ProxyLeaseState::unknown : ProxyLeaseState::none;
        if (error != stableCode(ErrorCode::Cancelled)) {
            if (!unknown && next.routeMode != RouteMode::direct)
                next.interruptedNodeId = next.selectedNodeId;
            fact.error = PublicError{std::string{*error}, "resume", true,
                                     unknown ? "verify" : "retry", fact.operationId};
        }
    }
    publish({instance(), snapshot_.eventSequence + 1, fact}, std::move(next), true);
    return true;
}

void DesktopStateStream::reconcileShutdown(bool stopped) {
    if (stopped && snapshot_.connectionState == ConnectionState::off &&
        snapshot_.proxyLeaseState == ProxyLeaseState::none) {
        return;
    }
    RuntimeStateReconciled fact{nextOperationId()};
    if (!stopped) {
        fact.error = PublicError{std::string{stableCode(ErrorCode::Unconfirmed)}, "shutdown", true,
                                 "retry", fact.operationId};
    }
    auto next = snapshot_;
    next.connectionEnabled = false;
    next.interruptedNodeId.reset();
    next.connectedAtUnixMs = 0;
    if (stopped) {
        next.activeNodeId.reset();
        next.runtimeGeneration.reset();
    }
    next.connectionState = stopped ? ConnectionState::off : ConnectionState::fault;
    next.proxyLeaseState = stopped ? ProxyLeaseState::none : ProxyLeaseState::unknown;
    publish({instance(), snapshot_.eventSequence + 1, fact}, std::move(next),
            snapshot_.runtimeGeneration.has_value());
}

void DesktopStateStream::publish(DesktopEvent event, DesktopSnapshot next, bool withCatalog) {
    // 等待联网时已经没有代次，关闭与退出仍须交付撤销后的完整快照。
    if (snapshot_.connectionState == ConnectionState::waitingNetwork &&
        next.connectionState != ConnectionState::waitingNetwork)
        withCatalog = true;
    // 关闭、退出、到期成功或失败都在同一发布点撤销恢复计划，补发不重造暂停。
    if (snapshot_.pauseId && next.connectionState != ConnectionState::paused) {
        next.pauseId = next.resumeAtUtc = 0;
        withCatalog = true;
    }
    if (next.connectionState != ConnectionState::off ||
        next.selectedNodeId != next.interruptedNodeId || next.routeMode == RouteMode::direct)
        next.interruptedNodeId.reset();
    const bool changedService = next.connectionEnabled != snapshot_.connectionEnabled ||
                                next.runtimeGeneration != snapshot_.runtimeGeneration;
    // 发布时只启动一次稳态计时，不随墙钟校准或目录更新重置。
    if (next.connectionState == ConnectionState::on &&
        snapshot_.connectionState != ConnectionState::on)
        connectedAt_ = std::chrono::steady_clock::now();
    if (!next.connectionEnabled || next.runtimeGeneration != snapshot_.runtimeGeneration ||
        next.routeMode == RouteMode::direct)
        previousNode_.reset();
    else if (next.selectedNodeId != snapshot_.selectedNodeId)
        previousNode_ = snapshot_.selectedNodeId;
    next.eventSequence = event.eventSequence;
    event.protocolVersion = next.protocolVersion;
    event.catalogRevision = next.catalogRevision;
    event.runtimeRevision = next.runtimeRevision;
    event.runtimeGeneration = next.runtimeGeneration;
    event.connectionState = next.connectionState;
    event.proxyLeaseState = next.proxyLeaseState;
    if (withCatalog) {
        event.catalogSnapshot = std::make_shared<const DesktopSnapshot>(next);
    }

    // 先冻结完整发布点。并发入口只能看见发布前或发布后的重投结论。
    const bool expire = std::holds_alternative<RequestResult>(event.payload) &&
                        snapshot_.recentRequestResults.size() == resultLimit;
    {
        std::lock_guard lock(registryMutex_);
        if (expire) {
            auto id = snapshot_.recentRequestResults.front().requestId;
            auto& expired = requests_.at(id);
            auto error =
                rejected(stableCode(ErrorCode::RequestExpired), expired.ingressSequence, id);
            history_.push_back(event);
            expired.receipt->error = std::move(error);
        } else {
            history_.push_back(event);
        }
        if (history_.size() > historyLimit) {
            history_.pop_front();
        }
        // 逐源结论与快照在同一发布点生效。汇总后只保留未明组身份用于迟到查证。
        if (const auto* fact = std::get_if<SubscriptionRefreshFact>(&event.payload)) {
            auto& entry = requests_.at(fact->requestId);
            entry.batch->results.push_back(fact->source);
            if (fact->source.refreshStatus == RefreshStatus::succeeded)
                entry.batch->catalogRevision = next.catalogRevision;
            if (fact->source.refreshStatus == RefreshStatus::checking)
                entry.checkingSource = fact->source.subscriptionId;
        } else if (const auto* result = std::get_if<RequestResult>(&event.payload);
                   result && result->operationKind == OperationKind::refreshAllNodeSubscriptions) {
            requests_.at(result->requestId).batch.reset();
        }
        snapshot_ = std::move(next);
    }
    // 切代先摘除高频源。可靠事件仍按原水位独立发布。
    if (changedService && changeGeneration_) {
        const auto current =
            snapshot_.connectionEnabled ? snapshot_.runtimeGeneration : std::nullopt;
        changeGeneration_(current.value_or(RuntimeGeneration{}));
    }
    for (auto& receiver : receivers_) {
        receiver->send(event);
    }
}

Subscription DesktopStateStream::subscribe(SubscribeToDesktopEvents request,
                                           std::function<void(DesktopEvent)> receive) {
    std::erase_if(receivers_, [](const auto& receiver) { return receiver->finished(); });
    const auto latest = snapshot_.eventSequence;
    DesktopEvent reset{instance(), latest, ResyncRequired{}};
    auto reject = [&](ErrorCode code) {
        reset.payload = PublicError{std::string{stableCode(code)}, "subscribe", false, "reload",
                                    nextOperationId()};
        receive(std::move(reset));
        return Subscription{};
    };
    if (!request.protocolVersion.supported()) {
        return reject(ErrorCode::InvalidInput);
    }
    constexpr std::size_t receiverLimit = 8;
    if (receivers_.size() >= receiverLimit) {
        return reject(ErrorCode::Busy);
    }
    try {
        // 启动失败时仍需向同一个接收方交付一次明确拒绝。
        receivers_.emplace_back(std::make_unique<Receiver>(receive));
    } catch (const std::system_error&) {
        return reject(ErrorCode::Unavailable);
    }
    auto& receiver = receivers_.back();
    if (request.sdkInstanceId != instance() || request.afterEventSequence > latest ||
        latest - request.afterEventSequence > history_.size()) {
        receiver->send(std::move(reset));
    } else {
        // 补发和后续实时推送都在决策队列入同一个邮箱，交界没有丢失窗口。
        for (const auto& event : history_) {
            if (event.eventSequence > request.afterEventSequence) {
                receiver->send(event);
            }
        }
    }
    return receiver->handle();
}

} // namespace nuclearboat::sdk::application
