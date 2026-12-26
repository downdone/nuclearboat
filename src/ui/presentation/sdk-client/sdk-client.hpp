// M12 · 呈现层唯一的协议入口。宿主提供长于 SDK 的 UI 串行投递器，禁止内联执行。
// 验证　tests/ui/presentation/sdk-client/sdk-client.unit-tests.cpp、B04
#pragma once

#include "desktop-catalog-view.hpp"

#include <cstdint>
#include <functional>
#include <memory>

namespace nuclearboat::contract {
class DesktopCommands;
class DesktopEvents;
class DesktopQueries;
} // namespace nuclearboat::contract

namespace nuclearboat::ui::presentation {
class ImportFileSelection;
struct ExportFileSelection;

enum class SyncState { Loading, Ready, Incompatible, Unavailable };
enum class StopState { Idle, Waiting, Succeeded, Rejected, Failed, Unknown };

struct ConnectionView {
    SyncState sync{SyncState::Loading};
    StopState stop{StopState::Idle};
    bool confirmedOff{};
    std::uint64_t sequence{};
    bool releaseFault{};
    [[nodiscard]] bool needsCloseRetry() const {
        return sync == SyncState::Unavailable || sync == SyncState::Incompatible ||
               (sync == SyncState::Ready && stop != StopState::Waiting &&
                (releaseFault || stop == StopState::Failed || stop == StopState::Rejected ||
                 stop == StopState::Unknown));
    }
};

class SdkClient final {
public:
    using Post = std::function<void(std::function<void()>)>;
    using Observe = std::function<void(ConnectionView)>;

    // 仅在 UI 线程使用。借用的三个端口比本对象长寿，析构撤销本代查询和订阅。
    SdkClient(contract::DesktopCommands& commands, contract::DesktopQueries& queries,
              contract::DesktopEvents& events, Post post);
    ~SdkClient();
    SdkClient(const SdkClient&) = delete;
    SdkClient& operator=(const SdkClient&) = delete;

    // 单次绑定。只有通过版本和实例核验的完整快照才允许提交。
    void start(Observe observe);
    void observeCatalog(std::function<void(CatalogView)> observe);
    [[nodiscard]] CatalogActions
    catalogActions(std::shared_ptr<ImportFileSelection> files = {},
                   std::shared_ptr<ExportFileSelection> exports = {}) const;
    [[nodiscard]] bool requestDisconnect();
    // 撤回窗口普通操作，保留可靠状态和已受理请求的查询。放行只由宿主发出。
    void beginShutdown();
    // 已进入退出轮次。断流时先补同步，之后只请求安全停止与只读核查。
    void retryShutdown();

private:
    struct Binding;
    std::shared_ptr<Binding> binding_;
};

} // namespace nuclearboat::ui::presentation
