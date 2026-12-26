// M12 · 查询、订阅和受理均可晚到。以窗口寿命、查询 ID、实例、订阅代次分别判定。
// 验证　U12、B04、B10。缺失终态只查原请求，绝不自动重发。
#include "sdk-client.hpp"
#include "catalog-client.hpp"

#include "desktop-commands.hpp"
#include "desktop-events.hpp"
#include "desktop-queries.hpp"

#include <QTimer>

#include <algorithm>
#include <optional>
#include <utility>
#include <variant>

namespace nuclearboat::ui::presentation {
using namespace contract;

namespace {
bool confirmedOff(ConnectionState state, ProxyLeaseState lease) {
    return state == ConnectionState::off &&
           (lease == ProxyLeaseState::none || lease == ProxyLeaseState::restored);
}
bool releaseFault(ConnectionState state, ProxyLeaseState lease) {
    return state == ConnectionState::fault &&
           (lease == ProxyLeaseState::unknown || lease == ProxyLeaseState::stillOwned);
}
} // namespace

struct SdkClient::Binding : std::enable_shared_from_this<Binding> {
    DesktopCommands& commands;
    DesktopQueries& queries;
    DesktopEvents& events;
    Post post;
    Observe observe;
    ConnectionView view;
    SdkInstanceId instance;
    std::shared_ptr<CatalogClient> catalog;
    std::uint64_t generation{};
    std::optional<QueryId> snapshotId;
    std::optional<QueryId> resultId;
    std::optional<RequestId> pending;
    bool refreshStop{};
    bool retryStopAfterSync{};
    bool closing{};
    QueryHandle snapshotQuery;
    QueryHandle resultQuery;
    Subscription stream;
    QTimer deadline;

    Binding(DesktopCommands& writes, DesktopQueries& reads, DesktopEvents& updates, Post dispatch)
        : commands(writes), queries(reads), events(updates), post(std::move(dispatch)) {
        deadline.setSingleShot(true);
    }

    // 只有接收队列能提升弱引用。SDK 回调与析构并发时不会在后台线程析构定时器。
    template <class T, class F> auto deliver(F consume) {
        return [weak = weak_from_this(), dispatch = post, consume](T value) {
            dispatch([weak, consume, value = std::move(value)] {
                if (auto self = weak.lock()) {
                    consume(*self, value);
                }
            });
        };
    }

    void finish(StopState outcome, bool projectionFollows = false) {
        pending.reset();
        resultId.reset();
        resultQuery.cancel();
        // 补快照期间仍可能收到原命令的迟到拒绝，不能一并撤销快照的超时保护。
        if (!snapshotId) {
            deadline.stop();
        }
        view.stop = outcome;
        if (std::exchange(refreshStop, false))
            catalog->finishRefreshStop(outcome, view.confirmedOff, projectionFollows);
    }

    void fail(SyncState problem) {
        retryStopAfterSync = false;
        ++generation;
        deadline.stop();
        snapshotId.reset();
        snapshotQuery.cancel();
        stream.release();
        if (pending) {
            finish(StopState::Unknown, true);
        }
        view.sync = problem;
        view.confirmedOff = false;
        catalog->pause(true);
        observe(view);
    }

    void synchronize() {
        if (snapshotId) {
            return;
        }
        ++generation;
        stream.release();
        resultId.reset();
        resultQuery.cancel();
        deadline.start(3000);
        view.sync = SyncState::Loading;
        view.confirmedOff = false;
        snapshotId = QueryId{nextClientId()};
        catalog->pause(false);
        snapshotQuery =
            queries.runQuery(GetDesktopSnapshot{*snapshotId},
                             deliver<SnapshotReply>([](Binding& self, const auto& reply) {
                                 self.receiveSnapshot(reply);
                             }));
        observe(view);
    }

    void receiveSnapshot(const SnapshotReply& reply) {
        if (reply.queryId != snapshotId) {
            return;
        }
        snapshotId.reset();
        snapshotQuery.cancel();
        deadline.stop();
        const auto* value = std::get_if<DesktopSnapshot>(&reply.result);
        if (!reply.protocolVersion.supported() || (value && !value->protocolVersion.supported())) {
            return fail(SyncState::Incompatible);
        }
        if (!value || !reply.sdkInstanceId.valid() || reply.sdkInstanceId != value->sdkInstanceId ||
            (instance == reply.sdkInstanceId && value->eventSequence < view.sequence)) {
            return fail(SyncState::Unavailable);
        }
        if (instance.valid() && instance != reply.sdkInstanceId) {
            finish(pending ? StopState::Unknown : StopState::Idle, true);
        }
        instance = reply.sdkInstanceId;
        view.sync = SyncState::Ready;
        view.sequence = value->eventSequence;
        view.confirmedOff = confirmedOff(value->connectionState, value->proxyLeaseState);
        view.releaseFault = releaseFault(value->connectionState, value->proxyLeaseState);
        stream = events.subscribeToDesktopEvents(
            {instance, view.sequence},
            deliver<DesktopEvent>([epoch = generation](Binding& self, const auto& event) {
                if (epoch == self.generation) {
                    self.receiveEvent(event);
                }
            }));
        if (pending) {
            const auto& results = value->recentRequestResults;
            auto found = std::ranges::find(results, *pending, &RequestResult::requestId);
            if (found != results.end()) {
                acceptResult(*found, true);
            } else {
                verifyResult();
            }
        }
        observe(view);
        catalog->restore(*value, view.confirmedOff, pending);
        if (std::exchange(retryStopAfterSync, false)) {
            disconnect(true);
        }
    }

    void receiveEvent(const DesktopEvent& event) {
        if (!event.protocolVersion.supported()) {
            return fail(SyncState::Incompatible);
        }
        if (std::holds_alternative<PublicError>(event.payload)) {
            return fail(SyncState::Unavailable);
        }
        if (event.sdkInstanceId != instance ||
            std::holds_alternative<ResyncRequired>(event.payload)) {
            return synchronize();
        }
        if (event.eventSequence <= view.sequence) {
            return;
        }
        // 自发核查与请求结果共享序号，但核查事件没有用户请求身份。
        const auto* result = std::get_if<RequestResult>(&event.payload);
        if (event.eventSequence != view.sequence + 1 ||
            (result && result->eventSequence && result->eventSequence != event.eventSequence)) {
            return synchronize();
        }
        const auto& frozen = event.catalogSnapshot;
        if (frozen && (!frozen->protocolVersion.supported() || frozen->sdkInstanceId != instance ||
                       frozen->eventSequence != event.eventSequence ||
                       frozen->catalogRevision != event.catalogRevision ||
                       frozen->runtimeRevision != event.runtimeRevision ||
                       frozen->runtimeGeneration != event.runtimeGeneration ||
                       frozen->connectionState != event.connectionState ||
                       frozen->proxyLeaseState != event.proxyLeaseState)) {
            return synchronize();
        }
        view.sequence = event.eventSequence;
        view.confirmedOff = confirmedOff(event.connectionState, event.proxyLeaseState);
        view.releaseFault = releaseFault(event.connectionState, event.proxyLeaseState);
        if (result && pending == result->requestId) {
            acceptResult(*result, true);
        }
        observe(view);
        catalog->receive(event, view.confirmedOff);
    }

    void acceptResult(const RequestResult& result, bool projectionFollows = false) {
        if (refreshStop &&
            (result.operationKind != OperationKind::setConnectionEnabled || result.targetNodeId ||
             (result.status == RequestStatus::pending ? !result.validPending()
                                                      : !result.validTerminal())))
            return finish(StopState::Unknown, projectionFollows);
        switch (result.status) {
        case RequestStatus::pending:
            // 回复只是一次观察，继续追踪同一标识。不能让仍在执行的操作变成未知终态。
            resultId.reset();
            resultQuery.cancel();
            deadline.start(3000);
            break;
        case RequestStatus::succeeded:
            finish(StopState::Succeeded, projectionFollows);
            break;
        case RequestStatus::cancelled:
        case RequestStatus::failed:
            finish(result.error && result.error->code == "RUNTIME.UNCONFIRMED" ? StopState::Unknown
                                                                               : StopState::Failed,
                   projectionFollows);
            break;
        default:
            finish(StopState::Unknown, projectionFollows);
            break;
        }
    }

    void verifyResult() {
        if (!pending || resultId) {
            return;
        }
        resultId = QueryId{nextClientId()};
        deadline.start(3000);
        resultQuery =
            queries.runQuery(GetRequestResult{*resultId, instance, *pending},
                             deliver<RequestResultReply>([](Binding& self, const auto& reply) {
                                 if (reply.queryId != self.resultId) {
                                     return;
                                 }
                                 if (!reply.protocolVersion.supported()) {
                                     return self.fail(SyncState::Incompatible);
                                 }
                                 const auto* result = std::get_if<RequestResult>(&reply.result);
                                 if (result && self.pending == result->requestId &&
                                     self.instance == reply.sdkInstanceId) {
                                     if (result->eventSequence &&
                                         *result->eventSequence > self.view.sequence)
                                         return self.synchronize();
                                     self.acceptResult(*result);
                                 } else {
                                     self.finish(StopState::Unknown);
                                 }
                                 self.observe(self.view);
                             }));
    }

    bool disconnect(bool retry, bool duringRefresh = false) {
        if (pending || view.sync != SyncState::Ready || (closing && !retry)) {
            return false;
        }
        pending = RequestId{nextClientId()};
        refreshStop = duringRefresh;
        view.stop = StopState::Waiting;
        deadline.start(3000);
        CommandPayload payload =
            retry ? CommandPayload{RetryProxyRelease{}} : CommandPayload{SetConnectionEnabled{false}};
        commands.submitCommand({instance, *pending, std::move(payload)},
                               deliver<CommandReceipt>([](Binding& self, const auto& receipt) {
                                   if (self.pending != receipt.requestId ||
                                       self.instance != receipt.sdkInstanceId) {
                                       return;
                                   }
                                   if (!receipt.protocolVersion.supported()) {
                                       return self.fail(SyncState::Incompatible);
                                   }
                                   if (!receipt.accepted()) {
                                       self.finish(StopState::Rejected);
                                       self.observe(self.view);
                                   }
                               }));
        observe(view);
        return true;
    }
};

SdkClient::SdkClient(DesktopCommands& commands, DesktopQueries& queries, DesktopEvents& events,
                     Post post)
    : binding_(std::make_shared<Binding>(commands, queries, events, std::move(post))) {
    binding_->catalog = std::make_shared<CatalogClient>(
        commands, queries, events, binding_->post,
        [weak = binding_->weak_from_this()] {
            if (auto self = weak.lock())
                self->synchronize();
        },
        [weak = binding_->weak_from_this()] {
            const auto self = weak.lock();
            return self && self->disconnect(false, true);
        });
    auto& timer = binding_->deadline;
    QObject::connect(&timer, &QTimer::timeout, &timer, [weak = binding_->weak_from_this()] {
        if (auto binding = weak.lock()) {
            if (binding->snapshotId) {
                binding->fail(SyncState::Unavailable);
            } else if (binding->resultId) {
                binding->finish(StopState::Unknown);
                binding->observe(binding->view);
            } else if (binding->pending) {
                binding->synchronize();
            }
        }
    });
}

SdkClient::~SdkClient() {
    binding_->catalog->detach();
}

CatalogActions SdkClient::catalogActions(std::shared_ptr<ImportFileSelection> files,
                                         std::shared_ptr<ExportFileSelection> exports) const {
    return binding_->catalog->actions(std::move(files), std::move(exports));
}

void SdkClient::observeCatalog(std::function<void(CatalogView)> observe) {
    binding_->catalog->observe(std::move(observe));
}

void SdkClient::start(Observe observe) {
    auto binding = binding_;
    if (!binding->observe && observe) {
        binding->observe = std::move(observe);
        binding->synchronize();
    }
}

bool SdkClient::requestDisconnect() {
    auto binding = binding_;
    return binding->disconnect(false);
}

void SdkClient::beginShutdown() {
    auto binding = binding_;
    if (binding->closing)
        return;
    binding->closing = true;
    binding->catalog->beginShutdown();
    if (binding->observe)
        binding->observe(binding->view);
}

void SdkClient::retryShutdown() {
    auto binding = binding_;
    if (!binding->closing)
        beginShutdown();
    if (binding->pending)
        return;
    if (binding->view.sync == SyncState::Ready) {
        binding->disconnect(true);
    } else if (binding->observe) {
        binding->retryStopAfterSync = true;
        binding->synchronize();
    }
}

} // namespace nuclearboat::ui::presentation
