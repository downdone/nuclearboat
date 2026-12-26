// D01.5 · 受控会话只用内存目录。等待仅在测试驱动线程发生，SDK 的回调不阻塞。
// 验证　U26、I6-5、B05、B08、B12。所有读写通过公开命令和查询接口。
#pragma once

#include "desktop-requests.hpp"
#include "offline-catalog.hpp"

#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>
#include <utility>

namespace nuclearboat::tests::session {
using namespace contract;
using namespace sdk::application;

struct ReadOnlyCatalog final : LocalCatalogStore {
    std::optional<LocalCatalog> readCatalog() override {
        return LocalCatalog{{2, 2}, {{2, "server.invalid", 80, "A"}}, 2};
    }
    CommitState saveCatalog(const CatalogWrite&, const LocalCatalog&) override {
        return CommitState::NotCommitted;
    }
    std::optional<CommitReceipt> inspectCommit(std::string_view) const override { return {}; }
};

inline auto catalog() {
    return std::make_unique<OfflineCatalog>(std::make_unique<ReadOnlyCatalog>());
}

inline DesktopCommand start(SdkInstanceId instance, std::uint64_t request) {
    return {instance, RequestId{request},
            SetConnectionEnabled{true, NodeId{2}, CatalogRevision{2}, RuntimeRevision{2}}};
}

inline DesktopCommand stop(SdkInstanceId instance, std::uint64_t request) {
    return {instance, RequestId{request}, SetConnectionEnabled{false}};
}

template <typename T> T await(std::promise<T>& promise) {
    auto response = promise.get_future();
    if (response.wait_for(std::chrono::seconds(3)) != std::future_status::ready) {
        throw std::runtime_error("SDK reply timeout");
    }
    return response.get();
}

template <typename Value, typename Input> Value read(DesktopQueries& queries, Input input) {
    auto promise = std::make_shared<std::promise<QueryReply<Value>>>();
    auto handle = queries.runQuery(std::move(input), [promise](QueryReply<Value> reply) {
        promise->set_value(std::move(reply));
    });
    return std::get<Value>(await(*promise).result);
}

inline DesktopSnapshot snapshot(DesktopQueries& queries) {
    return read<DesktopSnapshot>(queries, GetDesktopSnapshot{QueryId{81}});
}

inline RequestResult result(DesktopQueries& queries, SdkInstanceId instance,
                            std::uint64_t request) {
    return read<RequestResult>(queries,
                               GetRequestResult{QueryId{82}, instance, RequestId{request}});
}

inline CommandReceipt submit(DesktopCommands& commands, DesktopCommand command) {
    auto promise = std::make_shared<std::promise<CommandReceipt>>();
    commands.submitCommand(std::move(command), [promise](CommandReceipt receipt) {
        promise->set_value(std::move(receipt));
    });
    return await(*promise);
}

// 受理回调可能早于开启任务入队。第一个读跨过分派，第二个读在执行任务之后。
inline DesktopSnapshot afterStart(DesktopQueries& queries) {
    (void)snapshot(queries);
    return snapshot(queries);
}
} // namespace nuclearboat::tests::session
