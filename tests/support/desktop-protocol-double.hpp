// 测试替身 · U12、U25、I10、B04、B10、B11。只实现公开端口，不链接 SDK。
// 首开使用单独的只读模式，异步交付空目录和拒绝回执。其余场景自行控制事件与终态。
#pragma once

#include "desktop-commands.hpp"
#include "desktop-events.hpp"
#include "desktop-queries.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <utility>

namespace nuclearboat::tests {

struct DesktopProtocolDouble final : contract::DesktopCommands,
                                     contract::DesktopQueries,
                                     contract::DesktopEvents {
    using Task = std::function<void()>;
    std::deque<Task> queue;
    int writes{};
    int snapshots{};
    int subscriptions{};
    int rateSubscriptions{}, rateReleases{};
    contract::SubscribeToTelemetry rateInput;
    std::function<void(contract::ConnectionRateSample)> publishRate;
    contract::SubscribeToDesktopEvents lastSubscription;
    int released{};
    int resultQueries{};
    bool delayResult{};
    int activeResultQueries{};
    std::map<std::uint64_t, std::function<void(contract::RequestResult)>> pendingReplies;
    std::function<void(contract::RequestResult)> deliverResult;
    contract::RequestStatus resultStatus{contract::RequestStatus::unknown};
    contract::DesktopSnapshot snapshot;
    contract::RequestId submitted;
    contract::CommandPayload payload;
    std::function<void(contract::PreviewReply)> preview;
    contract::PreviewImport input;
    int cancellations{};
    std::function<void(contract::DesktopEvent)> publish;
    std::function<void(contract::CommandReceipt)> receipt;
    // 由宿主测试单独注入，不属于 UI 可见的三个公开接口。
    std::function<void(Task)> beginDesktopShutdown;

    DesktopProtocolDouble() {
        snapshot.sdkInstanceId = contract::SdkInstanceId{7};
        snapshot.eventSequence = 39;
    }
    // 仅在创建窗口之前使用。句柄的所有者先于替身释放。
    void useFirstLaunchSnapshot() {
        firstLaunch_ = true;
        snapshot = {};
        snapshot.sdkInstanceId = contract::SdkInstanceId{7};
        snapshot.catalogAvailable = true;
        snapshot.catalogRevision = contract::CatalogRevision{1};
        snapshot.runtimeRevision = contract::RuntimeRevision{1};
    }
    void drain() {
        while (!queue.empty()) {
            auto task = std::move(queue.front());
            queue.pop_front();
            task();
        }
    }
    void submitCommand(contract::DesktopCommand command,
                       std::function<void(contract::CommandReceipt)> callback) override {
        ++writes;
        if (firstLaunch_) {
            auto failure = unsupported();
            failure.requestId = command.requestId;
            queue.push_back(
                [callback = std::move(callback),
                 value = contract::CommandReceipt{snapshot.sdkInstanceId, command.requestId,
                                                  std::move(failure)}] { callback(value); });
            return;
        }
        submitted = command.requestId;
        payload = command.payload;
        receipt = std::move(callback);
    }
    contract::QueryHandle runQuery(contract::GetDesktopSnapshot query,
                                   std::function<void(contract::SnapshotReply)> reply) override {
        ++snapshots;
        if (firstLaunch_) {
            return enqueueQuery(
                std::move(reply),
                contract::SnapshotReply{query.queryId, snapshot.sdkInstanceId, snapshot});
        }
        reply({query.queryId, snapshot.sdkInstanceId, snapshot});
        return {};
    }
    contract::QueryHandle
    runQuery(contract::GetRequestResult query,
             std::function<void(contract::RequestResultReply)> reply) override {
        ++resultQueries;
        if (firstLaunch_) {
            return enqueueQuery(
                std::move(reply),
                contract::RequestResultReply{query.queryId, snapshot.sdkInstanceId, unsupported()});
        }
        if (delayResult) {
            deliverResult = [id = query.queryId, instance = snapshot.sdkInstanceId,
                             callback = std::move(reply)](contract::RequestResult result) {
                callback({id, instance, std::move(result)});
            };
            pendingReplies[query.requestId.value] = deliverResult;
            ++activeResultQueries;
            return {query.queryId, [this] { --activeResultQueries; }};
        }
        reply({query.queryId, snapshot.sdkInstanceId,
               contract::RequestResult{query.requestId, resultStatus}});
        return {};
    }
    std::function<void(contract::ConnectionDetailsReply)> replyConnectionDetails;
    contract::GetConnectionDetails connectionDetailsInput{};
    contract::QueryHandle
    runQuery(contract::GetConnectionDetails query,
             std::function<void(contract::ConnectionDetailsReply)> receive) override {
        if (firstLaunch_)
            return enqueueQuery(std::move(receive),
                                contract::ConnectionDetailsReply{
                                    query.queryId, snapshot.sdkInstanceId, unsupported()});
        connectionDetailsInput = query;
        replyConnectionDetails = std::move(receive);
        return {query.queryId, [this] { ++cancellations; }};
    }
    contract::ListProxyLogs proxyLogInput{};
    contract::ListDnsLogs dnsLogInput{};
    std::function<void(contract::ActivityLogReply)> replyActivity;
    int activityQueries{};
    contract::QueryHandle runQuery(contract::ListProxyLogs query,
                                   std::function<void(contract::ActivityLogReply)> reply) override {
        proxyLogInput = query;
        return readActivity(query.queryId, std::move(reply));
    }
    contract::QueryHandle runQuery(contract::ListDnsLogs query,
                                   std::function<void(contract::ActivityLogReply)> reply) override {
        dnsLogInput = query;
        return readActivity(query.queryId, std::move(reply));
    }
    contract::QueryHandle readActivity(contract::QueryId id,
                                       std::function<void(contract::ActivityLogReply)> reply) {
        ++activityQueries;
        if (firstLaunch_)
            return enqueueQuery(std::move(reply), contract::ActivityLogReply{
                                                      id, snapshot.sdkInstanceId, unsupported()});
        replyActivity = std::move(reply);
        return {id, [this] { ++cancellations; }};
    }
    using PredictionReply = contract::QueryReply<contract::DomainRoutePrediction>;
    std::function<void(PredictionReply)> replyPrediction;
    contract::PredictDomainRoute predictionInput{};
    contract::QueryHandle runQuery(contract::PredictDomainRoute query,
                                   std::function<void(PredictionReply)> reply) override {
        if (firstLaunch_)
            return enqueueQuery(
                std::move(reply),
                PredictionReply{query.queryId, snapshot.sdkInstanceId, unsupported()});
        predictionInput = std::move(query);
        replyPrediction = std::move(reply);
        return {predictionInput.queryId, [this] { ++cancellations; }};
    }
    using ProfileReply = contract::QueryReply<contract::RoutingProfileDetails>;
    std::function<void(ProfileReply)> replyProfile;
    contract::GetRoutingProfile profileInput{};
    contract::QueryHandle runQuery(contract::GetRoutingProfile query,
                                   std::function<void(ProfileReply)> reply) override {
        if (firstLaunch_)
            return enqueueQuery(std::move(reply),
                                ProfileReply{query.queryId, snapshot.sdkInstanceId, unsupported()});
        profileInput = query;
        replyProfile = std::move(reply);
        return {query.queryId, [this] { ++cancellations; }};
    }
    std::function<void(contract::NodeDetailsReply)> replyDetails;
    contract::GetNodeDetails detailsInput{};
    contract::QueryHandle
    runQuery(contract::GetNodeDetails query,
             std::function<void(contract::NodeDetailsReply)> receive) override {
        if (firstLaunch_)
            return enqueueQuery(
                std::move(receive),
                contract::NodeDetailsReply{query.queryId, snapshot.sdkInstanceId, unsupported()});
        detailsInput = query;
        replyDetails = std::move(receive);
        return {query.queryId, [this] { ++cancellations; }};
    }
    contract::QueryHandle runQuery(contract::PreviewImport query,
                                   std::function<void(contract::PreviewReply)> reply) override {
        if (firstLaunch_) {
            return enqueueQuery(
                std::move(reply),
                contract::PreviewReply{query.queryId, snapshot.sdkInstanceId, unsupported()});
        }
        input = query;
        preview = std::move(reply);
        return {query.queryId, [this] { ++cancellations; }};
    }
    contract::Subscription
    subscribeToTelemetry(contract::SubscribeToTelemetry request,
                         std::function<void(contract::ConnectionRateSample)> callback) override {
        ++rateSubscriptions;
        rateInput = request;
        publishRate = std::move(callback);
        return contract::Subscription{[this] { ++rateReleases; }};
    }
    contract::Subscription
    subscribeToDesktopEvents(contract::SubscribeToDesktopEvents request,
                             std::function<void(contract::DesktopEvent)> callback) override {
        ++subscriptions;
        lastSubscription = request;
        publish = std::move(callback);
        return contract::Subscription{[this] {
            ++released;
            if (firstLaunch_) {
                publish = {};
            }
        }};
    }

private:
    bool firstLaunch_{};
    std::uint64_t nextOperation_{1};
    contract::PublicError unsupported() {
        return {"FEATURE.UNSUPPORTED", "accept", false, "none",
                contract::OperationId{nextOperation_++}};
    }

    // drain 和取消都由测试线程推进。先取走回调的一方获胜，另一方不再观察到它。
    template <typename Reply>
    contract::QueryHandle enqueueQuery(std::function<void(Reply)> deliver, Reply value) {
        auto waiting = std::make_shared<std::function<void(Reply)>>(std::move(deliver));
        auto id = value.queryId;
        queue.push_back([waiting, value = std::move(value)]() mutable {
            if (auto callback = std::exchange(*waiting, {})) {
                callback(std::move(value));
            }
        });
        return {id, [this, waiting] {
                    if (std::exchange(*waiting, {})) {
                        ++cancellations;
                    }
                }};
    }
};

} // namespace nuclearboat::tests
