// D01.6 · 截断或延后公开端口中的投递。所有受理、写入、结果与水位来自真实 SDK。
// 验证　E2E-13。探针只跟踪固定样例的编号与次数，绝不记录地址或用户内容。
#pragma once
#include "desktop-commands.hpp"
#include "desktop-events.hpp"
#include "desktop-queries.hpp"

#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <utility>

namespace nuclearboat::tests {
class WindowDeliveryProbe final : public contract::DesktopCommands,
                                  public contract::DesktopQueries,
                                  public contract::DesktopEvents {
    contract::DesktopCommands& commands_;
    contract::DesktopQueries& queries_;
    contract::DesktopEvents& events_;

public:
    struct Counters {
        std::atomic_int subscriptions{}, activeReads{}, dropped{}, events{};
        std::atomic<std::uint64_t> lastDelivered{};
    };
    std::shared_ptr<Counters> counts = std::make_shared<Counters>();
    int snapshots{}, lookups{}, writes{};
    contract::RequestId submitted, queried;
    std::function<void()> beforeSubscribe;
    std::uint64_t dropFrom{}, dropThrough{};
    bool omitRecentResults{};

    WindowDeliveryProbe(contract::DesktopCommands& commands, contract::DesktopQueries& queries,
                        contract::DesktopEvents& events)
        : commands_(commands), queries_(queries), events_(events) {}

    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> receive) override {
        ++writes;
        submitted = command.requestId;
        auto deferred = std::make_shared<std::promise<std::function<void()>>>();
        lateReceipt_ = deferred->get_future();
        commands_.submitCommand(std::move(command), [deferred, receive = std::move(receive)](
                                                        contract::CommandReceipt reply) {
            deferred->set_value([receive, reply] { receive(reply); });
        });
    }

    auto& lateReceipt() { return lateReceipt_; }

    contract::QueryHandle runQuery(contract::GetDesktopSnapshot query,
                                   std::function<void(contract::SnapshotReply)> receive) override {
        ++snapshots;
        return track(
            queries_.runQuery(query, [omit = omitRecentResults,
                                      receive = std::move(receive)](contract::SnapshotReply reply) {
                // 协议允许快照只带部分近期结果。明细仍必须从原 SDK 查询。
                if (auto* snapshot = std::get_if<contract::DesktopSnapshot>(&reply.result);
                    omit && snapshot)
                    snapshot->recentRequestResults.clear();
                receive(std::move(reply));
            }));
    }
    contract::QueryHandle
    runQuery(contract::GetRequestResult query,
             std::function<void(contract::RequestResultReply)> receive) override {
        ++lookups;
        queried = query.requestId;
        return track(queries_.runQuery(query, std::move(receive)));
    }
    contract::QueryHandle
    runQuery(contract::GetNodeDetails query,
             std::function<void(contract::NodeDetailsReply)> receive) override {
        return track(queries_.runQuery(query, std::move(receive)));
    }
    contract::QueryHandle runQuery(contract::PreviewImport query,
                                   std::function<void(contract::PreviewReply)> receive) override {
        return track(queries_.runQuery(std::move(query), std::move(receive)));
    }
    contract::Subscription
    subscribeToDesktopEvents(contract::SubscribeToDesktopEvents request,
                             std::function<void(contract::DesktopEvent)> receive) override {
        if (auto before = std::exchange(beforeSubscribe, {}))
            before();
        ++counts->subscriptions;
        auto original = std::make_shared<contract::Subscription>(events_.subscribeToDesktopEvents(
            request, [state = counts, first = dropFrom, last = dropThrough,
                      receive = std::move(receive)](contract::DesktopEvent event) {
                if (first && event.eventSequence >= first && event.eventSequence <= last) {
                    ++state->dropped;
                    return;
                }
                ++state->events;
                state->lastDelivered = event.eventSequence;
                receive(std::move(event));
            }));
        return contract::Subscription{[state = counts, original] {
            original->release();
            --state->subscriptions;
        }};
    }

private:
    std::future<std::function<void()>> lateReceipt_;
    contract::QueryHandle track(contract::QueryHandle handle) {
        auto original = std::make_shared<contract::QueryHandle>(std::move(handle));
        ++counts->activeReads;
        return {original->queryId(), [state = counts, original] {
                    original->cancel();
                    --state->activeReads;
                }};
    }
};
} // namespace nuclearboat::tests
